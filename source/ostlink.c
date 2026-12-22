#include "ostlink.h"
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <ctype.h>
#include <malloc.h>
#include <curl/curl.h>

#define OSTLINK_DIR "sdmc:/3ds/MIDIPlayer/ostlink"
#define OSTLINK_CONFIG_PATH "sdmc:/3ds/MIDIPlayer/ostlink.txt"
#define LIST_CAP (256 * 1024)
#define NP_CAP 4096

OstLinkItem ostlink_items[OSTLINK_MAX_ITEMS];
int ostlink_item_count = 0;
int ostlink_now_index = -1;
char ostlink_np_title[128] = "";
char ostlink_np_artist[96] = "";
bool ostlink_np_playing = false;
char ostlink_status[160] = "";

static char g_base[256] = "";
static char g_token[128] = "";
static bool g_config_loaded = false;
static u32* g_soc_buffer = NULL;

static void set_status(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(ostlink_status, sizeof(ostlink_status), fmt, ap);
    va_end(ap);
}

// エラーコード体系: 1xxx=初期化, 2xxx=2000+CURLcode, 3xxx=3000+HTTP status,
// 4xxx=ファイル/URL/解析, 5xxx=スレッド, 6xxx=再生
volatile int ostlink_last_error = 0;

void ostlink_report_error(int code) {
    ostlink_last_error = code;
    set_status("エラーが発生しました。 E-%04d", code);
}

// ---------- 設定 ----------
static void load_config(void) {
    if (g_config_loaded) return;
    g_config_loaded = true;
    FILE* f = fopen(OSTLINK_CONFIG_PATH, "r");
    if (!f) return;
    char line1[256] = "";
    char line2[128] = "";
    if (!fgets(line1, sizeof(line1), f)) line1[0] = 0;
    if (!fgets(line2, sizeof(line2), f)) line2[0] = 0;
    fclose(f);
    line1[strcspn(line1, "\r\n")] = 0;
    line2[strcspn(line2, "\r\n")] = 0;
    snprintf(g_base, sizeof(g_base), "%s", line1);
    snprintf(g_token, sizeof(g_token), "%s", line2);
}

bool ostlink_configured(void) {
    load_config();
    return g_base[0] != 0 && g_token[0] != 0;
}

bool ostlink_set_config_from_url(const char* url) {
    if (!url) return false;
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", url);
    // 前後の空白と引用符を落とす
    char* s = buf;
    while (*s == ' ' || *s == '\t' || *s == '"') s++;
    char* q = strchr(s, '?');
    if (!q) {
        ostlink_report_error(4004);
        return false;
    }
    *q = 0;
    const char* t = strstr(q + 1, "t=");
    if (!t) {
        ostlink_report_error(4004);
        return false;
    }
    t += 2;
    char token[128];
    size_t ti = 0;
    while (t[ti] && t[ti] != '&' && t[ti] != ' ' && t[ti] != '"' && ti + 1 < sizeof(token)) {
        token[ti] = t[ti];
        ti++;
    }
    token[ti] = 0;
    // base末尾の /link (旧 /vita) と / を落とす
    size_t bl = strlen(s);
    while (bl > 0 && s[bl - 1] == '/') s[--bl] = 0;
    if (bl > 5 && (strcmp(s + bl - 5, "/link") == 0 || strcmp(s + bl - 5, "/vita") == 0)) s[bl - 5] = 0;
    if (strncmp(s, "http://", 7) != 0 && strncmp(s, "https://", 8) != 0) {
        ostlink_report_error(4005);
        return false;
    }
    if (token[0] == 0) {
        ostlink_report_error(4006);
        return false;
    }
    snprintf(g_base, sizeof(g_base), "%s", s);
    snprintf(g_token, sizeof(g_token), "%s", token);
    g_config_loaded = true;
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/MIDIPlayer", 0777);
    FILE* f = fopen(OSTLINK_CONFIG_PATH, "w");
    if (f) {
        fprintf(f, "%s\n%s\n", g_base, g_token);
        fclose(f);
    }
    ostlink_last_error = 0;
    set_status("URL SAVED");
    return true;
}

// ---------- ネットワーク（updater.c と同じ作法） ----------
static bool network_start(void) {
    g_soc_buffer = (u32*)memalign(0x1000, 1024 * 1024);
    if (!g_soc_buffer) return false;
    if (R_FAILED(socInit(g_soc_buffer, 1024 * 1024))) {
        free(g_soc_buffer);
        g_soc_buffer = NULL;
        return false;
    }
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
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

// ---------- 本体の「おなまえ」(OST LINK 接続表示用) ----------
// 本体設定のユーザー名 (CFG ブロック 0x000A0000、UTF-16LE) を読み、
// X-OSTLink-Name ヘッダー用に UTF-8 化 + パーセントエンコードして保持する。
static char g_link_name_enc[160] = "";
static bool g_link_name_loaded = false;

static void ostlink_load_console_name(void) {
    if (g_link_name_loaded) return;
    g_link_name_loaded = true;
    u8 blk[0x1C];
    memset(blk, 0, sizeof(blk));
    if (R_FAILED(cfguInit())) return;
    Result r = CFG_GetConfigInfoBlk4((u32)sizeof(blk), 0x000A0000, blk);
    cfguExit();
    if (R_FAILED(r)) return;
    char utf8[64];
    size_t oi = 0;
    for (int i = 0; i < 10; i++) {
        u32 ch = (u32)blk[i * 2] | ((u32)blk[i * 2 + 1] << 8);
        if (ch == 0) break;
        if (ch >= 0xD800 && ch <= 0xDBFF && i + 1 < 10) {
            u32 lo = (u32)blk[(i + 1) * 2] | ((u32)blk[(i + 1) * 2 + 1] << 8);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                ch = 0x10000 + ((ch - 0xD800) << 10) + (lo - 0xDC00);
                i++;
            }
        }
        if (ch < 0x80) {
            if (oi + 1 >= sizeof(utf8)) break;
            utf8[oi++] = (char)ch;
        } else if (ch < 0x800) {
            if (oi + 2 >= sizeof(utf8)) break;
            utf8[oi++] = (char)(0xC0 | (ch >> 6));
            utf8[oi++] = (char)(0x80 | (ch & 0x3F));
        } else if (ch < 0x10000) {
            if (oi + 3 >= sizeof(utf8)) break;
            utf8[oi++] = (char)(0xE0 | (ch >> 12));
            utf8[oi++] = (char)(0x80 | ((ch >> 6) & 0x3F));
            utf8[oi++] = (char)(0x80 | (ch & 0x3F));
        } else {
            if (oi + 4 >= sizeof(utf8)) break;
            utf8[oi++] = (char)(0xF0 | (ch >> 18));
            utf8[oi++] = (char)(0x80 | ((ch >> 12) & 0x3F));
            utf8[oi++] = (char)(0x80 | ((ch >> 6) & 0x3F));
            utf8[oi++] = (char)(0x80 | (ch & 0x3F));
        }
    }
    utf8[oi] = '\0';
    static const char hexd[] = "0123456789ABCDEF";
    size_t ei = 0;
    for (size_t i = 0; utf8[i]; i++) {
        unsigned char c = (unsigned char)utf8[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            if (ei + 1 >= sizeof(g_link_name_enc)) break;
            g_link_name_enc[ei++] = (char)c;
        } else {
            if (ei + 3 >= sizeof(g_link_name_enc)) break;
            g_link_name_enc[ei++] = '%';
            g_link_name_enc[ei++] = hexd[c >> 4];
            g_link_name_enc[ei++] = hexd[c & 15];
        }
    }
    g_link_name_enc[ei] = '\0';
}

// curl 用の識別ヘッダー (プロセス内で使い回す)
static struct curl_slist* ostlink_curl_headers(void) {
    static struct curl_slist* h = NULL;
    if (h) return h;
    ostlink_load_console_name();
    h = curl_slist_append(h, "X-OSTLink-Device: 3ds");
    if (g_link_name_enc[0]) {
        char buf[224];
        snprintf(buf, sizeof(buf), "X-OSTLink-Name: %s", g_link_name_enc);
        h = curl_slist_append(h, buf);
    }
    return h;
}

static void configure_curl(CURL* curl, const char* url) {
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 8L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "3DS-MIDI-Player-OSTLink/1.0");
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "identity");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, ostlink_curl_headers());
}

typedef struct {
    char* data;
    size_t cap;
    size_t used;
} MemorySink;

static volatile bool g_cancel = false;

static size_t memory_write(void* ptr, size_t size, size_t count, void* userdata) {
    if (g_cancel) return 0;  // キャンセルを次のチャンクで即中断する
    MemorySink* sink = (MemorySink*)userdata;
    size_t bytes = size * count;
    if (!bytes) return 0;
    if (sink->used + bytes >= sink->cap) return 0;
    memcpy(sink->data + sink->used, ptr, bytes);
    sink->used += bytes;
    sink->data[sink->used] = 0;
    return bytes;
}

static int g_last_curl_code = 0;

static bool fetch_to_memory(const char* path, char* out, size_t cap, long* status) {
    char url[512];
    snprintf(url, sizeof(url), "%s%s?t=%s", g_base, path, g_token);
    CURL* curl = curl_easy_init();
    if (!curl) {
        g_last_curl_code = (int)CURLE_FAILED_INIT;
        return false;
    }
    MemorySink sink = { out, cap, 0 };
    out[0] = 0;
    configure_curl(curl, url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, memory_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    CURLcode code = curl_easy_perform(curl);
    g_last_curl_code = (int)code;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, status);
    curl_easy_cleanup(curl);
    return code == CURLE_OK;
}

// ---------- 簡易JSON取り出し ----------
// "\"key\"" の後に続く文字列値を取り出す。\uXXXX は '?' に落とす簡易実装
static const char* json_string_after(const char* p, const char* key, char* out, size_t cap) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* hit = strstr(p, pat);
    if (!hit) return NULL;
    const char* colon = strchr(hit + strlen(pat), ':');
    if (!colon) return NULL;
    const char* v = colon + 1;
    while (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n') v++;
    if (*v != '"') return NULL;
    v++;
    size_t n = 0;
    while (*v && *v != '"') {
        char c = *v;
        if (c == '\\' && v[1]) {
            v++;
            c = *v;
            if (c == 'u') {
                c = '?';
                // XXXX を読み飛ばす
                for (int i = 0; i < 4 && v[1] && v[1] != '"'; i++) v++;
            } else if (c == 'n') c = ' ';
            else if (c == 't') c = ' ';
            else if (c == 'r') c = ' ';
        }
        if (n + 1 < cap) out[n++] = c;
        v++;
    }
    out[n] = 0;
    return (*v == '"') ? v + 1 : NULL;
}

static bool json_bool_after(const char* p, const char* key, bool* out) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* hit = strstr(p, pat);
    if (!hit) return false;
    const char* colon = strchr(hit + strlen(pat), ':');
    if (!colon) return false;
    const char* v = colon + 1;
    while (*v == ' ' || *v == '\t') v++;
    if (strncmp(v, "true", 4) == 0) { *out = true; return true; }
    if (strncmp(v, "false", 5) == 0) { *out = false; return true; }
    return false;
}

// ---------- API（ワーカースレッドから呼ぶ） ----------
static bool fetch_list(void) {
    load_config();
    if (!ostlink_configured()) {
        set_status("SET URL FIRST (X)");
        return false;
    }
    if (!network_start()) {
        ostlink_report_error(1001);
        return false;
    }
    char* json = (char*)malloc(LIST_CAP);
    if (!json) {
        network_stop();
        ostlink_report_error(1002);
        return false;
    }
    long status = 0;
    bool ok = fetch_to_memory("/list.json", json, LIST_CAP, &status);
    network_stop();
    if (!ok) {
        free(json);
        if (!g_cancel) ostlink_report_error(2000 + g_last_curl_code);
        return false;
    }
    if (status != 200) {
        free(json);
        ostlink_report_error(3000 + (int)status);
        return false;
    }
    ostlink_item_count = 0;
    const char* p = json;
    while (ostlink_item_count < OSTLINK_MAX_ITEMS) {
        OstLinkItem* it = &ostlink_items[ostlink_item_count];
        const char* next = json_string_after(p, "title", it->title, sizeof(it->title));
        if (!next) break;
        const char* a = json_string_after(next, "artist", it->artist, sizeof(it->artist));
        const char* k = json_string_after(a ? a : next, "kind", it->kind, sizeof(it->kind));
        if (!a) it->artist[0] = 0;
        if (!k) snprintf(it->kind, sizeof(it->kind), "none");
        p = k ? k : (a ? a : next);
        ostlink_item_count++;
    }
    // "index" は末尾側にあるので最後の出現を使う
    ostlink_now_index = -1;
    const char* ip = json;
    const char* last = NULL;
    while ((ip = strstr(ip, "\"index\"")) != NULL) {
        last = ip;
        ip += 7;
    }
    if (last) {
        const char* colon = strchr(last, ':');
        if (colon) ostlink_now_index = (int)strtol(colon + 1, NULL, 10);
    }
    bool has_items = strstr(json, "\"items\"") != NULL;
    free(json);
    if (!has_items && ostlink_item_count == 0) {
        // 200だが一覧JSONでない（URL違いなど）
        ostlink_report_error(4007);
        return true;
    }
    ostlink_last_error = 0;
    set_status("LIST: %d TRACKS", ostlink_item_count);
    return true;
}

static bool fetch_np(void) {
    load_config();
    if (!ostlink_configured()) return false;
    if (!network_start()) return false;
    char* json = (char*)malloc(NP_CAP);
    if (!json) {
        network_stop();
        return false;
    }
    long status = 0;
    bool ok = fetch_to_memory("/np.json", json, NP_CAP, &status);
    network_stop();
    if (!ok || status != 200) {
        free(json);
        return false;
    }
    if (!json_string_after(json, "title", ostlink_np_title, sizeof(ostlink_np_title)))
        ostlink_np_title[0] = 0;
    if (!json_string_after(json, "artist", ostlink_np_artist, sizeof(ostlink_np_artist)))
        ostlink_np_artist[0] = 0;
    json_bool_after(json, "playing", &ostlink_np_playing);
    free(json);
    return true;
}

volatile long long ostlink_progress_bytes = 0;

static size_t file_write(void* ptr, size_t size, size_t count, void* userdata) {
    if (g_cancel) return 0;  // キャンセルを次のチャンクで即中断する
    ostlink_progress_bytes += (long long)(size * count);
    return fwrite(ptr, size, count, (FILE*)userdata);
}

static int dl_progress(void* userdata, curl_off_t total, curl_off_t now,
                       curl_off_t upload_total, curl_off_t upload_now) {
    (void)userdata;
    (void)upload_total;
    (void)upload_now;
    if (g_cancel) return 1;
    if (total > 0 && now >= 0) {
        int pct = (int)((now * 100) / total);
        ostlink_progress = pct > 100 ? 100 : pct;
    }
    return 0;
}

// ---------- DL転送（curl版: https用フォールバック） ----------
static bool transfer_curl(FILE* f, int index) {
    char url[512];
    snprintf(url, sizeof(url), "%s/file?i=%d&t=%s", g_base, index, g_token);
    CURL* curl = curl_easy_init();
    if (!curl) {
        ostlink_report_error(1003);
        return false;
    }
    configure_curl(curl, url);
    curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 131072L);
    curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);
    // DL は総タイムアウトを外す（Old 3DS の Wi-Fi は遅く、大物は60秒を超える）。
    // 代わりに「30秒間 1KB/s 未満」の停滞だけを失敗扱いにする。
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 0L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, file_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, f);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, dl_progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, NULL);
    CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    if (code != CURLE_OK || status != 200) {
        if (!g_cancel) {
            if (code != CURLE_OK) ostlink_report_error(2000 + (int)code);
            else ostlink_report_error(3000 + (int)status);
        }
        return false;
    }
    return true;
}

// ---------- DL転送（生ソケット版: http用・高速） ----------
// curl の転送ループは Old 3DS では極端に遅かった（実測 約40KB/s）ため、
// /file のダウンロードは recv ループで直接受ける。サーバーは
// Content-Length を返す前提（chunked が来たら 4008 で中断）。
static const char* ci_strstr(const char* hay, const char* needle) {
    size_t nl = strlen(needle);
    for (const char* p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return p;
    }
    return NULL;
}

// select で読み取り可能を待ってから recv する（SO_RCVTIMEO が無い環境向け）。
// 戻り値: >0 受信バイト / 0 = 相手が閉じた / -1 = エラーかキャンセル / -2 = 停滞
static int raw_recv(int sock, char* buf, size_t cap, int* stall_sec) {
    for (;;) {
        if (g_cancel) return -1;
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(sock, &rfds);
        struct timeval tv;
        tv.tv_sec = 1;
        tv.tv_usec = 0;
        int r = select(sock + 1, &rfds, NULL, NULL, &tv);
        if (r < 0) return -1;
        if (r == 0) {
            if (++(*stall_sec) >= 20) return -2;
            continue;
        }
        ssize_t n = recv(sock, buf, cap, 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return -1;
        }
        *stall_sec = 0;
        return (int)n;
    }
}

static bool transfer_raw(FILE* f, int index) {
    const char* hostport = g_base + 7;  // "http://" を飛ばす
    char host[128];
    int port = 80;
    const char* colon = strchr(hostport, ':');
    if (colon) {
        size_t hl = (size_t)(colon - hostport);
        if (hl >= sizeof(host)) {
            ostlink_report_error(4005);
            return false;
        }
        memcpy(host, hostport, hl);
        host[hl] = 0;
        port = atoi(colon + 1);
        if (port <= 0) port = 80;
    } else {
        snprintf(host, sizeof(host), "%s", hostport);
        char* sl = strchr(host, '/');
        if (sl) *sl = 0;
    }

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        ostlink_report_error(2007);
        return false;
    }
    int rcvbuf = 256 * 1024;
    setsockopt(sock, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u16)port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        struct hostent* he = gethostbyname(host);
        if (!he || !he->h_addr_list || !he->h_addr_list[0]) {
            close(sock);
            ostlink_report_error(2006);
            return false;
        }
        memcpy(&addr.sin_addr, he->h_addr_list[0], sizeof(addr.sin_addr));
    }
    if (connect(sock, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(sock);
        ostlink_report_error(2007);
        return false;
    }
    // 以後の受信は select 駆動にするためノンブロッキング化
    int fl = fcntl(sock, F_GETFL, 0);
    if (fl >= 0) fcntl(sock, F_SETFL, fl | O_NONBLOCK);
    ostlink_load_console_name();
    char namehdr[224] = "";
    if (g_link_name_enc[0]) snprintf(namehdr, sizeof(namehdr), "X-OSTLink-Name: %s\r\n", g_link_name_enc);
    char req[896];
    int reqlen = snprintf(req, sizeof(req),
                          "GET /file?i=%d&t=%s HTTP/1.1\r\nHost: %s\r\n"
                          "User-Agent: 3DS-MIDI-Player-OSTLink/1.0\r\n"
                          "X-OSTLink-Device: 3ds\r\n%sConnection: close\r\n\r\n",
                          index, g_token, hostport, namehdr);
    if (send(sock, req, (size_t)reqlen, 0) != reqlen) {
        close(sock);
        if (!g_cancel) ostlink_report_error(2026);
        return false;
    }

    char* buf = (char*)malloc(128 * 1024);
    if (!buf) {
        close(sock);
        ostlink_report_error(1002);
        return false;
    }

    // ヘッダ（\r\n\r\n まで、最大16KB）
    int stall = 0;
    size_t used = 0;
    size_t header_len = 0;
    while (header_len == 0) {
        if (g_cancel) { free(buf); close(sock); return false; }
        if (used >= 16384) {
            free(buf); close(sock);
            ostlink_report_error(4009);
            return false;
        }
        int n = raw_recv(sock, buf + used, 16384 - used, &stall);
        if (n < 0) {
            free(buf); close(sock);
            if (!g_cancel) ostlink_report_error(n == -2 ? 2028 : 2056);
            return false;
        }
        if (n == 0) {
            free(buf); close(sock);
            if (!g_cancel) ostlink_report_error(2056);
            return false;
        }
        used += (size_t)n;
        for (size_t i = 0; i + 3 < used; i++) {
            if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
                header_len = i + 4;
                break;
            }
        }
    }
    buf[header_len - 1] = 0;  // ヘッダ部だけ文字列として解析する（本体は header_len から）
    int status = 0;
    if (strncmp(buf, "HTTP/", 5) == 0) status = atoi(buf + 9);
    long content_length = -1;
    const char* cl = ci_strstr(buf, "Content-Length:");
    if (cl) content_length = strtol(cl + 15, NULL, 10);
    bool chunked = ci_strstr(buf, "Transfer-Encoding: chunked") != NULL;
    if (status != 200) {
        free(buf); close(sock);
        ostlink_report_error(3000 + status);
        return false;
    }
    if (chunked) {
        free(buf); close(sock);
        ostlink_report_error(4008);
        return false;
    }

    long long received = 0;
    if (used > header_len) {
        size_t body0 = used - header_len;
        if (fwrite(buf + header_len, 1, body0, f) != body0) {
            free(buf); close(sock);
            ostlink_report_error(4001);
            return false;
        }
        received += (long long)body0;
        ostlink_progress_bytes = received;
        if (content_length > 0) ostlink_progress = (int)((received * 100) / content_length);
    }
    stall = 0;
    while (content_length < 0 || received < content_length) {
        if (g_cancel) { free(buf); close(sock); return false; }
        size_t want = 128 * 1024;
        if (content_length > 0 && (long long)want > content_length - received)
            want = (size_t)(content_length - received);
        int n = raw_recv(sock, buf, want, &stall);
        if (n < 0) {
            free(buf); close(sock);
            if (!g_cancel) ostlink_report_error(n == -2 ? 2028 : 2056);
            return false;
        }
        if (n == 0) break;  // サーバーが閉じた
        if (fwrite(buf, 1, (size_t)n, f) != (size_t)n) {
            free(buf); close(sock);
            ostlink_report_error(4001);
            return false;
        }
        received += (long long)n;
        ostlink_progress_bytes = received;
        if (content_length > 0) {
            int pct = (int)((received * 100) / content_length);
            ostlink_progress = pct > 100 ? 100 : pct;
        }
    }
    free(buf);
    close(sock);
    if (content_length >= 0 && received < content_length) {
        if (!g_cancel) ostlink_report_error(2056);  // 途中で切れた
        return false;
    }
    return true;
}

static bool do_download(int index, char* out_path, size_t cap) {
    load_config();
    if (!ostlink_configured()) {
        set_status("SET URL FIRST (X)");
        return false;
    }
    if (index < 0 || index >= ostlink_item_count) return false;
    const char* kind = ostlink_items[index].kind;
    const char* ext = NULL;
    if (strcmp(kind, "midi") == 0) ext = "mid";
    else if (strcmp(kind, "mp3") == 0) ext = "mp3";
    else if (strcmp(kind, "wav") == 0) ext = "wav";
    else {
        ostlink_report_error(4003);
        return false;
    }
    if (!network_start()) {
        ostlink_report_error(1001);
        return false;
    }
    mkdir("sdmc:/3ds/MIDIPlayer", 0777);
    mkdir(OSTLINK_DIR, 0777);
    char part_path[512];
    // 拡張子を末尾に付けておく（DL中でも拡張子で再生側が形式判定できるように）
    snprintf(part_path, sizeof(part_path), "%s/dl.part.%s", OSTLINK_DIR, ext);
    snprintf(out_path, cap, "%s/dl.%s", OSTLINK_DIR, ext);
    FILE* f = fopen(part_path, "wb");
    if (!f) {
        network_stop();
        ostlink_report_error(4001);
        return false;
    }
    // http は生ソケット（高速）、https は curl にフォールバック
    bool ok = (strncmp(g_base, "https://", 8) == 0)
                  ? transfer_curl(f, index)
                  : transfer_raw(f, index);
    fclose(f);
    network_stop();
    if (!ok) {
        remove(part_path);
        return false;
    }
    remove(out_path);
    if (rename(part_path, out_path) != 0) {
        remove(part_path);
        ostlink_report_error(4002);
        return false;
    }
    ostlink_last_error = 0;
    set_status("DOWNLOADED");
    return true;
}

// ---------- ジョブ管理（裏スレッド） ----------
volatile int ostlink_progress = -1;
volatile int ostlink_job = 0;  // 0=なし 1=fetch 2=download（表示用）
volatile bool ostlink_busy = false;
char ostlink_dl_path[512] = "";
char ostlink_part_path[512] = "";
int ostlink_job_index = -1;
static volatile int g_job = 0;  // 1=fetch 2=download
static volatile int g_result = 0;
static int g_job_index = 0;

static void worker_main(void* arg) {
    (void)arg;
    bool ok = false;
    if (g_job == 1) {
        ok = fetch_list();
        fetch_np();
    } else if (g_job == 2) {
        ok = do_download(g_job_index, ostlink_dl_path, sizeof(ostlink_dl_path));
    }
    if (g_cancel) set_status("CANCELLED");
    g_result = (ok && !g_cancel) ? (int)g_job : 3;
    ostlink_progress = -1;
    ostlink_job = 0;
    ostlink_busy = false;
}

static void start_job(int job, int index) {
    if (ostlink_busy) return;
    load_config();
    if (!ostlink_configured()) {
        set_status("SET URL FIRST (X)");
        return;
    }
    g_job = job;
    g_job_index = index;
    ostlink_job_index = (job == 2) ? index : -1;
    ostlink_part_path[0] = 0;
    if (job == 2 && index >= 0 && index < ostlink_item_count) {
        const char* kind = ostlink_items[index].kind;
        const char* ext = NULL;
        if (strcmp(kind, "midi") == 0) ext = "mid";
        else if (strcmp(kind, "mp3") == 0) ext = "mp3";
        else if (strcmp(kind, "wav") == 0) ext = "wav";
        if (ext) snprintf(ostlink_part_path, sizeof(ostlink_part_path), "%s/dl.part.%s", OSTLINK_DIR, ext);
    }
    g_cancel = false;
    g_result = 0;
    ostlink_last_error = 0;
    ostlink_progress = -1;
    ostlink_progress_bytes = 0;
    ostlink_job = job;
    ostlink_busy = true;
    set_status(job == 1 ? "CONNECTING..." : "DOWNLOADING...");
    Thread th = threadCreate(worker_main, NULL, 128 * 1024, 0x32, -2, true);
    if (!th) {
        ostlink_busy = false;
        ostlink_report_error(5001);
    }
}

void ostlink_start_fetch(void) {
    start_job(1, 0);
}

void ostlink_start_download(int index) {
    if (index < 0 || index >= ostlink_item_count) return;
    start_job(2, index);
}

void ostlink_cancel(void) {
    if (ostlink_busy) g_cancel = true;
}

int ostlink_take_result(void) {
    if (ostlink_busy) return 0;
    int r = (int)g_result;
    g_result = 0;
    return r;
}
