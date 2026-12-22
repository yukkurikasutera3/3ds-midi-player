#include "urlfetch.h"
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <sys/stat.h>
#include <malloc.h>
#include <curl/curl.h>

// エラーコード体系 (ostlink と同じ流儀):
//   1xxx=初期化, 2xxx=2000+CURLcode, 3xxx=3000+HTTP status,
//   4xxx=ファイル/URL/検証, 5xxx=スレッド
//   1001 SOC初期化 / 1002 curl初期化
//   4001 一時ファイル作成失敗 / 4002 書込失敗 / 4003 ファイル名が取れない
//   4004 拡張子が .mid / .midi でない (保存しない)
//   4005 先頭が MThd でない (MIDIではないものを保存しない)
//   4006 空ファイル / 4007 保存先へのリネーム失敗 / 4008 URLが不正

#define URLFETCH_URL_CAP 1024
#define URLFETCH_DIR_CAP 512
#define MAX_REDIRECTS 8

volatile bool urlfetch_busy = false;
volatile int urlfetch_progress = -1;
char urlfetch_status[192] = "";
int urlfetch_status_kind = 0;
char urlfetch_saved_name[256] = "";
int urlfetch_last_error = 0;

static char g_url[URLFETCH_URL_CAP] = "";
static char g_dir[URLFETCH_DIR_CAP] = "";
static volatile bool g_cancel = false;
static volatile int g_result = 0;  // 0=なし 1=成功 2=失敗 3=キャンセル
static u32* g_soc_buffer = NULL;

static void set_status(int kind, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(urlfetch_status, sizeof(urlfetch_status), fmt, ap);
    va_end(ap);
    urlfetch_status_kind = kind;
}

static void report_error(int code) {
    urlfetch_last_error = code;
    set_status(3, "エラーが発生しました。 E-%04d", code);
}

// ---------- ネットワーク (updater / ostlink と同じ開始・終了手順) ----------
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

// ---------- curl コールバック ----------
typedef struct {
    FILE* file;
    u64 written;
    bool write_failed;
} FileSink;

static size_t file_write(void* ptr, size_t size, size_t count, void* userdata) {
    FileSink* sink = (FileSink*)userdata;
    size_t bytes = size * count;
    if (!bytes) return 0;
    if (fwrite(ptr, 1, bytes, sink->file) != bytes) {
        sink->write_failed = true;
        return 0;
    }
    sink->written += bytes;
    return bytes;
}

static int transfer_progress(void* userdata, curl_off_t total, curl_off_t now,
                             curl_off_t upload_total, curl_off_t upload_now) {
    (void)userdata;
    (void)upload_total;
    (void)upload_now;
    if (g_cancel) return 1;
    if (total > 0 && now >= 0) {
        int pct = (int)((now * 100) / total);
        urlfetch_progress = pct > 100 ? 100 : pct;
    }
    return 0;
}

static void configure_curl(CURL* curl, const char* url) {
    curl_easy_setopt(curl, CURLOPT_URL, url);
    // 短縮URL (is.gd 等) はリダイレクトで実ファイルへ飛ぶので必ず追う
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, (long)MAX_REDIRECTS);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "3DS-MIDI-Player-URLFetch/2.4");
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "identity");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 30L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 180L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    /* updater と同じ理由: 3DS portlibs には現行のCAバンドルが無い。
       暗号化自体は行われ、内容は MThd ヘッダ検証で形式を確認する。 */
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
}

// ---------- ファイル名の決定 ----------
static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// 最終URLの末尾からファイル名を取り出し、%xx を戻し、
// FATで使えない文字を '_' に置き換える。取れなければ false。
static bool derive_filename(const char* url, char* out, size_t cap) {
    char buf[URLFETCH_URL_CAP];
    snprintf(buf, sizeof(buf), "%s", url);
    char* cut = strchr(buf, '?');
    if (cut) *cut = 0;
    cut = strchr(buf, '#');
    if (cut) *cut = 0;
    size_t len = strlen(buf);
    while (len > 0 && buf[len - 1] == '/') buf[--len] = 0;
    const char* slash = strrchr(buf, '/');
    const char* name = slash ? slash + 1 : buf;
    if (name[0] == 0) return false;

    size_t n = 0;
    for (size_t i = 0; name[i] && n + 1 < cap; i++) {
        char c = name[i];
        if (c == '%' && name[i + 1] && name[i + 2]) {
            int hi = hex_val(name[i + 1]);
            int lo = hex_val(name[i + 2]);
            if (hi >= 0 && lo >= 0) {
                c = (char)(hi * 16 + lo);
                i += 2;
            }
        }
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|' || (unsigned char)c < 0x20) {
            c = '_';
        }
        out[n++] = c;
    }
    out[n] = 0;
    if (n == 0 || strcmp(out, ".") == 0 || strcmp(out, "..") == 0) return false;
    return true;
}

// 拡張子判定はこのモジュール内で完結させる (main.c 側の実装とは独立)
static bool filename_is_ext(const char* name, const char* ext) {
    size_t nl = strlen(name), el = strlen(ext);
    if (nl <= el) return false;
    return strcasecmp(name + nl - el, ext) == 0;
}

static bool has_midi_ext(const char* name) {
    return filename_is_ext(name, ".mid") || filename_is_ext(name, ".midi");
}

// ---------- 取得本体 ----------
static bool do_fetch(void) {
    if (!network_start()) {
        // SOC と curl のどちらで落ちたかは分けず初期化エラーとして扱う
        report_error(1001);
        return false;
    }

    // 保存先フォルダ + 一時ファイル (.part に落としてから確定させる)
    char part_path[URLFETCH_DIR_CAP + 32];
    size_t dl = strlen(g_dir);
    bool slash = dl > 0 && g_dir[dl - 1] == '/';
    snprintf(part_path, sizeof(part_path), "%s%surlfetch.part", g_dir, slash ? "" : "/");

    FILE* f = fopen(part_path, "wb");
    if (!f) {
        network_stop();
        report_error(4001);
        return false;
    }

    FileSink sink;
    memset(&sink, 0, sizeof(sink));
    sink.file = f;

    CURL* curl = curl_easy_init();
    if (!curl) {
        fclose(f);
        remove(part_path);
        network_stop();
        report_error(1002);
        return false;
    }
    configure_curl(curl, g_url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, file_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, transfer_progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &sink);

    set_status(1, "ダウンロード中... B:キャンセル");
    CURLcode code = curl_easy_perform(curl);
    long http_status = 0;
    char* effective_url = NULL;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_status);
    curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effective_url);
    char final_url[URLFETCH_URL_CAP];
    snprintf(final_url, sizeof(final_url), "%s",
             effective_url && effective_url[0] ? effective_url : g_url);
    curl_easy_cleanup(curl);
    fclose(f);

    if (g_cancel) {
        remove(part_path);
        network_stop();
        set_status(4, "キャンセルしました");
        return false;
    }
    if (code != CURLE_OK || sink.write_failed) {
        remove(part_path);
        network_stop();
        report_error(sink.write_failed ? 4002 : 2000 + (int)code);
        return false;
    }
    if (http_status != 200) {
        remove(part_path);
        network_stop();
        report_error(3000 + (int)http_status);
        return false;
    }
    if (sink.written == 0) {
        remove(part_path);
        network_stop();
        report_error(4006);
        return false;
    }

    // ファイル名はリダイレクト後の最終URLから決める
    char filename[256];
    if (!derive_filename(final_url, filename, sizeof(filename))) {
        remove(part_path);
        network_stop();
        report_error(4003);
        return false;
    }
    // ブラウザに並ぶのは .mid / .midi だけなので、それ以外は保存しない。
    // (.smf はブラウザ側の対応拡張子に含まれないため対象外)
    if (!has_midi_ext(filename)) {
        remove(part_path);
        network_stop();
        urlfetch_last_error = 4004;
        set_status(3, "MIDIファイル (.mid) ではないため保存しませんでした: %s", filename);
        return false;
    }
    // 形式チェック: 標準MIDIファイルは必ず "MThd" で始まる。
    // 短縮URLがHTMLページ等へ飛んだ場合に、それを保存してしまうのを防ぐ。
    {
        FILE* chk = fopen(part_path, "rb");
        char magic[4] = {0, 0, 0, 0};
        size_t got = chk ? fread(magic, 1, 4, chk) : 0;
        if (chk) fclose(chk);
        if (got != 4 || memcmp(magic, "MThd", 4) != 0) {
            remove(part_path);
            network_stop();
            report_error(4005);
            return false;
        }
    }

    char dest_path[URLFETCH_DIR_CAP + 300];
    snprintf(dest_path, sizeof(dest_path), "%s%s%s", g_dir, slash ? "" : "/", filename);
    struct stat st;
    bool overwrote = (stat(dest_path, &st) == 0);
    if (overwrote) remove(dest_path);
    if (rename(part_path, dest_path) != 0) {
        remove(part_path);
        network_stop();
        report_error(4007);
        return false;
    }

    network_stop();
    urlfetch_last_error = 0;
    snprintf(urlfetch_saved_name, sizeof(urlfetch_saved_name), "%s", filename);
    if (overwrote) {
        set_status(2, "保存しました (上書き): %s (%llu KB)", filename,
                   (unsigned long long)(sink.written + 1023) / 1024);
    } else {
        set_status(2, "保存しました: %s (%llu KB)", filename,
                   (unsigned long long)(sink.written + 1023) / 1024);
    }
    return true;
}

static void worker_main(void* arg) {
    (void)arg;
    bool ok = do_fetch();
    if (g_cancel) {
        g_result = 3;
    } else {
        g_result = ok ? 1 : 2;
    }
    urlfetch_progress = -1;
    urlfetch_busy = false;
}

void urlfetch_start(const char* url, const char* dest_dir) {
    if (urlfetch_busy || !url || !dest_dir) return;

    // 前後の空白と引用符を落とす (ostlink の設定URLと同じ扱い)
    char buf[URLFETCH_URL_CAP];
    snprintf(buf, sizeof(buf), "%s", url);
    char* s = buf;
    while (*s == ' ' || *s == '\t' || *s == '"') s++;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '"' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = 0;
    }
    if (len == 0) {
        report_error(4008);
        return;
    }
    // スキームが無ければ https:// を補う (is.gd/xxxxx のような入力を許す)
    if (strncmp(s, "http://", 7) != 0 && strncmp(s, "https://", 8) != 0) {
        snprintf(g_url, sizeof(g_url), "https://%s", s);
    } else {
        snprintf(g_url, sizeof(g_url), "%s", s);
    }
    snprintf(g_dir, sizeof(g_dir), "%s", dest_dir);

    g_cancel = false;
    g_result = 0;
    urlfetch_last_error = 0;
    urlfetch_saved_name[0] = 0;
    urlfetch_progress = -1;
    urlfetch_busy = true;
    set_status(1, "接続中...");

    Thread th = threadCreate(worker_main, NULL, 256 * 1024, 0x32, -2, true);
    if (!th) {
        urlfetch_busy = false;
        report_error(5001);
        g_result = 2;
    }
}

void urlfetch_request_cancel(void) {
    if (urlfetch_busy) g_cancel = true;
}

int urlfetch_take_result(void) {
    if (urlfetch_busy) return 0;
    int r = (int)g_result;
    g_result = 0;
    return r;
}
