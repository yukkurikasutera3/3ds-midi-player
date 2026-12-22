#include "updater.h"
#include <3ds.h>
#include <3ds/services/am.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <malloc.h>
#include <curl/curl.h>

#define HTTP_TIMEOUT_NS 30000000000ULL
#define MAX_REDIRECTS 8
#define MANIFEST_CAP 16384
#define IO_CHUNK 32768

typedef struct { u32 h[8]; u64 bits; u8 buf[64]; u32 used; } Sha256;
static UpdaterState g_state = UPDATER_IDLE;
static char g_message[128] = "A: CHECK FOR UPDATE";
static char g_remote_version[24] = "-";
static int g_progress = 0;
// 確認フェーズから適用フェーズへ引き継ぐマニフェスト情報
static char g_dl_url[1024] = "";
static char g_dl_hash[80] = "";
static u64 g_dl_size = 0;
static char g_new_version[24] = "-";
static volatile bool g_busy = false;

static const u32 K[64] = {
0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
static u32 rr(u32 x,u32 n){return (x>>n)|(x<<(32-n));}
static void sha_block(Sha256*s,const u8*b){u32 w[64],a,c,d,e,f,g,h,i,j,t1,t2,bb;for(i=0;i<16;i++)w[i]=((u32)b[i*4]<<24)|((u32)b[i*4+1]<<16)|((u32)b[i*4+2]<<8)|b[i*4+3];for(;i<64;i++){u32 x=w[i-15],y=w[i-2];w[i]=(rr(y,17)^rr(y,19)^(y>>10))+w[i-7]+(rr(x,7)^rr(x,18)^(x>>3))+w[i-16];}a=s->h[0];bb=s->h[1];c=s->h[2];d=s->h[3];e=s->h[4];f=s->h[5];g=s->h[6];h=s->h[7];for(j=0;j<64;j++){t1=h+(rr(e,6)^rr(e,11)^rr(e,25))+((e&f)^((~e)&g))+K[j]+w[j];t2=(rr(a,2)^rr(a,13)^rr(a,22))+((a&bb)^(a&c)^(bb&c));h=g;g=f;f=e;e=d+t1;d=c;c=bb;bb=a;a=t1+t2;}s->h[0]+=a;s->h[1]+=bb;s->h[2]+=c;s->h[3]+=d;s->h[4]+=e;s->h[5]+=f;s->h[6]+=g;s->h[7]+=h;}
static void sha_init(Sha256*s){static const u32 v[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};memcpy(s->h,v,sizeof(v));s->bits=0;s->used=0;}
static void sha_update(Sha256*s,const u8*p,size_t n){s->bits+=(u64)n*8;while(n){u32 take=64-s->used;if(take>n)take=n;memcpy(s->buf+s->used,p,take);s->used+=take;p+=take;n-=take;if(s->used==64){sha_block(s,s->buf);s->used=0;}}}
static void sha_final(Sha256*s,u8 out[32]){u64 bits=s->bits;s->buf[s->used++]=0x80;if(s->used>56){while(s->used<64)s->buf[s->used++]=0;sha_block(s,s->buf);s->used=0;}while(s->used<56)s->buf[s->used++]=0;for(int i=7;i>=0;i--)s->buf[s->used++]=(u8)(bits>>(i*8));sha_block(s,s->buf);for(int i=0;i<8;i++){out[i*4]=s->h[i]>>24;out[i*4+1]=s->h[i]>>16;out[i*4+2]=s->h[i]>>8;out[i*4+3]=s->h[i];}}
static void hex32(const u8*d,char*out){static const char*x="0123456789abcdef";for(int i=0;i<32;i++){out[i*2]=x[d[i]>>4];out[i*2+1]=x[d[i]&15];}out[64]=0;}

static bool json_string(const char*j,const char*k,char*out,size_t cap){char pat[64];snprintf(pat,sizeof(pat),"\"%s\"",k);const char*p=strstr(j,pat);if(!p)return false;p=strchr(p+strlen(pat),':');if(!p)return false;p++;while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')p++;if(*p!='\"')return false;p++;size_t n=0;while(*p&&*p!='\"'&&n+1<cap){if(*p=='\\'&&p[1])p++;out[n++]=*p++;}out[n]=0;return *p=='\"';}
static bool json_u64(const char*j,const char*k,u64*out){char pat[64];snprintf(pat,sizeof(pat),"\"%s\"",k);const char*p=strstr(j,pat);if(!p)return false;p=strchr(p+strlen(pat),':');if(!p)return false;p++;while(*p==' '||*p=='\t')p++;char*e;unsigned long long v=strtoull(p,&e,10);if(e==p)return false;*out=v;return true;}

typedef struct {
    char *data;
    size_t cap;
    size_t used;
} MemorySink;

typedef struct {
    FILE *file;
    Sha256 sha;
    u64 written;
    u64 expected;
    bool write_failed;
} FileSink;

static bool g_cancel_requested = false;
static u32 *g_soc_buffer = NULL;

// キャンセル判定はメインスレッドが立てるフラグだけを見る (入力はメイン側が一元管理)
static bool pressed_b(void) {
    return g_cancel_requested;
}

static size_t memory_write(void *ptr, size_t size, size_t count, void *userdata) {
    MemorySink *sink = (MemorySink *)userdata;
    size_t bytes = size * count;
    if (!bytes) return 0;
    if (sink->used + bytes >= sink->cap) return 0;
    memcpy(sink->data + sink->used, ptr, bytes);
    sink->used += bytes;
    sink->data[sink->used] = 0;
    return bytes;
}

static size_t file_write(void *ptr, size_t size, size_t count, void *userdata) {
    FileSink *sink = (FileSink *)userdata;
    size_t bytes = size * count;
    if (!bytes) return 0;
    if (fwrite(ptr, 1, bytes, sink->file) != bytes) {
        sink->write_failed = true;
        return 0;
    }
    sha_update(&sink->sha, (const u8 *)ptr, bytes);
    sink->written += bytes;
    if (sink->expected) {
        g_progress = (int)((sink->written * 100ULL) / sink->expected);
        if (g_progress > 100) g_progress = 100;
    }
    return bytes;
}

static int transfer_progress(void *userdata, curl_off_t total, curl_off_t now,
                             curl_off_t upload_total, curl_off_t upload_now) {
    (void)userdata;
    (void)upload_total;
    (void)upload_now;
    if (pressed_b()) {
        g_cancel_requested = true;
        return 1;
    }
    if (total > 0 && now >= 0) {
        g_progress = (int)((now * 100) / total);
        if (g_progress > 100) g_progress = 100;
    }
    return 0;
}

static void configure_curl(CURL *curl, const char *url) {
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, (long)MAX_REDIRECTS);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "3DS-MIDI-Player-Updater/2.0");
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "identity");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 30L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 180L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    /* 3DS portlibs does not ship a current CA bundle. TLS remains encrypted.
       The later SHA-256 check detects transfer corruption, not server identity. */
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
}

static CURLcode fetch_manifest(char *out, size_t cap, size_t *got, long *status) {
    CURL *curl = curl_easy_init();
    if (!curl) return CURLE_FAILED_INIT;
    MemorySink sink = { out, cap, 0 };
    out[0] = 0;
    configure_curl(curl, APP_UPDATE_MANIFEST_URL);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, memory_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    CURLcode code = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, status);
    curl_easy_cleanup(curl);
    *got = sink.used;
    return code;
}

static int download_cia(const char *url, u64 expected, const char *hash,
                        CURLcode *curl_error, long *http_status) {
    FILE *file = fopen(APP_UPDATE_PART_PATH, "wb");
    if (!file) return -21;

    FileSink sink;
    memset(&sink, 0, sizeof(sink));
    sink.file = file;
    sink.expected = expected;
    sha_init(&sink.sha);
    g_cancel_requested = false;

    CURL *curl = curl_easy_init();
    if (!curl) {
        fclose(file);
        remove(APP_UPDATE_PART_PATH);
        *curl_error = CURLE_FAILED_INIT;
        return -22;
    }

    configure_curl(curl, url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, file_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, transfer_progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &sink);

    *curl_error = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, http_status);
    curl_easy_cleanup(curl);
    fclose(file);

    if (g_cancel_requested) {
        remove(APP_UPDATE_PART_PATH);
        g_state = UPDATER_CANCELLED;
        snprintf(g_message, sizeof(g_message), "CANCELLED - old app is safe");
        return -23;
    }
    if (*curl_error != CURLE_OK || sink.write_failed) {
        remove(APP_UPDATE_PART_PATH);
        return -24;
    }
    if (*http_status != 200) {
        remove(APP_UPDATE_PART_PATH);
        return -20;
    }

    u8 digest[32];
    char actual[65];
    sha_final(&sink.sha, digest);
    hex32(digest, actual);
    if (expected && sink.written != expected) {
        remove(APP_UPDATE_PART_PATH);
        return -25;
    }
    if (strlen(hash) != 64 || strcasecmp(actual, hash) != 0) {
        remove(APP_UPDATE_PART_PATH);
        return -26;
    }
    remove(APP_UPDATE_CIA_PATH);
    if (rename(APP_UPDATE_PART_PATH, APP_UPDATE_CIA_PATH) != 0) {
        remove(APP_UPDATE_PART_PATH);
        return -27;
    }
    g_progress = 100;
    return 0;
}

static bool network_start(Result *soc_result, CURLcode *curl_result) {
    g_soc_buffer = (u32 *)memalign(0x1000, 1024 * 1024);
    if (!g_soc_buffer) {
        *soc_result = -1;
        return false;
    }
    *soc_result = socInit(g_soc_buffer, 1024 * 1024);
    if (R_FAILED(*soc_result)) {
        free(g_soc_buffer);
        g_soc_buffer = NULL;
        return false;
    }
    *curl_result = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (*curl_result != CURLE_OK) {
        socExit();
        free(g_soc_buffer);
        g_soc_buffer = NULL;
        return false;
    }
    return true;
}

static void network_stop(void) {
    curl_global_cleanup();
    socExit();
    free(g_soc_buffer);
    g_soc_buffer = NULL;
}

// ---------- CIAの自動インストール（AMサービス経由） ----------
// ダウンロード＋検証が済んだCIAをそのまま自力でインストールする（FBI不要）。
// 戻り値: 0=成功 / -31 ファイルopen失敗 / -32 amInit失敗 / -33 開始失敗 /
//         -34 メモリ不足 / -35 キャンセル / -36 書込失敗 / -37 確定失敗
static Result g_install_result = 0;

static int install_cia(const char *path, u64 total_size) {
    FILE *file = fopen(path, "rb");
    if (!file) return -31;
    g_install_result = amInit();
    if (R_FAILED(g_install_result)) {
        fclose(file);
        return -32;
    }
    int ret = 0;
    g_install_result = 0;
    Handle ciaHandle = 0;
    g_install_result = AM_StartCiaInstall(MEDIATYPE_SD, &ciaHandle);
    if (R_FAILED(g_install_result)) {
        ret = -33;
    } else {
        u8 *buf = (u8 *)malloc(IO_CHUNK);
        if (!buf) {
            AM_CancelCIAInstall(ciaHandle);
            ret = -34;
        } else {
            u64 offset = 0;
            bool failed = false;
            g_cancel_requested = false;
            for (;;) {
                if (pressed_b()) {
                    g_cancel_requested = true;
                    failed = true;
                    break;
                }
                size_t n = fread(buf, 1, IO_CHUNK, file);
                if (n == 0) break;
                u32 written = 0;
                g_install_result = FSFILE_Write(ciaHandle, &written, offset, buf, (u32)n, FS_WRITE_FLUSH);
                if (R_FAILED(g_install_result) || written != n) {
                    failed = true;
                    break;
                }
                offset += written;
                if (total_size) {
                    g_progress = (int)((offset * 100ULL) / total_size);
                    if (g_progress > 100) g_progress = 100;
                }
            }
            free(buf);
            if (!failed && ferror(file)) failed = true;
            if (failed) {
                AM_CancelCIAInstall(ciaHandle);
                ret = g_cancel_requested ? -35 : -36;
            } else {
                g_install_result = AM_FinishCiaInstall(ciaHandle);
                if (R_FAILED(g_install_result)) ret = -37;
            }
        }
    }
    amExit();
    fclose(file);
    return ret;
}

static void check_worker(void *arg) {
    (void)arg;
    g_progress = 0;
    snprintf(g_remote_version, sizeof(g_remote_version), "-");
    snprintf(g_message, sizeof(g_message), "CONNECTING WITH LIBCURL...");

    Result soc_result = 0;
    CURLcode curl_result = CURLE_OK;
    if (!network_start(&soc_result, &curl_result)) {
        g_state = UPDATER_ERROR;
        if (R_FAILED(soc_result))
            snprintf(g_message, sizeof(g_message), "SOC INIT ERROR: %08lX", (unsigned long)soc_result);
        else
            snprintf(g_message, sizeof(g_message), "CURL INIT ERROR: %d", (int)curl_result);
        g_busy = false;
        return;
    }

    char *json = malloc(MANIFEST_CAP);
    if (!json) {
        network_stop();
        g_state = UPDATER_ERROR;
        snprintf(g_message, sizeof(g_message), "OUT OF MEMORY");
        g_busy = false;
        return;
    }

    size_t got = 0;
    long status = 0;
    curl_result = fetch_manifest(json, MANIFEST_CAP, &got, &status);
    if (curl_result != CURLE_OK) {
        free(json);
        network_stop();
        g_state = UPDATER_ERROR;
        snprintf(g_message, sizeof(g_message), "MANIFEST CURL ERROR: %d", (int)curl_result);
        g_busy = false;
        return;
    }
    if (status != 200) {
        free(json);
        network_stop();
        g_state = UPDATER_ERROR;
        snprintf(g_message, sizeof(g_message), "MANIFEST HTTP: %ld", status);
        g_busy = false;
        return;
    }

    char version[24], url[1024], hash[80];
    u64 code = 0, size = 0;
    bool ok = json_string(json, "version", version, sizeof(version)) &&
              json_u64(json, "version_code", &code) &&
              json_string(json, "cia_url", url, sizeof(url)) &&
              json_u64(json, "cia_size", &size) &&
              json_string(json, "cia_sha256", hash, sizeof(hash));
    free(json);

    if (!ok || size == 0 || size > 256ULL * 1024 * 1024) {
        network_stop();
        g_state = UPDATER_ERROR;
        snprintf(g_message, sizeof(g_message), "INVALID version.json");
        g_busy = false;
        return;
    }

    snprintf(g_remote_version, sizeof(g_remote_version), "%s", version);
    network_stop();
    if (code <= APP_VERSION_CODE) {
        g_state = UPDATER_CURRENT;
        snprintf(g_message, sizeof(g_message), "UP TO DATE (v%s)", APP_VERSION);
        g_busy = false;
        return;
    }

    // 適用フェーズ用に保持し、ユーザーの了承を待つ
    snprintf(g_dl_url, sizeof(g_dl_url), "%s", url);
    snprintf(g_dl_hash, sizeof(g_dl_hash), "%s", hash);
    g_dl_size = size;
    snprintf(g_new_version, sizeof(g_new_version), "%s", version);
    g_state = UPDATER_AVAILABLE;
    snprintf(g_message, sizeof(g_message), "UPDATE v%s READY (%llu KB) - A:UPDATE B:LATER",
             version, (unsigned long long)(size / 1024ULL));
    g_busy = false;
}

static void apply_worker(void *arg) {
    (void)arg;
    g_state = UPDATER_DOWNLOADING;
    g_progress = 0;
    g_cancel_requested = false;
    snprintf(g_message, sizeof(g_message), "DOWNLOADING v%s - B:CANCEL", g_new_version);

    Result soc_result = 0;
    CURLcode curl_result = CURLE_OK;
    if (!network_start(&soc_result, &curl_result)) {
        g_state = UPDATER_ERROR;
        if (R_FAILED(soc_result))
            snprintf(g_message, sizeof(g_message), "SOC INIT ERROR: %08lX", (unsigned long)soc_result);
        else
            snprintf(g_message, sizeof(g_message), "CURL INIT ERROR: %d", (int)curl_result);
        g_busy = false;
        return;
    }

    mkdir("sdmc:/cias", 0777);
    long download_status = 0;
    int result = download_cia(g_dl_url, g_dl_size, g_dl_hash, &curl_result, &download_status);
    network_stop();

    if (result != 0) {
        if (g_state != UPDATER_CANCELLED) {
            g_state = UPDATER_ERROR;
            if (curl_result != CURLE_OK)
                snprintf(g_message, sizeof(g_message), "CIA CURL ERROR: %d", (int)curl_result);
            else if (download_status != 200)
                snprintf(g_message, sizeof(g_message), "CIA HTTP: %ld", download_status);
            else
                snprintf(g_message, sizeof(g_message), "CIA VERIFY ERROR: %d", result);
        }
        g_busy = false;
        return;
    }

    // ダウンロードできたら自動でインストールまで行う (適用は了承済み)
    g_state = UPDATER_INSTALLING;
    snprintf(g_message, sizeof(g_message), "INSTALLING v%s - B:CANCEL", g_new_version);
    g_progress = 0;
    int install_result = install_cia(APP_UPDATE_CIA_PATH, g_dl_size);
    if (install_result != 0) {
        if (install_result == -35) {
            g_state = UPDATER_CANCELLED;
            snprintf(g_message, sizeof(g_message), "INSTALL CANCELLED - old app is safe");
        } else {
            g_state = UPDATER_ERROR;
            snprintf(g_message, sizeof(g_message), "CIA INSTALL ERROR: %d (%08lX) AT %d%%", install_result, (unsigned long)g_install_result, g_progress);
        }
        g_busy = false;
        return;
    }
    remove(APP_UPDATE_CIA_PATH);
    g_state = UPDATER_DOWNLOADED;
    snprintf(g_message, sizeof(g_message), "UPDATED TO v%s - RESTART THE APP", g_new_version);
    g_busy = false;
}

void updaterStartCheck(void) {
    if (g_busy) return;
    g_cancel_requested = false;
    g_state = UPDATER_CHECKING;
    g_progress = 0;
    snprintf(g_message, sizeof(g_message), "CONNECTING WITH LIBCURL...");
    g_busy = true;
    Thread th = threadCreate(check_worker, NULL, 256 * 1024, 0x32, -2, true);
    if (!th) {
        g_busy = false;
        g_state = UPDATER_ERROR;
        snprintf(g_message, sizeof(g_message), "THREAD CREATE ERROR");
    }
}

void updaterStartApply(void) {
    if (g_busy || g_state != UPDATER_AVAILABLE) return;
    g_busy = true;
    Thread th = threadCreate(apply_worker, NULL, 256 * 1024, 0x32, -2, true);
    if (!th) {
        g_busy = false;
        g_state = UPDATER_ERROR;
        snprintf(g_message, sizeof(g_message), "THREAD CREATE ERROR");
    }
}

void updaterRequestCancel(void) {
    g_cancel_requested = true;
}

void updaterReset(void) {
    if (g_busy) return;
    g_state = UPDATER_IDLE;
    g_progress = 0;
    snprintf(g_remote_version, sizeof(g_remote_version), "-");
    snprintf(g_message, sizeof(g_message), "A: CHECK FOR UPDATE");
}

bool updaterIsBusy(void) {
    return g_busy;
}
UpdaterState updaterGetState(void){return g_state;}
const char* updaterGetMessage(void){return g_message;}
const char* updaterGetRemoteVersion(void){return g_remote_version;}
int updaterGetProgressPercent(void){return g_progress;}
