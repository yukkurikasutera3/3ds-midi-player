#define _GNU_SOURCE
#include <3ds.h>
#include <citro3d.h>
#include <citro2d.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <stdarg.h>
#include "updater.h"
#include "ostlink.h"
#include "urlfetch.h"
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#include "bg_top.h"
#include "bg_top_t3x.h"
#include "bg_bottom.h"
#include "bg_bottom_t3x.h"
#include "aero_top.h"
#include "aero_top_t3x.h"
#include "aero_bottom.h"
#include "aero_bottom_t3x.h"
#include "industrial_top.h"
#include "industrial_top_t3x.h"
#include "industrial_bottom.h"
#include "industrial_bottom_t3x.h"
#include "dmg_top.h"
#include "dmg_top_t3x.h"
#include "dmg_bottom.h"
#include "dmg_bottom_t3x.h"
#include "hakodate_day.h"
#include "hakodate_day_t3x.h"
#include "hakodate_sunset.h"
#include "hakodate_sunset_t3x.h"
#include "hakodate_night.h"
#include "hakodate_night_t3x.h"
#include "ostlink_logo.h"
#include "ostlink_logo_t3x.h"

#define SAMPLE_RATE 22050
#define BUF_SIZE 1024 // 約46ms。大きな0.1秒バッファを一気に生成する際のフレーム落ちを軽減
#define NUM_AUDIO_BUFS 4 // waveBuf本数。2→4で再生余裕を約93ms→約186msへ（1回分の処理スパイクは不変）
#define MAX_OSC 64
#define MAX_FILES 1000
#define MAX_FILENAME 256
#define MAX_TRACKS 64

// 高速化用のサイン波テーブル
#define LUT_SIZE 1024
#define LUT_MASK (LUT_SIZE - 1)
float sine_lut[LUT_SIZE];

// 高速なノイズ生成用関数 (Xorshift)
uint32_t fast_rand_state = 1;
float fast_noise() {
    fast_rand_state ^= fast_rand_state << 13;
    fast_rand_state ^= fast_rand_state >> 17;
    fast_rand_state ^= fast_rand_state << 5;
    return ((float)(fast_rand_state >> 8) / 8388608.0f) - 1.0f;
}

// CHIP NOISE: 64ステップ周期の4値ノイズ(LFSR生成)。位相で引くので音程に追随して金属的に鳴る。
static float chip_tbl[64];
static bool chip_tbl_ready = false;
static void chip_tbl_init(void) {
    if (chip_tbl_ready) return;
    u32 lfsr = 0xACE1u;
    for (int i = 0; i < 64; i++) {
        int v = 0;
        for (int b = 0; b < 2; b++) {
            u32 bit = ((lfsr >> 0) ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1u;
            lfsr = (lfsr >> 1) | (bit << 15);
            v = (v << 1) | (int)(lfsr & 1u);
        }
        chip_tbl[i] = ((float)v - 1.5f) / 1.5f;
    }
    chip_tbl_ready = true;
}

static float metal_tbl[16];
static float metal32_tbl[32];
static bool metal_tbl_ready = false;
static void metal_tbl_init(void) {
    if (metal_tbl_ready) return;
    u32 lfsr = 0xACE1u;
    for (int i = 0; i < 16; i++) {
        u32 bit = ((lfsr >> 0) ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1u;
        lfsr = (lfsr >> 1) | (bit << 15);
        metal_tbl[i] = (lfsr & 1u) ? 0.9f : -0.9f;
    }
    lfsr = 0xBEEFu;
    for (int i = 0; i < 32; i++) {
        int v = 0;
        for (int b = 0; b < 2; b++) {
            u32 bit = ((lfsr >> 0) ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1u;
            lfsr = (lfsr >> 1) | (bit << 15);
            v = (v << 1) | (int)(lfsr & 1u);
        }
        metal32_tbl[i] = ((float)v - 1.5f) / 1.5f;
    }
    metal_tbl_ready = true;
}

enum { 
    WAVE_AUTO = -1, 
    WAVE_SQUARE_12 = 0, WAVE_SQUARE_25 = 1, WAVE_SQUARE_50 = 2, 
    WAVE_TRIANGLE = 3, WAVE_SAWTOOTH = 4, WAVE_NOISE = 5, WAVE_SINE = 6,
    WAVE_FADE_NOISE = 7,
    WAVE_SQUARE_6 = 8, WAVE_SQUARE_37 = 9, WAVE_STEP_SAW = 10, WAVE_STEP_SINE = 11,
    WAVE_FAT_SQ = 12, WAVE_DBL_SAW = 13, WAVE_CHIP_NOISE = 14, WAVE_LO_NOISE = 15,
    WAVE_USER = 16,
    WAVE_SQUARE_3 = 17, WAVE_SQUARE_9 = 18, WAVE_SQUARE_18 = 19, WAVE_SQUARE_31 = 20, WAVE_SQUARE_43 = 21,
    WAVE_SUB_SQ = 22, WAVE_SQ_STACK = 23, WAVE_TWIN_SQ = 24,
    WAVE_TRPL_SAW = 25, WAVE_QUAD_SAW = 26, WAVE_SAW_FIFTH = 27, WAVE_SAW_SUB = 28, WAVE_SAW_SIN = 29,
    WAVE_SAW_CHOP = 30, WAVE_STEP_SAW3 = 31, WAVE_STEP_SAW4 = 32,
    WAVE_STEP_TRI = 33, WAVE_HALF_TRI = 34, WAVE_TRI_OCT = 35, WAVE_TRI_SUB = 36, WAVE_STEP_SINE8 = 37,
    WAVE_HALF_SINE = 38, WAVE_SINE_OCT = 39, WAVE_SINE_3RD = 40, WAVE_SINE_5TH = 41, WAVE_SIN_SQ = 42,
    WAVE_CLIP_SINE = 43, WAVE_SINE_PLS = 44,
    WAVE_HI_NOISE = 45, WAVE_METAL_NOISE = 46, WAVE_METAL32 = 47, WAVE_PINK_NOISE = 48,
    WAVE_1BIT_NOISE = 49, WAVE_CRACKLE = 50, WAVE_GATE_NOISE = 51,
    WAVE_FM_BELL = 52, WAVE_FM_BELL2 = 53, WAVE_FM_EPIANO = 54, WAVE_FM_BASS = 55, WAVE_FM_LEAD = 56,
    WAVE_FM_GROWL = 57, WAVE_FM_PAD = 58, WAVE_FM_CLAR = 59,
    WAVE_PWM = 60, WAVE_PWM_FAST = 61, WAVE_RING = 62, WAVE_SYNC = 63, WAVE_SYNC_SQ = 64, WAVE_XOR = 65,
    WAVE_PD_SINE = 66, WAVE_PD_SAW = 67, WAVE_ALT_OCT = 68, WAVE_SH_WAVE = 69, WAVE_NOTCH_SQ = 70,
    WAVE_FOLD_SINE = 71
};

enum { ENV_IDLE, ENV_ATTACK, ENV_DECAY, ENV_SUSTAIN, ENV_RELEASE };
enum { DRUM_NONE, DRUM_KICK, DRUM_SNARE, DRUM_HAT, DRUM_TOM, DRUM_CYMBAL, DRUM_CLAP };
enum { PLAY_NORMAL, PLAY_REPEAT, PLAY_RANDOM };
enum { SORT_ABC, SORT_DATE };

typedef struct {
    char name[MAX_FILENAME];
    bool is_dir;
    time_t mtime;
} FileEntry;

FileEntry file_list[MAX_FILES];
int file_count = 0;
int selected_file = 0;
int scroll_offset = 0;
int current_play_mode = PLAY_NORMAL;
int current_sort_mode = SORT_ABC;
char current_dir_path[512] = "sdmc:/midi";

enum { DRUM_KIT_STANDARD, DRUM_KIT_808, DRUM_KIT_RETRO, DRUM_KIT_BRUSH, DRUM_KIT_STD2, DRUM_KIT_STD3, DRUM_KIT_ROOM, DRUM_KIT_HIPHOP, DRUM_KIT_JUNGLE, DRUM_KIT_TECHNO, DRUM_KIT_HOUSE, DRUM_KIT_POWER, DRUM_KIT_ELECTRONIC, DRUM_KIT_TR808, DRUM_KIT_DANCE, DRUM_KIT_CR78, DRUM_KIT_TR707, DRUM_KIT_TR909, DRUM_KIT_JAZZ, DRUM_KIT_ORCHESTRA, DRUM_KIT_ETHNIC, DRUM_KIT_KICKSNARE, DRUM_KIT_SFX, DRUM_KIT_COUNT };
enum { SLEEP_DENY_PLAY, SLEEP_ALLOW };
int global_drum_kit = DRUM_KIT_STANDARD;
int global_auto_style = 0; // 0 STANDARD 1 ALL CHIP 2 FM MIX 3 RANDOM 4 GM128
int global_perf_guard = 0; // 0 自動 1 常時軽量 2 OFF
int perf_guard_auto_level = 0; // 自動モードの現在段階 (0..3)
int auto_random_wave[16] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
int global_sleep_mode = SLEEP_DENY_PLAY;

enum { STATE_BROWSER, STATE_PLAYING, STATE_SETTINGS, STATE_LOADING, STATE_THEMES, STATE_VERSION_INFO, STATE_SECRET, STATE_OSTLINK } app_state = STATE_BROWSER;
int settings_return_state = STATE_BROWSER;
int secret_cursor = 0;
bool global_infinite_coins = false;
bool global_show_performance_meter = true;

// WAV書き出し状態（22.05kHz / 16bit / stereo PCM）
FILE* wav_export_file = NULL;
bool wav_exporting = false;
bool wav_export_reached_end = false;
u64 wav_export_data_bytes = 0;
char wav_export_path[512] = {0};
static s16 wav_export_render_buffer[BUF_SIZE * 2] __attribute__((aligned(0x80)));
static char wav_export_io_buffer[64 * 1024];
#define WAV_EXPORT_MAX_CHUNKS 4
#define WAV_EXPORT_FRAME_BUDGET_MS 24

// WAV再生状態（PCM 16bit、mono/stereo、8kHz～48kHz）
FILE* wav_play_file = NULL;
bool wav_playback = false;
bool wav_playback_finished = false;
u32 wav_play_data_offset = 0;
u32 wav_play_data_size = 0;
u32 wav_play_data_position = 0;

// WAV先読みステージング: SDからの読みを64KB単位にまとめ、
// fill中の fread スパイク（カード待ち）を再生経路から切り離す
#define WAV_STAGE_SIZE 65536
static u8 wav_stage[WAV_STAGE_SIZE];
static u32 wav_stage_len = 0;          // ステージ内の有効バイト数
static u32 wav_stage_pos = 0;          // 消費位置
static u32 wav_file_read_position = 0; // ファイルから読み済みのデータ部バイト数

static void wav_stage_reset(void) {
    // 前提: ファイル位置と wav_play_data_position が同期済み（load/seek/巻き戻し直後）
    wav_stage_len = 0;
    wav_stage_pos = 0;
    wav_file_read_position = wav_play_data_position;
}

static bool g_follow_dl;  // 前方宣言 (実体は OST LINK 状態の近くで定義)

static void wav_stage_refill(void) {
    // ステージが空のときだけ呼ぶ
    wav_stage_pos = 0;
    wav_stage_len = 0;
    if (!wav_play_file) return;
    u32 remain = wav_play_data_size - wav_file_read_position;
    if (remain == 0) return;
    u32 want = remain > WAV_STAGE_SIZE ? WAV_STAGE_SIZE : remain;
    size_t got = fread(wav_stage, 1, want, wav_play_file);
    wav_stage_len = (u32)got;
    wav_file_read_position += (u32)got;
    // DL追尾中はEOFラッチを外す（ファイルはまだ伸びている）
    if (got < want && g_follow_dl && wav_play_file) clearerr(wav_play_file);
}
u32 wav_play_sample_rate = SAMPLE_RATE;
u16 wav_play_channels = 2;

// MP3再生状態（minimp3でPCM16へデコードし、WAVと同じ経路で鳴らす）
FILE* mp3_play_file = NULL;
bool mp3_playback = false;
bool mp3_playback_finished = false;
u32 mp3_play_sample_rate = SAMPLE_RATE;
u16 mp3_play_channels = 2;
static mp3dec_t mp3_dec;
static unsigned char mp3_inbuf[16384];
static int mp3_inbuf_len = 0;
static int mp3_inbuf_pos = 0;
static s16 mp3_pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
static int mp3_pcm_frames = 0;
static int mp3_pcm_pos = 0;
static u64 mp3_decoded_frames = 0;
static int mp3_bitrate_kbps = 0;
static long mp3_file_size = 0;
typedef struct {
    u8 bg_r, bg_g, bg_b;
    u8 nrm_r, nrm_g, nrm_b;
    u8 sel_r, sel_g, sel_b;
    u8 val_r, val_g, val_b;
    u8 acc_r, acc_g, acc_b;
    const char* name;
    int cost;
} UITheme;

#define THEME_COUNT 7
#define THEME_DEFAULT 0
#define THEME_GAMING 1
#define THEME_CLASSIC_NIGHT 2
#define THEME_AERO_GLASS 3
#define THEME_INDUSTRIAL_SYNTH 4
#define THEME_DMG_LCD 5
#define THEME_HAKODATE_CHRONO 6
#define CONFIG_THEME_SET_V2 0x32534B4Eu

UITheme themes[THEME_COUNT] = {
    { 0, 0, 0,        200, 200, 200,  255, 255, 50,   100, 255, 150,  100, 200, 255, "Default", 0 },
    { 5, 5, 5,        220, 220, 220,  255, 255, 255, 255, 255, 255,  255, 255, 255, "Gaming RGB", 25 },
    { 10, 10, 20,     200, 220, 255,  255, 255, 100, 100, 255, 150,  100, 150, 255, "Classic Night", 15 },
    { 15, 90, 155,    235, 250, 255,  255, 245, 120, 150, 255, 245,  70, 190, 255,  "Aero Glass", 12 },
    { 12, 14, 14,     220, 225, 220,  255, 184, 55,  80, 240, 190,  255, 135, 25,   "Industrial Synth", 18 },
    { 139, 160, 82,   35, 50, 24,     12, 28, 12,    48, 82, 38,    70, 105, 42,   "DMG LCD", 10 },
    { 7, 12, 24,      238, 244, 255,  255, 220, 105, 120, 220, 255, 255, 178, 72,  "Hakodate Chrono", 250 }
};

int global_current_theme = 0;
uint32_t global_unlocked_themes = 1;

u32 col_bg = 0;
u32 col_text_nrm = 0;
u32 col_text_sel = 0;
u32 col_text_val = 0;
u32 col_accent = 0;

C2D_SpriteSheet bg_top_sheet = NULL;
C2D_SpriteSheet bg_bottom_sheet = NULL;
C2D_SpriteSheet aero_top_sheet = NULL;
C2D_SpriteSheet aero_bottom_sheet = NULL;
C2D_SpriteSheet industrial_top_sheet = NULL;
C2D_SpriteSheet industrial_bottom_sheet = NULL;
C2D_SpriteSheet dmg_top_sheet = NULL;
C2D_SpriteSheet dmg_bottom_sheet = NULL;
C2D_SpriteSheet hakodate_day_sheet = NULL;
C2D_SpriteSheet hakodate_sunset_sheet = NULL;
C2D_SpriteSheet hakodate_night_sheet = NULL;
C2D_SpriteSheet ostlink_logo_sheet = NULL;

u32 get_gaming_color(float phase_offset) {
    u64 time_ms = osGetTime();
    float hue = (float)(time_ms % 3000) / 3000.0f;
    hue += phase_offset;
    if (hue >= 1.0f) hue -= 1.0f;
    if (hue < 0.0f) hue += 1.0f;

    float r = 0, g = 0, b = 0;
    float h = hue * 6.0f;
    int i = (int)h;
    float f = h - i;
    float q = 1.0f - f;
    float t = f;

    switch (i % 6) {
        case 0: r = 1.0f; g = t;    b = 0.0f; break;
        case 1: r = q;    g = 1.0f; b = 0.0f; break;
        case 2: r = 0.0f; g = 1.0f; b = t;    break;
        case 3: r = 0.0f; g = q;    b = 1.0f; break;
        case 4: r = t;    g = 0.0f; b = 1.0f; break;
        case 5: r = 1.0f; g = 0.0f; b = q;    break;
    }

    return C2D_Color32((u8)(r * 255), (u8)(g * 255), (u8)(b * 255), 255);
}


bool needs_draw = true;
int settings_cursor = 0;
// [v2.3.2] GM128 warning gate: 0 = off, >0 = countdown frames left, -1 = ready (A to allow).
int gm128_gate_frames = 0;
static int gm128_beep_off_timer = 0;
int settings_scroll_offset = 0;
int theme_cursor = 0;
int ostlink_cursor = 0;
bool ostlink_playing = false;  // OST LINK のDL曲を再生中（終了時の自動送り抑止用）
// OST LINK ストリーミング再生（DLしながら再生）の追尾状態
static bool g_follow_dl = false;       // DL中のファイルを再生している
static bool g_stream_attempted = false; // このDLで追尾開始を試した
static bool g_streamed_dl = false;     // このDLは追尾再生済み（完了時の再再生を防ぐ）
static bool follow_active(void) {
    return g_follow_dl && ostlink_busy && ostlink_job == 2;
}
int ostlink_scroll = 0;
int theme_scroll_offset = 0;
bool ptmu_available = false;
int virtual_play_coins = 10;
#define SETTINGS_ITEM_COUNT 12

enum {
    LANGUAGE_AUTO,
    LANGUAGE_JAPANESE,
    LANGUAGE_ENGLISH,
    LANGUAGE_CHINESE_SIMPLIFIED,
    LANGUAGE_KOREAN,
    LANGUAGE_COUNT
};
#define LANGUAGE_LAST (LANGUAGE_COUNT - 1)
int global_language = LANGUAGE_AUTO;
int detected_system_language = LANGUAGE_ENGLISH;

// 表示言語ごとに「その字形を出せるフォントがあるか」を保持する。
// 中国語・韓国語の字形は本体の共有フォント（リージョン別アーカイブ）にしか無く、
// 日本国内向け本体には入っていないことがある。無い状態で描画すると豆腐（â ）になる。
bool language_font_available[LANGUAGE_COUNT] = { true, true, true, true, true };

static bool language_needs_cjk_font(int lang) {
    return lang == LANGUAGE_CHINESE_SIMPLIFIED || lang == LANGUAGE_KOREAN;
}

// 実際に描画に使える言語を返す。字形が無い言語は英語へ退避する。
static int renderable_language(int lang) {
    if (language_needs_cjk_font(lang) && !language_font_available[lang]) return LANGUAGE_ENGLISH;
    return lang;
}

static int active_language(void) {
    return global_language == LANGUAGE_AUTO ? detected_system_language : global_language;
}

// 4言語対応の翻訳取得。未翻訳（NULLや空文字）は英語へフォールバックする。
static const char* tr4(const char* japanese, const char* english, const char* chinese, const char* korean) {
    const char* picked = english;
    switch (renderable_language(active_language())) {
        case LANGUAGE_JAPANESE:            picked = japanese; break;
        case LANGUAGE_CHINESE_SIMPLIFIED:  picked = chinese;  break;
        case LANGUAGE_KOREAN:              picked = korean;   break;
        default:                           picked = english;  break;
    }
    if (picked == NULL || picked[0] == '\0') picked = english;
    if (picked == NULL) picked = japanese;
    return picked;
}

// 旧実装互換用。未移行の箇所は日本語以外英語になる。
static const char* tr(const char* japanese, const char* english) {
    return tr4(japanese, english, english, english);
}

static void detect_system_language(void) {
    u8 language = CFG_LANGUAGE_EN;
    if (R_SUCCEEDED(cfguInit())) {
        if (R_SUCCEEDED(CFGU_GetSystemLanguage(&language))) {
            switch (language) {
                case CFG_LANGUAGE_JP: detected_system_language = LANGUAGE_JAPANESE; break;
                case CFG_LANGUAGE_ZH: detected_system_language = LANGUAGE_CHINESE_SIMPLIFIED; break;
                case CFG_LANGUAGE_KO: detected_system_language = LANGUAGE_KOREAN; break;
                default:              detected_system_language = LANGUAGE_ENGLISH; break;
            }
        } else {
            detected_system_language = LANGUAGE_ENGLISH;
        }
        cfguExit();
    }
}

static const char* language_setting_name(void) {
    if (global_language == LANGUAGE_JAPANESE) return "日本語";
    if (global_language == LANGUAGE_ENGLISH) return "English";
    if (global_language == LANGUAGE_CHINESE_SIMPLIFIED)
        return language_font_available[LANGUAGE_CHINESE_SIMPLIFIED] ? "简体中文" : "Chinese (no font)";
    if (global_language == LANGUAGE_KOREAN)
        return language_font_available[LANGUAGE_KOREAN] ? "한국어" : "Korean (no font)";
    return tr4("自動", "Auto", "自动", "자동");
}
bool show_keyboard = false;
int kbd_last_note = -1;

// --- ロード進捗管理用 ---
float loading_progress = 0.0f; // 0.0〜1.0
char loading_filename[MAX_FILENAME] = {0};
enum { LOADING_MIDI, LOADING_SORT };
int loading_kind = LOADING_MIDI;

int channel_program[16] = {0};
int channel_bank[16] = {0};
int channel_override[16] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}; 
int channel_volume_cc[16] = {100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100, 100};
int channel_pan_cc[16] = {64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64};
float channel_pitchbend[16] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
bool channel_mute[16] = {false};
bool channel_solo[16] = {false};
int selected_channel = 0; // タッチキーボード用MIDIチャンネル

// MIDIトラック別ミキサー設定（MIDIチャンネルは規格上16個だが、トラックはそれ以上存在できる）
int track_override[MAX_TRACKS];
// 楽器ピッカー: ジャンル別タブ式。picker_order はジャンル順の全項目(←→送りもこの順)。
// enum値そのものは保存互換のため別管理。
#define PICKER_COUNT 73
static const int picker_order[PICKER_COUNT] = {
    WAVE_AUTO, WAVE_USER,
    WAVE_SQUARE_3, WAVE_SQUARE_6, WAVE_SQUARE_9, WAVE_SQUARE_12, WAVE_SQUARE_18, WAVE_SQUARE_25,
    WAVE_SQUARE_31, WAVE_SQUARE_37, WAVE_SQUARE_43, WAVE_SQUARE_50, WAVE_FAT_SQ, WAVE_SUB_SQ,
    WAVE_SQ_STACK, WAVE_TWIN_SQ,
    WAVE_SAWTOOTH, WAVE_DBL_SAW, WAVE_TRPL_SAW, WAVE_QUAD_SAW, WAVE_SAW_FIFTH, WAVE_SAW_SUB,
    WAVE_SAW_SIN, WAVE_SAW_CHOP, WAVE_STEP_SAW3, WAVE_STEP_SAW4, WAVE_STEP_SAW,
    WAVE_TRIANGLE, WAVE_STEP_TRI, WAVE_HALF_TRI, WAVE_TRI_OCT, WAVE_TRI_SUB, WAVE_SINE,
    WAVE_STEP_SINE, WAVE_STEP_SINE8, WAVE_HALF_SINE, WAVE_SINE_OCT, WAVE_SINE_3RD, WAVE_SINE_5TH,
    WAVE_SIN_SQ, WAVE_CLIP_SINE, WAVE_SINE_PLS,
    WAVE_NOISE, WAVE_HI_NOISE, WAVE_LO_NOISE, WAVE_CHIP_NOISE, WAVE_METAL_NOISE, WAVE_METAL32,
    WAVE_PINK_NOISE, WAVE_FADE_NOISE, WAVE_1BIT_NOISE, WAVE_CRACKLE, WAVE_GATE_NOISE,
    WAVE_FM_BELL, WAVE_FM_BELL2, WAVE_FM_EPIANO, WAVE_FM_BASS, WAVE_FM_LEAD, WAVE_FM_GROWL,
    WAVE_FM_PAD, WAVE_FM_CLAR,
    WAVE_PWM, WAVE_PWM_FAST, WAVE_RING, WAVE_SYNC, WAVE_SYNC_SQ, WAVE_XOR, WAVE_PD_SINE,
    WAVE_PD_SAW, WAVE_ALT_OCT, WAVE_SH_WAVE, WAVE_NOTCH_SQ, WAVE_FOLD_SINE
};
#define GENRE_COUNT 7
static const int genre_start[GENRE_COUNT] = {0, 2, 16, 27, 42, 53, 61};
static const int genre_count[GENRE_COUNT] = {2, 14, 11, 15, 11, 8, 12};
bool picker_open = false;
int picker_cursor = 0;
int picker_genre = 0;
int picker_original = WAVE_AUTO;

const char* genre_name(int g) {
    switch (g) {
        case 0: return tr4("基本", "BASIC", "基本", "기본");
        case 1: return tr4("パルス", "PULSE", "脉冲", "펄스");
        case 2: return tr4("ノコギリ", "SAW", "锯齿", "톱니");
        case 3: return tr4("サイン", "SINE", "正弦", "사인");
        case 4: return tr4("ノイズ", "NOISE", "噪声", "노이즈");
        case 5: return "FM";
        default: return tr4("特殊", "SPECIAL", "特殊", "특수");
    }
}
int picker_global_index(void) { return genre_start[picker_genre] + picker_cursor; }
void picker_set_from_wave(int w) {
    for (int i = 0; i < PICKER_COUNT; i++) {
        if (picker_order[i] != w) continue;
        for (int g = 0; g < GENRE_COUNT; g++) {
            if (i >= genre_start[g] && i < genre_start[g] + genre_count[g]) {
                picker_genre = g;
                picker_cursor = i - genre_start[g];
                return;
            }
        }
    }
}

// ユーザー波形(USER): 32ステップ×16段(-8..+7)。SDに保存して再起動後も残す
#define USER_WAVE_STEPS 32
int8_t user_wave[USER_WAVE_STEPS];
int8_t user_wave_backup[USER_WAVE_STEPS];
bool wave_edit_open = false;
int wave_edit_cursor = 0;

// 試し聞き: 440Hz(A4 = note 69)を約0.6秒鳴らす
int audition_timer = 0;
int audition_track = -1;
int audition_ch = 0;

void save_user_wave() {
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/MIDIPlayer", 0777);
    FILE* f = fopen("sdmc:/3ds/MIDIPlayer/userwave.bin", "wb");
    if (f) { fwrite(user_wave, 1, USER_WAVE_STEPS, f); fclose(f); }
}
void load_user_wave() {
    for (int i = 0; i < USER_WAVE_STEPS; i++) {
        float v = sinf(6.2831853f * (float)i / (float)USER_WAVE_STEPS) * 7.5f;
        int lv = (int)(v >= 0 ? v + 0.5f : v - 0.5f);
        if (lv > 7) lv = 7;
        if (lv < -8) lv = -8;
        user_wave[i] = (int8_t)lv;
    }
    FILE* f = fopen("sdmc:/3ds/MIDIPlayer/userwave.bin", "rb");
    if (f) {
        int8_t buf[USER_WAVE_STEPS];
        if (fread(buf, 1, USER_WAVE_STEPS, f) == (size_t)USER_WAVE_STEPS) {
            for (int i = 0; i < USER_WAVE_STEPS; i++) {
                if (buf[i] > 7) buf[i] = 7;
                if (buf[i] < -8) buf[i] = -8;
                user_wave[i] = buf[i];
            }
        }
        fclose(f);
    }
}

const char* wave_name(int w) {
    switch (w) {
        case WAVE_SQUARE_6: return "SQ 6.3%";
        case WAVE_SQUARE_12: return "SQ 12.5%";
        case WAVE_SQUARE_25: return "SQ 25%";
        case WAVE_SQUARE_37: return "SQ 37.5%";
        case WAVE_SQUARE_50: return "SQ 50%";
        case WAVE_TRIANGLE: return "TRIANGLE";
        case WAVE_SAWTOOTH: return "SAWTOOTH";
        case WAVE_DBL_SAW: return "DBL SAW";
        case WAVE_STEP_SAW: return "STEP SAW";
        case WAVE_SINE: return "SINE";
        case WAVE_STEP_SINE: return "STEP SINE";
        case WAVE_FAT_SQ: return "FAT SQ";
        case WAVE_NOISE: return "NOISE";
        case WAVE_LO_NOISE: return "LO NOISE";
        case WAVE_FADE_NOISE: return "FADE NOISE";
        case WAVE_CHIP_NOISE: return "CHIP NOISE";
        case WAVE_USER: return "USER";
        case WAVE_SQUARE_3: return "SQ 3.1%";
        case WAVE_SQUARE_9: return "SQ 9.4%";
        case WAVE_SQUARE_18: return "SQ 18.8%";
        case WAVE_SQUARE_31: return "SQ 31.3%";
        case WAVE_SQUARE_43: return "SQ 43.8%";
        case WAVE_SUB_SQ: return "SUB SQ";
        case WAVE_SQ_STACK: return "SQ STACK";
        case WAVE_TWIN_SQ: return "TWIN SQ";
        case WAVE_TRPL_SAW: return "TRPL SAW";
        case WAVE_QUAD_SAW: return "QUAD SAW";
        case WAVE_SAW_FIFTH: return "SAW FIFTH";
        case WAVE_SAW_SUB: return "SAW SUB";
        case WAVE_SAW_SIN: return "SAW SIN";
        case WAVE_SAW_CHOP: return "SAW CHOP";
        case WAVE_STEP_SAW3: return "STEP SAW3";
        case WAVE_STEP_SAW4: return "STEP SAW4";
        case WAVE_STEP_TRI: return "STEP TRI";
        case WAVE_HALF_TRI: return "HALF TRI";
        case WAVE_TRI_OCT: return "TRI OCT";
        case WAVE_TRI_SUB: return "TRI SUB";
        case WAVE_STEP_SINE8: return "STEP SINE8";
        case WAVE_HALF_SINE: return "HALF SINE";
        case WAVE_SINE_OCT: return "SINE OCT";
        case WAVE_SINE_3RD: return "SINE 3RD";
        case WAVE_SINE_5TH: return "SINE 5TH";
        case WAVE_SIN_SQ: return "SIN+SQ";
        case WAVE_CLIP_SINE: return "CLIP SINE";
        case WAVE_SINE_PLS: return "SINE PLS";
        case WAVE_HI_NOISE: return "HI NOISE";
        case WAVE_METAL_NOISE: return "METAL NOISE";
        case WAVE_METAL32: return "METAL 32";
        case WAVE_PINK_NOISE: return "PINK NOISE";
        case WAVE_1BIT_NOISE: return "1BIT NOISE";
        case WAVE_CRACKLE: return "CRACKLE";
        case WAVE_GATE_NOISE: return "GATE NOISE";
        case WAVE_FM_BELL: return "FM BELL";
        case WAVE_FM_BELL2: return "FM BELL2";
        case WAVE_FM_EPIANO: return "FM EPIANO";
        case WAVE_FM_BASS: return "FM BASS";
        case WAVE_FM_LEAD: return "FM LEAD";
        case WAVE_FM_GROWL: return "FM GROWL";
        case WAVE_FM_PAD: return "FM PAD";
        case WAVE_FM_CLAR: return "FM CLAR";
        case WAVE_PWM: return "PWM";
        case WAVE_PWM_FAST: return "PWM FAST";
        case WAVE_RING: return "RING";
        case WAVE_SYNC: return "SYNC";
        case WAVE_SYNC_SQ: return "SYNC SQ";
        case WAVE_XOR: return "XOR";
        case WAVE_PD_SINE: return "PD SINE";
        case WAVE_PD_SAW: return "PD SAW";
        case WAVE_ALT_OCT: return "ALT OCT";
        case WAVE_SH_WAVE: return "S&H WAVE";
        case WAVE_NOTCH_SQ: return "NOTCH SQ";
        case WAVE_FOLD_SINE: return "FOLD SINE";
        default: return "AUTO";
    }
}
const char* wave_name_short(int w) {
    if (w == WAVE_FADE_NOISE) return "FADE NOI";
    if (w == WAVE_STEP_SINE) return "STEP SIN";
    if (w == WAVE_STEP_SINE8) return "STEP SIN8";
    if (w == WAVE_METAL_NOISE) return "METAL NOI";
    return wave_name(w);
}
void step_track_override(int track, int dir) {
    int idx = 0;
    for (int i = 0; i < PICKER_COUNT; i++) if (picker_order[i] == track_override[track]) { idx = i; break; }
    idx = (idx + dir + PICKER_COUNT) % PICKER_COUNT;
    track_override[track] = picker_order[idx];
}
int track_volume[MAX_TRACKS];
int track_pan[MAX_TRACKS];
bool track_mute[MAX_TRACKS];
bool track_solo[MAX_TRACKS];
int track_last_channel[MAX_TRACKS];
char track_name[MAX_TRACKS][40];
char track_instrument[MAX_TRACKS][32];
int selected_track = 0;
int track_scroll_offset = 0;

float global_tempo_scale = 1.0f;
int global_transpose = 0;

double total_time_sec = 0.0;
double current_time_sec = 0.0;
double current_bpm = 120.0;
int global_master_volume = 100;

long global_midi_size = 0;       
float channel_peak[16] = {0.0f}; 
int top_screen_mode = 0;         // 0=OSC, 1=METER, 2=STARS, 3=PIANO, 4=CUBE, 5=SPECT, 6=INFO
bool is_key_locked = false;      
bool paused = false;             // 一時停止フラグ
float audio_cpu_load = 0.0f;     // 1バッファの再生時間に対する音声合成時間の割合

// [v2.1.0 perfguard] 音声合成の負荷が高い間は上画面の描画を段階的に間引いて音へ処理を回す。
static int perf_guard_heavy_frames = 0;
static int perf_guard_light_frames = 0;
static unsigned perf_frame_counter = 0;
int perf_guard_level(void) {
    if (global_perf_guard == 2) return 0;
    if (global_perf_guard == 1) return 2;
    return perf_guard_auto_level;
}
void perf_guard_update(bool playing) {
    perf_frame_counter++;
    if (!playing || global_perf_guard != 0) { perf_guard_heavy_frames = 0; perf_guard_light_frames = 0; return; }
    if (audio_cpu_load > 0.85f) {
        perf_guard_light_frames = 0;
        if (++perf_guard_heavy_frames >= 120 && perf_guard_auto_level < 3) { perf_guard_auto_level++; perf_guard_heavy_frames = 0; }
    } else if (audio_cpu_load < 0.50f) {
        perf_guard_heavy_frames = 0;
        if (++perf_guard_light_frames >= 600 && perf_guard_auto_level > 0) { perf_guard_auto_level--; perf_guard_light_frames = 0; }
    } else { perf_guard_heavy_frames = 0; perf_guard_light_frames = 0; }
}
char system_clock_text[6] = "--:--";
u8 system_battery_level = 0;
u8 system_charge_state = 0;
u64 system_status_last_ms = 0;
bool completion_notification_pending = false;
bool completion_led_active = false;
u64 completion_led_off_ms = 0;

const char* get_view_mode_name(int mode) {
    switch (mode) {
        case 0: return "OSC";
        case 1: return "METER";
        case 2: return "STARS";
        case 3: return "PIANO";
        case 4: return "CUBE";
        case 5: return "SPECT";
        case 6: return "INFO";
        case 7: return "TAG";
        default: return "OSC";
    }
}

bool is_view_mode_available(int mode) {
    if (!wav_playback && !mp3_playback) return mode >= 0 && mode < 7;
    // WAVにはMIDIノート列がないためPIANOとMIDIノート式SPECTは表示しない。
    // TAG (ID3) はMP3のときだけ。
    return mode == 0 || mode == 1 || mode == 2 || mode == 4 || mode == 6 ||
           (mode == 7 && mp3_playback);
}

void cycle_top_screen_mode() {
    do {
        top_screen_mode = (top_screen_mode + 1) % 8;
    } while (!is_view_mode_available(top_screen_mode));
}

bool update_system_status() {
    bool changed = false;
    time_t now = time(NULL);
    struct tm local_tm;
    char clock_now[6];
    if (localtime_r(&now, &local_tm)) {
        snprintf(clock_now, sizeof(clock_now), "%02d:%02d", local_tm.tm_hour, local_tm.tm_min);
        if (strcmp(clock_now, system_clock_text) != 0) {
            memcpy(system_clock_text, clock_now, sizeof(system_clock_text));
            changed = true;
        }
    }

    u64 now_ms = osGetTime();
    if (system_status_last_ms == 0 || now_ms - system_status_last_ms >= 5000) {
        system_status_last_ms = now_ms;
        if (ptmu_available && R_SUCCEEDED(ptmuInit())) {
            u8 level = system_battery_level;
            u8 charging = system_charge_state;
            if (R_SUCCEEDED(PTMU_GetBatteryLevel(&level)) && level != system_battery_level) {
                system_battery_level = level;
                changed = true;
            }
            if (R_SUCCEEDED(PTMU_GetBatteryChargeState(&charging)) && charging != system_charge_state) {
                system_charge_state = charging;
                changed = true;
            }
            ptmuExit();
        }
    }
    return changed;
}

void set_completion_led_pattern(bool enabled) {
    if (R_FAILED(mcuHwcInit())) return;
    // 通知LEDパターンの型は libctru の版で名前が違う (旧: InfoLedPattern /
    // 新: MCU_InfoLedPattern) が、先頭の制御3バイト (delay / smoothing /
    // loopDelay) の後ろに色パターンが並ぶバイナリレイアウトは同一。
    // 型名・メンバー名へ依存しないよう、100バイトのバイト列として組み立てる。
    u8 raw_pattern[100];
    memset(raw_pattern, 0, sizeof(raw_pattern));
    raw_pattern[0] = 2;       // delay: 1/8秒ごとに次の値
    raw_pattern[1] = 0;       // smoothing
    raw_pattern[2] = 0;       // loopDelay
    if (enabled) {
        // 制御3バイトより後ろの色データを直接白で埋める。
        memset(raw_pattern + 3, 0xFF, sizeof(raw_pattern) - 3);
    }
    MCUHWC_SetInfoLedPattern((const void*)raw_pattern);
    mcuHwcExit();
}

void request_completion_notification() {
    completion_notification_pending = true;
}

void service_completion_notification() {
    u64 now_ms = osGetTime();
    if (completion_notification_pending) {
        completion_notification_pending = false;
        set_completion_led_pattern(true);
        completion_led_active = true;
        completion_led_off_ms = now_ms + 5000;
    }
    if (completion_led_active && now_ms >= completion_led_off_ms) {
        set_completion_led_pattern(false);
        completion_led_active = false;
    }
}

// --- ステレオ・ディレイ（エコー）エフェクト用のバッファと変数 ---
#define DELAY_BUF_SIZE 11025 // 22050Hzで最大0.5秒のディレイ
float delay_buf_L[DELAY_BUF_SIZE] = {0};
float delay_buf_R[DELAY_BUF_SIZE] = {0};
int delay_ptr = 0;
bool global_delay_enabled = true;
float global_delay_feedback = 0.45f; // フィードバック量
float global_delay_mix = 0.35f;      // ディレイ音のブレンド量

// --- リバーブエフェクト用（簡易コムフィルタ×4本） ---
// それぞれ素数に近い長さにして音の濁りを軽減
#define REVERB_COMB_COUNT 4
const int reverb_comb_sizes[REVERB_COMB_COUNT] = { 1116, 1188, 1277, 1356 }; // サンプル数
float reverb_comb_buf[REVERB_COMB_COUNT][1356] = {{0}};
int reverb_comb_ptr[REVERB_COMB_COUNT] = {0};
bool global_reverb_enabled = false;
float global_reverb_mix = 0.30f;   // ドライ/ウェットのブレンド量
float global_reverb_decay = 0.55f; // 残響の減衰（フィードバック量）

// --- 3Dスターフィールド（星空）エフェクト用の構造体と変数 ---
typedef struct {
    float x, y, z;
    u32 color;
} Star;
#define MAX_STARS 120
Star stars[MAX_STARS];

// --- ピアノロール用の構造体と変数 ---
typedef struct {
    float start_time; // 発音開始時間（秒）
    float end_time;   // 消音時間（秒）
    u8 note;          // ノート番号 (0-127)
    u8 channel;       // チャンネル (0-15)
} MidiNoteEvent;

#define MAX_NOTE_EVENTS 65536
MidiNoteEvent note_events[MAX_NOTE_EVENTS];
int note_event_count = 0;

// パース中の一時状態
float calc_note_on_time[16][128];


void clear_pianoroll() {
}

bool is_black_key(int note) {
    int k = note % 12;
    return (k == 1 || k == 3 || k == 6 || k == 8 || k == 10);
}

u32 get_channel_color(int ch) {
    if (global_current_theme == THEME_DMG_LCD) {
        static const u8 dmg_colors[4][3] = {
            { 15, 35, 15 }, { 35, 65, 28 }, { 55, 90, 38 }, { 75, 115, 48 }
        };
        int idx = ch & 3;
        return C2D_Color32(dmg_colors[idx][0], dmg_colors[idx][1], dmg_colors[idx][2], 255);
    }
    switch (ch) {
        case 0:  return C2D_Color32(255, 100, 100, 255); // 赤
        case 1:  return C2D_Color32(255, 170, 100, 255); // オレンジ
        case 2:  return C2D_Color32(255, 255, 100, 255); // 黄
        case 3:  return C2D_Color32(170, 255, 100, 255); // 黄緑
        case 4:  return C2D_Color32(100, 255, 100, 255); // 緑
        case 5:  return C2D_Color32(100, 255, 170, 255); // エメラルド
        case 6:  return C2D_Color32(100, 255, 255, 255); // シアン
        case 7:  return C2D_Color32(100, 170, 255, 255); // 青
        case 8:  return C2D_Color32(100, 100, 255, 255); // 濃青
        case 9:  return C2D_Color32(200, 200, 200, 255); // ドラムはグレー
        case 10: return C2D_Color32(170, 100, 255, 255); // 紫
        case 11: return C2D_Color32(255, 100, 255, 255); // マゼンタ
        case 12: return C2D_Color32(255, 100, 170, 255); // ピンク
        case 13: return C2D_Color32(200, 150, 100, 255); // 茶
        case 14: return C2D_Color32(150, 255, 200, 255); // ミント
        case 15: return C2D_Color32(220, 220, 255, 255); // パステルブルー
        default: return C2D_Color32(255, 255, 255, 255);
    }
}


// --- 検索（サーチ）機能用の変数群 ---
char search_query[MAX_FILENAME] = {0};
FileEntry filtered_file_list[MAX_FILES];
int filtered_file_count = 0;

// --- citro2d システム共有フォント/レンダリング用変数 ---
C2D_Font system_font = NULL;
C2D_TextBuf g_text_buf = NULL;
bool font_initialized = false;
#define FONT_SCALE 0.50f

// GPU描画ターゲット
C3D_RenderTarget* top_target = NULL;
C3D_RenderTarget* top_right_target = NULL;
C3D_RenderTarget* btm_target = NULL;

u32 map_theme_color(u32 color) {
    if (color == C2D_Color32(255, 255, 255, 255) || color == C2D_Color32(220, 220, 220, 255) || color == C2D_Color32(200, 200, 200, 255)) {
        return col_text_nrm;
    }
    if (color == C2D_Color32(255, 255, 50, 255)) {
        return col_text_sel;
    }
    if (color == C2D_Color32(100, 255, 150, 255) || color == C2D_Color32(100, 220, 255, 255) || color == C2D_Color32(150, 200, 255, 255) || color == C2D_Color32(100, 200, 255, 255)) {
        return col_text_val;
    }
    return color;
}

// 文字列描画ヘルパー関数 (citro2d)
void draw_shared_string(float x, float y, float scale, u32 color, const char* str) {
    if (!g_text_buf || !str || strlen(str) == 0) return;
    color = map_theme_color(color);
    C2D_Text text;
    if (system_font != NULL) {
        C2D_TextFontParse(&text, system_font, g_text_buf, str);
    } else {
        C2D_TextParse(&text, g_text_buf, str);
    }
    C2D_TextOptimize(&text);
    C2D_DrawText(&text, C2D_WithColor, x, y, 0.95f, scale, scale, color);
}

// スキンの色変換を通さない状態文字・負荷メーター表示用。
void draw_shared_string_raw(float x, float y, float scale, u32 color, const char* str) {
    if (!g_text_buf || !str || strlen(str) == 0) return;
    C2D_Text text;
    if (system_font != NULL) {
        C2D_TextFontParse(&text, system_font, g_text_buf, str);
    } else {
        C2D_TextParse(&text, g_text_buf, str);
    }
    C2D_TextOptimize(&text);
    C2D_DrawText(&text, C2D_WithColor, x, y, 0.95f, scale, scale, color);
}

void draw_shared_string_raw_f(float x, float y, float scale, u32 color, const char* fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    draw_shared_string_raw(x, y, scale, color, buf);
}

// 背景パネルやバッジを使わず、黒い1px影と文字だけで確実に読ませる。
void draw_plain_string(float x, float y, float scale, u32 color, const char* str) {
    draw_shared_string_raw(x + 1.0f, y + 1.0f, scale, C2D_Color32(0, 0, 0, 255), str);
    draw_shared_string_raw(x, y, scale, color, str);
}

void draw_plain_string_f(float x, float y, float scale, u32 color, const char* fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    draw_plain_string(x, y, scale, color, buf);
}

// 書式付き文字列描画ヘルパー関数 (citro2d)
void draw_shared_string_f(float x, float y, float scale, u32 color, const char* fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    draw_shared_string(x, y, scale, color, buf);
}

// --- 検索機能: ファイルリスト絞り込みフィルタ ---
void filter_file_list() {
    if (strlen(search_query) == 0) {
        filtered_file_count = file_count;
        for (int i = 0; i < file_count; i++) {
            filtered_file_list[i] = file_list[i];
        }
        return;
    }
    
    filtered_file_count = 0;
    // 検索中は親ディレクトリに戻るための ".." があれば、それを検索に関わらず先頭に残しておくと便利
    if (file_count > 0 && strcmp(file_list[0].name, "..") == 0) {
        filtered_file_list[filtered_file_count++] = file_list[0];
    }

    for (int i = 0; i < file_count; i++) {
        if (strcmp(file_list[i].name, "..") == 0) continue;
        if (strcasestr(file_list[i].name, search_query) != NULL) {
            filtered_file_list[filtered_file_count++] = file_list[i];
            if (filtered_file_count >= MAX_FILES) break;
        }
    }
}

// --- 3DSシステムキーボード（ソフトウェアキーボード）を起動 ---
void open_ostlink_url_keyboard() {
    SwkbdState swkbd;
    swkbdInit(&swkbd, SWKBD_TYPE_NORMAL, 2, -1);
    swkbdSetValidation(&swkbd, SWKBD_ANYTHING, 0, 0);
    swkbdSetHintText(&swkbd, "OST Player URL (http://.../vita?t=...)");

    char mybuf[512] = {0};
    SwkbdButton button = swkbdInputText(&swkbd, mybuf, sizeof(mybuf));

    if (button != SWKBD_BUTTON_NONE) {
        if (ostlink_set_config_from_url(mybuf)) {
            ostlink_cursor = 0;
            ostlink_scroll = 0;
            ostlink_start_fetch();
        }
    }
    needs_draw = true;
}

void open_search_keyboard() {
    SwkbdState swkbd;
    swkbdInit(&swkbd, SWKBD_TYPE_NORMAL, 2, -1);
    swkbdSetValidation(&swkbd, SWKBD_ANYTHING, 0, 0);
    swkbdSetFeatures(&swkbd, SWKBD_MULTILINE);
    swkbdSetHintText(&swkbd, tr4("検索したい文字を入力してください...", "Enter a search term...", "请输入要搜索的内容...", "검색할 내용을 입력하세요..."));
    
    char mybuf[MAX_FILENAME] = {0};
    SwkbdButton button = swkbdInputText(&swkbd, mybuf, sizeof(mybuf));
    
    if (button != SWKBD_BUTTON_NONE) {
        strncpy(search_query, mybuf, sizeof(search_query));
        filter_file_list();
        selected_file = 0;
        scroll_offset = 0;
        needs_draw = true;
    }
}

// --- URLからMIDIを取得 (ブラウザで L ボタン) ---
// 入力されたURLへ urlfetch を開始するだけ。取得は裏スレッドで走り、
// 進捗と結果はブラウザのステータス行に出る。保存先は現在のフォルダ。
void open_url_fetch_keyboard() {
    SwkbdState swkbd;
    swkbdInit(&swkbd, SWKBD_TYPE_NORMAL, 2, -1);
    swkbdSetValidation(&swkbd, SWKBD_ANYTHING, 0, 0);
    swkbdSetHintText(&swkbd, tr4("MIDIのURL (https://is.gd/... など)", "MIDI URL (https://is.gd/...)", "MIDI 的 URL (https://is.gd/...)", "MIDI URL (https://is.gd/...)"));

    char mybuf[1024] = {0};
    SwkbdButton button = swkbdInputText(&swkbd, mybuf, sizeof(mybuf));

    if (button != SWKBD_BUTTON_NONE && mybuf[0]) {
        urlfetch_start(mybuf, current_dir_path);
    }
    needs_draw = true;
}

// --- 全体設定の保存・読み込み ---
// 簡体字中国語・韓国語の字形は共有フォントのリージョン別アーカイブにしか入っていないため、
// 表示言語に合わせてシステムフォントを差し替える。失敗時は従来のフォントを維持する。
int loaded_font_language = -1;

// フォントが指定コードポイントの字形を持っているか判定する。
// 未定義コードポイント（私用領域）と同じ結果なら「字形なし」と見なす。
static bool font_has_glyph(C2D_Font font, u32 codepoint) {
    int missing = C2D_FontGlyphIndexFromCodePoint(font, 0xE000);
    int index = C2D_FontGlyphIndexFromCodePoint(font, codepoint);
    if (index < 0) return false;
    return index != missing;
}

// 代表的な字形を試して、中国語・韓国語が描画可能かを更新する。
static void update_language_font_availability(C2D_Font font) {
    // 语（U+8BED）と设（U+8BBE）で簡体字を判定
    language_font_available[LANGUAGE_CHINESE_SIMPLIFIED] =
        font_has_glyph(font, 0x8BED) && font_has_glyph(font, 0x8BBE);
    // 한（U+D55C）と설（U+C124）でハングルを判定
    language_font_available[LANGUAGE_KOREAN] =
        font_has_glyph(font, 0xD55C) && font_has_glyph(font, 0xC124);
}

// 表示言語に合わせてフォントを差し替える。優先順位は
//   1) romfs:/cjk.bcfnt（同梱フォント。ROMFS を有効にした場合のみ存在する）
//   2) 本体共有フォントのリージョン別アーカイブ（CHN / KOR）
//   3) 日本語フォント（最終フォールバック。中韓字形は出ないので英語表示に退避する）
void apply_language_font(void) {
    int lang = active_language();
    if (lang == loaded_font_language) return;

    CFG_Region region = CFG_REGION_JPN;
    if (lang == LANGUAGE_CHINESE_SIMPLIFIED) region = CFG_REGION_CHN;
    else if (lang == LANGUAGE_KOREAN) region = CFG_REGION_KOR;

    C2D_Font loaded = NULL;

    if (language_needs_cjk_font(lang)) {
        // 同梱フォントがあれば最優先で使う（本体リージョンに依存しない）
        loaded = C2D_FontLoad("romfs:/cjk.bcfnt");
    }

    if (loaded == NULL) {
        if (R_FAILED(fontEnsureMapped())) return;
        loaded = C2D_FontLoadSystem(region);
    }

    bool fell_back = false;
    if (loaded == NULL && region != CFG_REGION_JPN) {
        loaded = C2D_FontLoadSystem(CFG_REGION_JPN);
        fell_back = true;
    }
    if (loaded == NULL) return;

    if (g_text_buf) C2D_TextBufClear(g_text_buf);
    if (system_font != NULL) C2D_FontFree(system_font);
    system_font = loaded;

    // 差し替えた結果で実際に字形が出せるかを判定する
    update_language_font_availability(system_font);

    if (fell_back || (language_needs_cjk_font(lang) && !language_font_available[lang])) {
        // 中韓フォントが用意できなかった本体。次回また試せるよう記録は残さない
        loaded_font_language = -1;
    } else {
        loaded_font_language = lang;
    }
    needs_draw = true;
}

void save_config() {
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/MIDIPlayer", 0777);
    
    FILE *f = fopen("sdmc:/3ds/MIDIPlayer/config.bin", "wb");
    if (f) {
        fwrite(&global_master_volume, sizeof(int), 1, f);
        fwrite(&global_delay_enabled, sizeof(bool), 1, f);
        fwrite(&global_reverb_enabled, sizeof(bool), 1, f);
        fwrite(&global_reverb_mix, sizeof(float), 1, f);
        fwrite(&global_reverb_decay, sizeof(float), 1, f);
        fwrite(&global_drum_kit, sizeof(int), 1, f);
        fwrite(&global_sleep_mode, sizeof(int), 1, f);
        fwrite(&global_current_theme, sizeof(int), 1, f);
        fwrite(&global_unlocked_themes, sizeof(uint32_t), 1, f);
        fwrite(&virtual_play_coins, sizeof(int), 1, f);
        fwrite(&global_infinite_coins, sizeof(bool), 1, f);
        uint32_t theme_set_version = CONFIG_THEME_SET_V2;
        fwrite(&theme_set_version, sizeof(uint32_t), 1, f);
        fwrite(&global_show_performance_meter, sizeof(bool), 1, f);
        fwrite(&global_language, sizeof(int), 1, f);
        fwrite(&global_auto_style, sizeof(int), 1, f);
        fwrite(&global_perf_guard, sizeof(int), 1, f);
        fclose(f);
    }
    aptSetSleepAllowed(global_sleep_mode == SLEEP_ALLOW);
}

void load_config() {
    FILE *f = fopen("sdmc:/3ds/MIDIPlayer/config.bin", "rb");
    if (f) {
        fread(&global_master_volume, sizeof(int), 1, f);
        fread(&global_delay_enabled, sizeof(bool), 1, f);
        fread(&global_reverb_enabled, sizeof(bool), 1, f);
        fread(&global_reverb_mix, sizeof(float), 1, f);
        fread(&global_reverb_decay, sizeof(float), 1, f);
        fread(&global_drum_kit, sizeof(int), 1, f);
        fread(&global_sleep_mode, sizeof(int), 1, f);
        fread(&global_current_theme, sizeof(int), 1, f);
        fread(&global_unlocked_themes, sizeof(uint32_t), 1, f);
        fread(&virtual_play_coins, sizeof(int), 1, f);
        if (fread(&global_infinite_coins, sizeof(bool), 1, f) != 1) {
            global_infinite_coins = false;
        }
        uint32_t theme_set_version = 0;
        fread(&theme_set_version, sizeof(uint32_t), 1, f);
        if (fread(&global_show_performance_meter, sizeof(bool), 1, f) != 1) {
            global_show_performance_meter = true;
        }
        if (fread(&global_language, sizeof(int), 1, f) != 1) {
            global_language = LANGUAGE_AUTO;
        }
        if (fread(&global_auto_style, sizeof(int), 1, f) != 1) {
            global_auto_style = 0;
        }
        if (global_auto_style < 0 || global_auto_style > 4) global_auto_style = 0;
        if (fread(&global_perf_guard, sizeof(int), 1, f) != 1) {
            global_perf_guard = 0;
        }
        if (global_perf_guard < 0 || global_perf_guard > 2) global_perf_guard = 0;
        fclose(f);
        if (global_master_volume < 0) global_master_volume = 0;
        if (global_master_volume > 100) global_master_volume = 100;
        if (global_language < LANGUAGE_AUTO || global_language > LANGUAGE_LAST) global_language = LANGUAGE_AUTO;

        // 13テーマ版の設定を、Default / Gaming RGB / Classic Nightの3テーマ版へ移行。
        if (theme_set_version != CONFIG_THEME_SET_V2) {
            int old_theme = global_current_theme;
            uint32_t old_unlocked = global_unlocked_themes;
            global_current_theme = (old_theme == 11) ? THEME_GAMING :
                                   (old_theme == 12) ? THEME_CLASSIC_NIGHT : THEME_DEFAULT;
            if (old_unlocked == 0xFFFFFFFFu) {
                global_unlocked_themes = 0xFFFFFFFFu;
            } else {
                global_unlocked_themes = 1u << THEME_DEFAULT;
                if (old_unlocked & (1u << 11)) global_unlocked_themes |= 1u << THEME_GAMING;
                if (old_unlocked & (1u << 12)) global_unlocked_themes |= 1u << THEME_CLASSIC_NIGHT;
            }
        }
        if (global_current_theme < 0 || global_current_theme >= THEME_COUNT) global_current_theme = 0;
        if ((global_unlocked_themes & 1) == 0) global_unlocked_themes |= 1; // 初期テーマは常に開放
    } else {
        global_master_volume = 100;
        global_delay_enabled = true;
        global_reverb_enabled = false;
        global_reverb_mix = 0.30f;
        global_reverb_decay = 0.55f;
        global_drum_kit = DRUM_KIT_STANDARD;
        global_sleep_mode = SLEEP_DENY_PLAY;
        global_current_theme = 0;
        global_unlocked_themes = 1;
        virtual_play_coins = 10;
        global_infinite_coins = false;
        global_show_performance_meter = true;
        global_language = LANGUAGE_AUTO;
        save_config();
    }
    aptSetSleepAllowed(global_sleep_mode == SLEEP_ALLOW);
}

// --- 個別MIDI設定の保存・読み込み ---
void reset_track_settings() {
    for (int t = 0; t < MAX_TRACKS; t++) {
        track_override[t] = WAVE_AUTO;
        track_volume[t] = 127;
        track_pan[t] = 64;
        track_mute[t] = false;
        track_solo[t] = false;
        track_last_channel[t] = -1;
    }
    selected_track = 0;
    track_scroll_offset = 0;
}

void save_midi_settings(const char* midi_filename) {
    if (!midi_filename) return;
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/MIDIPlayer", 0777);
    mkdir("sdmc:/3ds/MIDIPlayer/saves", 0777);
    
    char path[512];
    snprintf(path, sizeof(path), "sdmc:/3ds/MIDIPlayer/saves/%s.cfg", midi_filename);
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(&global_tempo_scale, sizeof(float), 1, f);
        fwrite(&global_transpose, sizeof(int), 1, f);
        fwrite(channel_override, sizeof(int), 16, f);
        fwrite(channel_mute, sizeof(bool), 16, f);
        fwrite(channel_solo, sizeof(bool), 16, f);
        fwrite(channel_volume_cc, sizeof(int), 16, f);
        fwrite(channel_pan_cc, sizeof(int), 16, f);
        const char track_magic[4] = {'T', 'R', 'K', '1'};
        fwrite(track_magic, 1, 4, f);
        fwrite(track_override, sizeof(int), MAX_TRACKS, f);
        fwrite(track_mute, sizeof(bool), MAX_TRACKS, f);
        fwrite(track_solo, sizeof(bool), MAX_TRACKS, f);
        fwrite(track_volume, sizeof(int), MAX_TRACKS, f);
        fwrite(track_pan, sizeof(int), MAX_TRACKS, f);
        fclose(f);
    }
}

void load_midi_settings(const char* midi_filename) {
    if (!midi_filename) return;
    reset_track_settings();
    char path[512];
    snprintf(path, sizeof(path), "sdmc:/3ds/MIDIPlayer/saves/%s.cfg", midi_filename);
    FILE *f = fopen(path, "rb");
    if (f) {
        fread(&global_tempo_scale, sizeof(float), 1, f);
        fread(&global_transpose, sizeof(int), 1, f);
        fread(channel_override, sizeof(int), 16, f);
        fread(channel_mute, sizeof(bool), 16, f);
        fread(channel_solo, sizeof(bool), 16, f);
        fread(channel_volume_cc, sizeof(int), 16, f);
        fread(channel_pan_cc, sizeof(int), 16, f);
        char track_magic[4];
        if (fread(track_magic, 1, 4, f) == 4 && memcmp(track_magic, "TRK1", 4) == 0) {
            fread(track_override, sizeof(int), MAX_TRACKS, f);
            fread(track_mute, sizeof(bool), MAX_TRACKS, f);
            fread(track_solo, sizeof(bool), MAX_TRACKS, f);
            fread(track_volume, sizeof(int), MAX_TRACKS, f);
            fread(track_pan, sizeof(int), MAX_TRACKS, f);
        }
        fclose(f);
    } else {
        // 設定ファイルがない場合はデフォルトに戻す
        global_tempo_scale = 1.0f;
        global_transpose = 0;
        for(int i = 0; i < 16; i++) {
            channel_override[i] = WAVE_AUTO;
            channel_mute[i] = false;
            channel_solo[i] = false;
            channel_volume_cc[i] = 100;
            channel_pan_cc[i] = 64;
        }
    }
}

typedef struct {
    bool active;
    float phase;
    float phase_inc;
    int note;
    int render_note; 
    int channel;
    int waveform;
    float velocity;
    
    int env_state;
    float env_val;
    float attack_rate;
    float decay_rate;
    float sustain_level;
    float release_rate;

    float lfo_phase;
    float filter_state;
    int track; // -1はタッチキーボード、0以上はMIDIトラック番号
    int drum_voice;
    float drum_age;
    float drum_phase2;
    float drum_phase2_inc;
    float drum_hp_in;
    float drum_hp_out;
    float sub_phase;
    float noise_held;
    int noise_timer;
    int cycle_count;
    float pink_state;
    int8_t sh_steps[8];
} Oscillator;

Oscillator oscs[MAX_OSC];

int channel_modulation[16] = {0};
int channel_cutoff[16] = {127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127};

int auto_wave_standard(int prog) {
    if (prog >= 0 && prog <= 7) return WAVE_TRIANGLE;
    if (prog >= 8 && prog <= 15) return WAVE_FM_BELL;
    if (prog >= 16 && prog <= 23) return WAVE_SQUARE_50;
    if (prog >= 24 && prog <= 31) return WAVE_SQUARE_12;
    if (prog >= 32 && prog <= 39) return WAVE_FAT_SQ;
    if (prog >= 40 && prog <= 47) return WAVE_TRIANGLE;
    if (prog >= 48 && prog <= 55) return WAVE_STEP_SAW;
    if (prog >= 56 && prog <= 63) return WAVE_SAWTOOTH;
    if (prog >= 64 && prog <= 71) return WAVE_SQUARE_25;
    if (prog >= 72 && prog <= 79) return WAVE_STEP_SINE;
    if (prog >= 80 && prog <= 87) return WAVE_DBL_SAW;
    if (prog >= 88 && prog <= 95) return WAVE_STEP_SAW;
    if (prog >= 96 && prog <= 103) return WAVE_CHIP_NOISE;
    if (prog >= 104 && prog <= 111) return WAVE_SQUARE_12;
    if (prog >= 112 && prog <= 119) return WAVE_SQUARE_6;
    if (prog >= 120 && prog <= 127) return WAVE_NOISE;
    return WAVE_SQUARE_50;
}
int auto_wave_allchip(int prog) {
    if (prog >= 0 && prog <= 7) return WAVE_SQUARE_25;
    if (prog >= 8 && prog <= 15) return WAVE_SQUARE_12;
    if (prog >= 16 && prog <= 23) return WAVE_SQUARE_50;
    if (prog >= 24 && prog <= 31) return WAVE_SQUARE_37;
    if (prog >= 32 && prog <= 39) return WAVE_FAT_SQ;
    if (prog >= 40 && prog <= 47) return WAVE_STEP_SAW;
    if (prog >= 48 && prog <= 55) return WAVE_SAWTOOTH;
    if (prog >= 56 && prog <= 63) return WAVE_DBL_SAW;
    if (prog >= 64 && prog <= 71) return WAVE_SQUARE_25;
    if (prog >= 72 && prog <= 79) return WAVE_SQUARE_6;
    if (prog >= 80 && prog <= 87) return WAVE_TRPL_SAW;
    if (prog >= 88 && prog <= 95) return WAVE_PWM;
    if (prog >= 96 && prog <= 103) return WAVE_CHIP_NOISE;
    if (prog >= 104 && prog <= 111) return WAVE_SQUARE_18;
    if (prog >= 112 && prog <= 119) return WAVE_METAL_NOISE;
    if (prog >= 120 && prog <= 127) return WAVE_NOISE;
    return WAVE_SQUARE_50;
}
int auto_wave_fmmix(int prog) {
    if (prog >= 0 && prog <= 7) return WAVE_FM_EPIANO;
    if (prog >= 8 && prog <= 15) return WAVE_FM_BELL;
    if (prog >= 16 && prog <= 23) return WAVE_FM_BASS;
    if (prog >= 24 && prog <= 31) return WAVE_FM_LEAD;
    if (prog >= 32 && prog <= 39) return WAVE_FM_BASS;
    if (prog >= 40 && prog <= 47) return WAVE_FM_PAD;
    if (prog >= 48 && prog <= 55) return WAVE_FM_PAD;
    if (prog >= 56 && prog <= 63) return WAVE_FM_GROWL;
    if (prog >= 64 && prog <= 71) return WAVE_FM_CLAR;
    if (prog >= 72 && prog <= 79) return WAVE_STEP_SINE;
    if (prog >= 80 && prog <= 87) return WAVE_FM_LEAD;
    if (prog >= 88 && prog <= 95) return WAVE_FM_PAD;
    if (prog >= 96 && prog <= 103) return WAVE_CHIP_NOISE;
    if (prog >= 104 && prog <= 111) return WAVE_SQUARE_12;
    if (prog >= 112 && prog <= 119) return WAVE_FM_BELL2;
    if (prog >= 120 && prog <= 127) return WAVE_NOISE;
    return WAVE_SQUARE_50;
}
// [v2.2.0 GM128] AUTO style 4: GM 128 programs, one instrument definition each.
typedef struct { int wave; float atk, dec, sus, rel, gain; int oct; } GMInst;
static const GMInst GM128[128] = {
    { WAVE_TRIANGLE, 0.005f, 0.45f, 0.18f, 0.25f, 1.10f, 0 }, // 0 Acoustic Grand
    { WAVE_TRI_OCT, 0.004f, 0.38f, 0.15f, 0.22f, 1.00f, 0 }, // 1 Bright Piano
    { WAVE_FM_EPIANO, 0.005f, 0.40f, 0.20f, 0.25f, 1.00f, 0 }, // 2 Electric Grand
    { WAVE_SQUARE_25, 0.005f, 0.30f, 0.12f, 0.18f, 0.90f, 0 }, // 3 Honky-tonk
    { WAVE_FM_EPIANO, 0.008f, 0.55f, 0.30f, 0.30f, 0.95f, 0 }, // 4 E.Piano 1
    { WAVE_SINE_3RD, 0.008f, 0.65f, 0.35f, 0.35f, 0.90f, 0 }, // 5 E.Piano 2
    { WAVE_SQUARE_12, 0.003f, 0.22f, 0.08f, 0.12f, 0.85f, 0 }, // 6 Harpsichord
    { WAVE_FAT_SQ, 0.003f, 0.18f, 0.10f, 0.10f, 0.90f, 0 }, // 7 Clavinet
    { WAVE_FM_BELL, 0.004f, 0.50f, 0.10f, 0.30f, 0.90f, 1 }, // 8 Celesta
    { WAVE_SINE_OCT, 0.003f, 0.35f, 0.05f, 0.20f, 0.85f, 1 }, // 9 Glockenspiel
    { WAVE_FM_BELL2, 0.004f, 0.60f, 0.08f, 0.35f, 0.85f, 1 }, // 10 Music Box
    { WAVE_SINE, 0.010f, 0.80f, 0.25f, 0.45f, 0.90f, 0 }, // 11 Vibraphone
    { WAVE_TRIANGLE, 0.004f, 0.25f, 0.05f, 0.15f, 1.00f, 0 }, // 12 Marimba
    { WAVE_SQUARE_37, 0.003f, 0.15f, 0.03f, 0.10f, 0.90f, 1 }, // 13 Xylophone
    { WAVE_FM_BELL, 0.006f, 1.20f, 0.10f, 0.60f, 1.00f, 0 }, // 14 Tubular Bells
    { WAVE_STEP_SINE, 0.004f, 0.30f, 0.08f, 0.18f, 0.90f, 0 }, // 15 Dulcimer
    { WAVE_SQ_STACK, 0.012f, 0.10f, 0.90f, 0.12f, 0.90f, 0 }, // 16 Drawbar Organ
    { WAVE_SQUARE_50, 0.004f, 0.25f, 0.75f, 0.10f, 0.95f, 0 }, // 17 Perc Organ
    { WAVE_SAW_SIN, 0.010f, 0.10f, 0.90f, 0.12f, 0.95f, 0 }, // 18 Rock Organ
    { WAVE_TRPL_SAW, 0.060f, 0.10f, 0.95f, 0.35f, 1.00f, 0 }, // 19 Church Organ
    { WAVE_SQUARE_25, 0.040f, 0.10f, 0.88f, 0.25f, 0.85f, 0 }, // 20 Reed Organ
    { WAVE_DBL_SAW, 0.035f, 0.10f, 0.85f, 0.22f, 0.90f, 0 }, // 21 Accordion
    { WAVE_SIN_SQ, 0.020f, 0.10f, 0.80f, 0.18f, 0.90f, 0 }, // 22 Harmonica
    { WAVE_SAWTOOTH, 0.025f, 0.10f, 0.85f, 0.20f, 0.95f, 0 }, // 23 Tango Accord
    { WAVE_TRIANGLE, 0.006f, 0.35f, 0.20f, 0.20f, 0.95f, 0 }, // 24 Nylon Guitar
    { WAVE_HALF_TRI, 0.005f, 0.30f, 0.15f, 0.18f, 1.00f, 0 }, // 25 Steel Guitar
    { WAVE_SINE_PLS, 0.007f, 0.28f, 0.25f, 0.20f, 0.90f, 0 }, // 26 Jazz Guitar
    { WAVE_SINE_5TH, 0.005f, 0.32f, 0.22f, 0.20f, 0.95f, 0 }, // 27 Clean Guitar
    { WAVE_SQUARE_18, 0.003f, 0.09f, 0.05f, 0.08f, 0.90f, 0 }, // 28 Muted Guitar
    { WAVE_CLIP_SINE, 0.006f, 0.10f, 0.70f, 0.15f, 1.00f, 0 }, // 29 Overdrive
    { WAVE_SAW_CHOP, 0.006f, 0.10f, 0.75f, 0.15f, 1.05f, 0 }, // 30 Distortion
    { WAVE_SINE_OCT, 0.005f, 0.40f, 0.10f, 0.25f, 0.80f, 1 }, // 31 Harmonics
    { WAVE_TRI_SUB, 0.008f, 0.30f, 0.35f, 0.18f, 1.10f, -1 }, // 32 Acoustic Bass
    { WAVE_TRIANGLE, 0.006f, 0.25f, 0.40f, 0.15f, 1.10f, -1 }, // 33 Fingered Bass
    { WAVE_SQUARE_25, 0.004f, 0.22f, 0.35f, 0.12f, 1.05f, -1 }, // 34 Picked Bass
    { WAVE_SINE, 0.015f, 0.10f, 0.75f, 0.20f, 1.00f, -1 }, // 35 Fretless Bass
    { WAVE_FAT_SQ, 0.003f, 0.15f, 0.20f, 0.10f, 1.10f, -1 }, // 36 Slap Bass 1
    { WAVE_SUB_SQ, 0.003f, 0.13f, 0.18f, 0.10f, 1.10f, -1 }, // 37 Slap Bass 2
    { WAVE_FM_BASS, 0.005f, 0.20f, 0.45f, 0.12f, 1.10f, -1 }, // 38 Synth Bass 1
    { WAVE_SAW_SUB, 0.005f, 0.18f, 0.40f, 0.12f, 1.10f, -1 }, // 39 Synth Bass 2
    { WAVE_STEP_SAW, 0.090f, 0.10f, 0.85f, 0.30f, 0.90f, 0 }, // 40 Violin
    { WAVE_STEP_SAW3, 0.100f, 0.10f, 0.85f, 0.32f, 0.90f, 0 }, // 41 Viola
    { WAVE_SAWTOOTH, 0.080f, 0.10f, 0.85f, 0.30f, 0.95f, 0 }, // 42 Cello
    { WAVE_SAW_SUB, 0.090f, 0.10f, 0.80f, 0.30f, 1.00f, -1 }, // 43 Contrabass
    { WAVE_STEP_SAW4, 0.070f, 0.10f, 0.85f, 0.28f, 0.85f, 0 }, // 44 Tremolo Str
    { WAVE_SQUARE_31, 0.004f, 0.12f, 0.04f, 0.10f, 0.90f, 0 }, // 45 Pizzicato
    { WAVE_TRIANGLE, 0.005f, 0.50f, 0.12f, 0.35f, 0.90f, 0 }, // 46 Harp
    { WAVE_TRI_SUB, 0.004f, 0.45f, 0.05f, 0.30f, 1.20f, -1 }, // 47 Timpani
    { WAVE_TRPL_SAW, 0.080f, 0.10f, 0.88f, 0.35f, 0.90f, 0 }, // 48 Strings 1
    { WAVE_QUAD_SAW, 0.100f, 0.10f, 0.88f, 0.40f, 0.85f, 0 }, // 49 Strings 2
    { WAVE_PWM, 0.070f, 0.10f, 0.85f, 0.30f, 0.85f, 0 }, // 50 Synth Str 1
    { WAVE_PWM_FAST, 0.050f, 0.10f, 0.85f, 0.28f, 0.85f, 0 }, // 51 Synth Str 2
    { WAVE_FM_PAD, 0.120f, 0.10f, 0.90f, 0.45f, 0.85f, 0 }, // 52 Choir Aahs
    { WAVE_PD_SINE, 0.110f, 0.10f, 0.88f, 0.40f, 0.80f, 0 }, // 53 Voice Oohs
    { WAVE_FOLD_SINE, 0.090f, 0.10f, 0.85f, 0.35f, 0.80f, 0 }, // 54 Synth Voice
    { WAVE_SAW_FIFTH, 0.003f, 0.30f, 0.00f, 0.25f, 1.20f, 0 }, // 55 Orchestra Hit
    { WAVE_SAWTOOTH, 0.030f, 0.10f, 0.80f, 0.18f, 1.00f, 0 }, // 56 Trumpet
    { WAVE_SAW_SIN, 0.040f, 0.10f, 0.82f, 0.20f, 1.00f, 0 }, // 57 Trombone
    { WAVE_TRI_SUB, 0.045f, 0.10f, 0.82f, 0.22f, 1.05f, -1 }, // 58 Tuba
    { WAVE_NOTCH_SQ, 0.025f, 0.10f, 0.75f, 0.15f, 0.90f, 0 }, // 59 Muted Trumpet
    { WAVE_HALF_SINE, 0.060f, 0.10f, 0.85f, 0.25f, 0.95f, 0 }, // 60 French Horn
    { WAVE_DBL_SAW, 0.035f, 0.10f, 0.82f, 0.20f, 1.05f, 0 }, // 61 Brass Section
    { WAVE_SAW_FIFTH, 0.030f, 0.10f, 0.80f, 0.18f, 1.00f, 0 }, // 62 Synth Brass 1
    { WAVE_TRPL_SAW, 0.045f, 0.10f, 0.80f, 0.22f, 0.95f, 0 }, // 63 Synth Brass 2
    { WAVE_PD_SAW, 0.035f, 0.10f, 0.82f, 0.20f, 0.95f, 0 }, // 64 Soprano Sax
    { WAVE_SAWTOOTH, 0.040f, 0.10f, 0.82f, 0.20f, 0.95f, 0 }, // 65 Alto Sax
    { WAVE_SAW_SIN, 0.045f, 0.10f, 0.84f, 0.22f, 1.00f, 0 }, // 66 Tenor Sax
    { WAVE_SAW_SUB, 0.050f, 0.10f, 0.84f, 0.22f, 1.00f, 0 }, // 67 Baritone Sax
    { WAVE_SQUARE_37, 0.045f, 0.10f, 0.85f, 0.22f, 0.85f, 0 }, // 68 Oboe
    { WAVE_SQUARE_31, 0.055f, 0.10f, 0.85f, 0.25f, 0.85f, 0 }, // 69 English Horn
    { WAVE_SQUARE_18, 0.050f, 0.10f, 0.84f, 0.22f, 0.90f, 0 }, // 70 Bassoon
    { WAVE_FM_CLAR, 0.040f, 0.10f, 0.85f, 0.20f, 0.90f, 0 }, // 71 Clarinet
    { WAVE_SINE_OCT, 0.020f, 0.10f, 0.85f, 0.18f, 0.85f, 1 }, // 72 Piccolo
    { WAVE_SINE_PLS, 0.035f, 0.10f, 0.86f, 0.20f, 0.85f, 0 }, // 73 Flute
    { WAVE_HALF_SINE, 0.030f, 0.10f, 0.85f, 0.18f, 0.80f, 0 }, // 74 Recorder
    { WAVE_PD_SINE, 0.045f, 0.10f, 0.86f, 0.22f, 0.80f, 0 }, // 75 Pan Flute
    { WAVE_SINE, 0.050f, 0.10f, 0.80f, 0.20f, 0.80f, 0 }, // 76 Blown Bottle
    { WAVE_STEP_SINE8, 0.060f, 0.10f, 0.85f, 0.25f, 0.80f, 0 }, // 77 Shakuhachi
    { WAVE_SINE_OCT, 0.015f, 0.10f, 0.88f, 0.15f, 0.75f, 1 }, // 78 Whistle
    { WAVE_HALF_TRI, 0.025f, 0.10f, 0.85f, 0.18f, 0.80f, 0 }, // 79 Ocarina
    { WAVE_SQUARE_50, 0.008f, 0.10f, 0.80f, 0.15f, 0.95f, 0 }, // 80 Lead Square
    { WAVE_SAWTOOTH, 0.008f, 0.10f, 0.80f, 0.15f, 1.00f, 0 }, // 81 Lead Saw
    { WAVE_SINE_5TH, 0.015f, 0.10f, 0.85f, 0.18f, 0.85f, 0 }, // 82 Lead Calliope
    { WAVE_SYNC_SQ, 0.012f, 0.10f, 0.78f, 0.15f, 0.90f, 0 }, // 83 Lead Chiff
    { WAVE_SAW_CHOP, 0.006f, 0.20f, 0.40f, 0.12f, 0.90f, 0 }, // 84 Lead Charang
    { WAVE_FOLD_SINE, 0.050f, 0.10f, 0.85f, 0.25f, 0.85f, 0 }, // 85 Lead Voice
    { WAVE_SAW_FIFTH, 0.008f, 0.10f, 0.80f, 0.15f, 1.00f, 0 }, // 86 Lead Fifths
    { WAVE_FM_LEAD, 0.006f, 0.10f, 0.75f, 0.15f, 1.05f, 0 }, // 87 Lead Bass+
    { WAVE_FM_PAD, 0.250f, 0.10f, 0.90f, 0.60f, 0.80f, 0 }, // 88 Pad New Age
    { WAVE_PWM, 0.180f, 0.10f, 0.90f, 0.50f, 0.80f, 0 }, // 89 Pad Warm
    { WAVE_DBL_SAW, 0.120f, 0.10f, 0.88f, 0.45f, 0.80f, 0 }, // 90 Pad Polysynth
    { WAVE_PD_SINE, 0.220f, 0.10f, 0.90f, 0.55f, 0.75f, 0 }, // 91 Pad Choir
    { WAVE_STEP_SAW, 0.200f, 0.10f, 0.88f, 0.50f, 0.75f, 0 }, // 92 Pad Bowed
    { WAVE_RING, 0.150f, 0.10f, 0.85f, 0.50f, 0.70f, 0 }, // 93 Pad Metallic
    { WAVE_FM_BELL2, 0.280f, 0.10f, 0.88f, 0.65f, 0.70f, 0 }, // 94 Pad Halo
    { WAVE_SYNC, 0.300f, 0.10f, 0.90f, 0.60f, 0.75f, 0 }, // 95 Pad Sweep
    { WAVE_HI_NOISE, 0.300f, 0.10f, 0.70f, 0.50f, 0.50f, 0 }, // 96 FX Rain
    { WAVE_FM_GROWL, 0.150f, 0.10f, 0.85f, 0.50f, 0.80f, 0 }, // 97 FX Soundtrack
    { WAVE_FM_BELL, 0.006f, 0.70f, 0.15f, 0.40f, 0.80f, 0 }, // 98 FX Crystal
    { WAVE_PINK_NOISE, 0.400f, 0.10f, 0.75f, 0.60f, 0.45f, 0 }, // 99 FX Atmosphere
    { WAVE_QUAD_SAW, 0.020f, 0.10f, 0.85f, 0.30f, 0.80f, 0 }, // 100 FX Brightness
    { WAVE_XOR, 0.100f, 0.10f, 0.80f, 0.40f, 0.70f, 0 }, // 101 FX Goblins
    { WAVE_STEP_SINE, 0.010f, 0.50f, 0.20f, 0.45f, 0.75f, 0 }, // 102 FX Echoes
    { WAVE_SH_WAVE, 0.080f, 0.10f, 0.80f, 0.40f, 0.70f, 0 }, // 103 FX Sci-fi
    { WAVE_SYNC, 0.006f, 0.35f, 0.25f, 0.25f, 0.90f, 0 }, // 104 Sitar
    { WAVE_SQUARE_43, 0.004f, 0.18f, 0.08f, 0.12f, 0.90f, 0 }, // 105 Banjo
    { WAVE_SQUARE_12, 0.004f, 0.15f, 0.06f, 0.10f, 0.90f, 0 }, // 106 Shamisen
    { WAVE_TRIANGLE, 0.005f, 0.40f, 0.10f, 0.30f, 0.90f, 0 }, // 107 Koto
    { WAVE_FM_BELL2, 0.004f, 0.30f, 0.06f, 0.20f, 0.85f, 0 }, // 108 Kalimba
    { WAVE_SAWTOOTH, 0.030f, 0.10f, 0.92f, 0.10f, 0.90f, 0 }, // 109 Bagpipe
    { WAVE_STEP_SAW, 0.060f, 0.10f, 0.86f, 0.25f, 0.90f, 0 }, // 110 Fiddle
    { WAVE_SQUARE_37, 0.040f, 0.10f, 0.86f, 0.20f, 0.85f, 0 }, // 111 Shanai
    { WAVE_SINE_OCT, 0.003f, 0.50f, 0.04f, 0.30f, 0.80f, 1 }, // 112 Tinkle Bell
    { WAVE_METAL32, 0.003f, 0.20f, 0.04f, 0.12f, 0.90f, 0 }, // 113 Agogo
    { WAVE_FM_BELL, 0.005f, 0.35f, 0.08f, 0.20f, 0.90f, 0 }, // 114 Steel Drums
    { WAVE_SQUARE_50, 0.002f, 0.06f, 0.02f, 0.05f, 1.00f, 0 }, // 115 Woodblock
    { WAVE_TRI_SUB, 0.003f, 0.35f, 0.04f, 0.25f, 1.25f, -1 }, // 116 Taiko Drum
    { WAVE_TRIANGLE, 0.004f, 0.25f, 0.05f, 0.15f, 1.10f, 0 }, // 117 Melodic Tom
    { WAVE_SUB_SQ, 0.003f, 0.20f, 0.04f, 0.12f, 1.10f, -1 }, // 118 Synth Drum
    { WAVE_HI_NOISE, 0.600f, 0.10f, 0.60f, 0.10f, 0.60f, 0 }, // 119 Reverse Cymbal
    { WAVE_CHIP_NOISE, 0.005f, 0.08f, 0.02f, 0.06f, 0.70f, 0 }, // 120 Fret Noise
    { WAVE_LO_NOISE, 0.080f, 0.10f, 0.60f, 0.25f, 0.50f, 0 }, // 121 Breath Noise
    { WAVE_PINK_NOISE, 0.500f, 0.10f, 0.70f, 0.80f, 0.50f, 0 }, // 122 Seashore
    { WAVE_SINE_OCT, 0.010f, 0.15f, 0.30f, 0.15f, 0.60f, 1 }, // 123 Bird Tweet
    { WAVE_FM_BELL, 0.004f, 0.90f, 0.20f, 0.30f, 0.70f, 1 }, // 124 Telephone
    { WAVE_GATE_NOISE, 0.050f, 0.10f, 0.80f, 0.30f, 0.70f, 0 }, // 125 Helicopter
    { WAVE_NOISE, 0.030f, 0.10f, 0.75f, 0.40f, 0.60f, 0 }, // 126 Applause
    { WAVE_METAL_NOISE, 0.002f, 0.25f, 0.02f, 0.15f, 1.10f, 0 }, // 127 Gunshot
};

// [v2.3.0] GM variation presets (SGM layout). flags: 1 width, 2 octlayer, 4 hit.
typedef struct { int bank, prog, wave; float atk, dec, sus, rel, gain; int oct, flags; } GMVar;
static const GMVar GMVAR[] = {
    { 24, 5, WAVE_SINE_3RD, 0.008f, 0.50f, 0.35f, 0.35f, 1.05f, 0, 0 }, // Hard FM EP
    { 16, 30, WAVE_SAW_CHOP, 0.006f, 0.08f, 0.80f, 0.15f, 1.10f, 0, 0 }, // Power Guitar
    { 4, 30, WAVE_SAW_CHOP, 0.006f, 0.06f, 0.60f, 0.15f, 1.05f, 0, 0 }, // Dist.Fast
    { 24, 30, WAVE_SAW_CHOP, 0.006f, 0.07f, 0.50f, 0.15f, 1.05f, 0, 0 }, // Rock Rhythm
    { 25, 30, WAVE_SAWTOOTH, 0.006f, 0.09f, 0.55f, 0.15f, 1.05f, 0, 0 }, // Rock Rhythm2
    { 26, 30, WAVE_SAW_CHOP, 0.006f, 0.05f, 0.45f, 0.15f, 1.10f, 0, 0 }, // Dist Rtm GTR
    { 1, 28, WAVE_CLIP_SINE, 0.003f, 0.07f, 0.05f, 0.08f, 0.90f, 0, 0 }, // Muted Dis.Gt
    { 8, 31, WAVE_SINE_5TH, 0.005f, 0.80f, 0.60f, 0.30f, 0.80f, 1, 0 }, // Gt. Feedback
    { 9, 52, WAVE_FM_PAD, 0.180f, 0.10f, 0.88f, 0.45f, 0.85f, 0, 0 }, // Melted Choir
    { 8, 52, WAVE_FM_PAD, 0.120f, 0.10f, 0.90f, 0.45f, 0.85f, 0, 1 }, // St.ChoirAahs
    { 1, 73, WAVE_SINE, 0.035f, 0.10f, 0.86f, 0.20f, 0.90f, 0, 0 }, // Flute 2
    { 6, 120, WAVE_METAL_NOISE, 0.005f, 0.30f, 0.05f, 0.06f, 0.70f, 0, 0 }, // Pick Scrape
    { 16, 71, WAVE_PD_SINE, 0.040f, 0.10f, 0.85f, 0.20f, 0.90f, 0, 1 }, // Multi Wind
    { 35, 81, WAVE_SAWTOOTH, 0.008f, 0.10f, 0.80f, 0.15f, 1.00f, 1, 0 }, // Oct Saw Lead
    { 41, 81, WAVE_SAW_CHOP, 0.008f, 0.16f, 0.30f, 0.15f, 1.00f, 0, 0 }, // SequencedSaw 2
    { 40, 81, WAVE_STEP_SAW, 0.008f, 0.14f, 0.35f, 0.15f, 1.00f, 0, 0 }, // SequencedSaw 1
    { 46, 81, WAVE_SAW_CHOP, 0.008f, 0.20f, 0.40f, 0.15f, 1.00f, 0, 0 }, // SequencedSaw
    { 6, 81, WAVE_SYNC_SQ, 0.008f, 0.10f, 0.75f, 0.15f, 1.00f, 0, 0 }, // GR-300
    { 8, 25, WAVE_HALF_TRI, 0.005f, 0.30f, 0.15f, 0.18f, 0.95f, 0, 1 }, // 12-str. Guitar
    { 16, 25, WAVE_SQUARE_31, 0.005f, 0.20f, 0.10f, 0.12f, 1.00f, 0, 0 }, // Mandolin
    { 3, 98, WAVE_FM_BELL, 0.006f, 0.50f, 0.08f, 0.40f, 0.80f, 0, 0 }, // Round Glock
    { 4, 98, WAVE_FM_BELL, 0.006f, 0.80f, 0.15f, 0.40f, 1.10f, 0, 0 }, // Loud Glock
    { 10, 98, WAVE_FM_BELL2, 0.006f, 0.55f, 0.15f, 0.40f, 0.80f, 0, 0 }, // Music Bell
    { 8, 100, WAVE_FM_BELL, 0.020f, 0.90f, 0.12f, 0.30f, 0.80f, 0, 0 }, // Org Bell
    { 2, 82, WAVE_SINE_PLS, 0.015f, 0.10f, 0.82f, 0.18f, 0.85f, 0, 0 }, // Pure PanLead
    { 9, 11, WAVE_SINE, 0.010f, 1.00f, 0.30f, 0.45f, 0.90f, 0, 1 }, // Vibraphones
    { 16, 117, WAVE_NOISE, 0.004f, 0.30f, 0.05f, 0.15f, 1.10f, 0, 0 }, // Rash SD
    { 24, 61, WAVE_DBL_SAW, 0.035f, 0.10f, 0.82f, 0.20f, 1.05f, 0, 2 }, // Octave Brass
    { 16, 84, WAVE_SYNC, 0.006f, 0.20f, 0.40f, 0.12f, 0.90f, 0, 0 }, // P5 Sync Lead
    { 2, 87, WAVE_FM_LEAD, 0.006f, 0.10f, 0.75f, 0.15f, 1.10f, 0, 1 }, // Fat & Perky
    { 4, 87, WAVE_SAW_SUB, 0.006f, 0.10f, 0.70f, 0.15f, 1.05f, 0, 0 }, // JP8 BsLead
    { 16, 12, WAVE_TRI_SUB, 0.004f, 0.30f, 0.06f, 0.15f, 1.00f, 0, 0 }, // Barafon
    { 1, 88, WAVE_FM_BELL, 0.150f, 0.40f, 0.55f, 0.50f, 0.80f, 0, 0 }, // Fantasia 2
    { 8, 7, WAVE_SQUARE_37, 0.003f, 0.12f, 0.06f, 0.10f, 0.90f, 0, 0 }, // Comp Clav.
    { 8, 116, WAVE_SINE, 0.003f, 0.60f, 0.04f, 0.25f, 1.30f, -1, 0 }, // Concert BD
    { 17, 90, WAVE_SYNC, 0.600f, 0.10f, 0.85f, 0.10f, 0.80f, 0, 0 }, // ReverseSweep
    { 16, 18, WAVE_SAW_SIN, 0.020f, 0.10f, 0.90f, 0.12f, 0.95f, 0, 1 }, // Rotary Org.S
    { 16, 113, WAVE_METAL32, 0.003f, 0.15f, 0.03f, 0.12f, 0.90f, 0, 0 }, // Tambourine
    { 10, 80, WAVE_SQUARE_25, 0.008f, 0.10f, 0.80f, 0.15f, 0.95f, 0, 0 }, // KG Lead
    { 4, 80, WAVE_SINE_3RD, 0.008f, 0.10f, 0.82f, 0.15f, 0.95f, 0, 0 }, // CC Solo
    { 2, 80, WAVE_SQUARE_12, 0.008f, 0.10f, 0.80f, 0.15f, 0.95f, 0, 0 }, // Hollow Mini
    { 1, 80, WAVE_SQUARE_50, 0.008f, 0.10f, 0.80f, 0.15f, 1.05f, 0, 0 }, // MG Square
    { 18, 80, WAVE_SQUARE_50, 0.008f, 0.10f, 0.80f, 0.15f, 0.95f, 0, 1 }, // JP-8 Square
    { 17, 80, WAVE_SQUARE_37, 0.008f, 0.10f, 0.80f, 0.15f, 0.95f, 0, 1 }, // OB Square
    { 16, 80, WAVE_SAWTOOTH, 0.008f, 0.10f, 0.80f, 0.15f, 0.95f, 0, 0 }, // P5 Square
    { 6, 80, WAVE_SQUARE_18, 0.008f, 0.10f, 0.78f, 0.15f, 0.95f, 0, 0 }, // LM Square
    { 8, 80, WAVE_SINE, 0.008f, 0.10f, 0.85f, 0.15f, 0.95f, 0, 0 }, // 2600 Sine
    { 9, 80, WAVE_SINE, 0.015f, 0.10f, 0.84f, 0.15f, 0.95f, 0, 0 }, // Sine Lead
    { 3, 80, WAVE_FM_LEAD, 0.008f, 0.10f, 0.78f, 0.15f, 0.95f, 0, 0 }, // Mellow FM
    { 11, 124, WAVE_SQUARE_50, 0.004f, 0.15f, 0.00f, 0.30f, 0.90f, 1, 0 }, // MC-500 Beep
    { 10, 124, WAVE_CRACKLE, 0.004f, 0.80f, 0.50f, 0.30f, 0.70f, 1, 0 }, // Phono Noise
    { 5, 124, WAVE_FM_BELL2, 0.004f, 0.90f, 0.10f, 0.30f, 0.75f, 1, 0 }, // Windchimes
    { 4, 124, WAVE_GATE_NOISE, 0.004f, 0.40f, 0.10f, 0.30f, 0.70f, 1, 0 }, // Scratch
    { 1, 8, WAVE_FM_BELL, 0.004f, 0.40f, 0.10f, 0.30f, 0.95f, 1, 0 }, // Pop Celesta
    { 9, 103, WAVE_PWM_FAST, 0.220f, 0.10f, 0.80f, 0.40f, 0.70f, 0, 0 }, // Silky Pad
    { 8, 103, WAVE_FM_PAD, 0.200f, 0.10f, 0.80f, 0.55f, 0.70f, 0, 0 }, // Dream Pad
    { 3, 50, WAVE_PWM, 0.090f, 0.10f, 0.85f, 0.30f, 0.85f, 0, 0 }, // JP Strings
    { 2, 50, WAVE_PWM, 0.070f, 0.10f, 0.85f, 0.30f, 0.85f, 0, 1 }, // StackStrings
    { 1, 50, WAVE_PWM, 0.090f, 0.10f, 0.85f, 0.30f, 0.90f, 0, 0 }, // OB Strings
    { 2, 92, WAVE_SQUARE_50, 0.200f, 0.10f, 0.88f, 0.50f, 0.75f, 0, 0 }, // JP8 Sqr Pad
    { 3, 122, WAVE_LO_NOISE, 0.500f, 0.10f, 0.80f, 0.60f, 0.55f, 0, 0 }, // Wind
    { 1, 122, WAVE_HI_NOISE, 0.400f, 0.10f, 0.72f, 0.50f, 0.50f, 0, 0 }, // Rain
    { 2, 122, WAVE_LO_NOISE, 0.050f, 1.50f, 0.10f, 0.80f, 1.10f, 0, 0 }, // Thunder
    { 4, 122, WAVE_PINK_NOISE, 0.300f, 0.10f, 0.75f, 0.50f, 0.50f, 0, 0 }, // Stream
    { 5, 122, WAVE_SINE_PLS, 0.500f, 0.30f, 0.05f, 0.80f, 0.80f, 0, 0 }, // Bubble
    { 24, 115, WAVE_NOISE, 0.002f, 0.06f, 0.02f, 0.05f, 0.85f, 0, 0 }, // Finger Snaps
    { 8, 115, WAVE_SQUARE_37, 0.002f, 0.05f, 0.02f, 0.05f, 0.95f, 0, 0 }, // Castanets
    { 24, 120, WAVE_CHIP_NOISE, 0.005f, 0.08f, 0.02f, 0.06f, 0.70f, 0, 0 }, // A.Bs Slap Nz 3
    { 23, 120, WAVE_CHIP_NOISE, 0.005f, 0.10f, 0.02f, 0.06f, 0.95f, 0, 0 }, // A.Bs Slap Nz 2
    { 22, 120, WAVE_CHIP_NOISE, 0.005f, 0.12f, 0.02f, 0.06f, 0.90f, 0, 0 }, // A.Bs Slap Nz 1
    { 2, 120, WAVE_FAT_SQ, 0.005f, 0.10f, 0.03f, 0.06f, 1.00f, 0, 0 }, // String Slap
    { 8, 38, WAVE_SAW_SUB, 0.005f, 0.15f, 0.30f, 0.12f, 1.10f, -1, 0 }, // Acid Bass
    { 20, 38, WAVE_SQUARE_25, 0.005f, 0.12f, 0.25f, 0.12f, 1.15f, -1, 0 }, // Hammer
    { 4, 35, WAVE_FM_BASS, 0.015f, 0.10f, 0.80f, 0.20f, 1.00f, -1, 0 }, // Syn Fretless
    { 10, 118, WAVE_SINE, 0.003f, 0.25f, 0.03f, 0.12f, 1.10f, -1, 0 }, // Sine Perc.
    { 8, 118, WAVE_SINE, 0.003f, 0.45f, 0.03f, 0.12f, 1.10f, -1, 0 }, // 808 Tom
    { 3, 123, WAVE_SINE_5TH, 0.010f, 0.12f, 0.25f, 0.15f, 0.60f, 1, 0 }, // Bird 2
    { 3, 127, WAVE_NOISE, 0.002f, 1.20f, 0.02f, 0.40f, 1.20f, 0, 0 }, // Explosion
    { 2, 127, WAVE_SYNC_SQ, 0.002f, 0.35f, 0.02f, 0.15f, 0.95f, 0, 0 }, // Laser Gun
    { 3, 126, WAVE_TRI_SUB, 0.030f, 0.12f, 0.02f, 0.40f, 1.20f, 0, 0 }, // Punch
    { 4, 126, WAVE_TRI_SUB, 0.030f, 0.18f, 0.02f, 0.40f, 1.20f, 0, 0 }, // Heart Beat
    { 5, 126, WAVE_NOISE, 0.030f, 0.07f, 0.02f, 0.40f, 0.70f, 0, 0 }, // Footsteps
    { 3, 55, WAVE_SAWTOOTH, 0.003f, 0.30f, 0.00f, 0.25f, 1.20f, 0, 4 }, // Euro Hit
    { 8, 55, WAVE_TRPL_SAW, 0.003f, 0.30f, 0.00f, 0.25f, 1.25f, 0, 4 }, // Impact Hit
    { 4, 125, WAVE_METAL_NOISE, 0.050f, 1.00f, 0.05f, 0.30f, 1.10f, 0, 0 }, // Car-Crash
    { 5, 125, WAVE_SINE, 0.300f, 0.10f, 0.90f, 0.30f, 0.75f, 0, 0 }, // Siren
    { 6, 125, WAVE_GATE_NOISE, 0.050f, 0.10f, 0.70f, 0.30f, 0.75f, 0, 0 }, // Train
    { 7, 125, WAVE_HI_NOISE, 0.600f, 0.80f, 0.60f, 0.30f, 0.70f, 0, 0 }, // Jetplane
    { 8, 125, WAVE_SYNC, 0.200f, 0.10f, 0.85f, 0.30f, 0.75f, 0, 0 }, // Starship
};
static const GMVar* gm_var_lookup(int bank, int prog) {
    for (unsigned k = 0; k < sizeof(GMVAR) / sizeof(GMVAR[0]); k++)
        if (GMVAR[k].bank == bank && GMVAR[k].prog == prog) return &GMVAR[k];
    return NULL;
}

// [v2.3.0] Drum kit flavors (GS kits). classes: kick snare clap tom chat ohat crash ride misc.
typedef struct { int wave[9]; float dec[9]; float vel[9]; } KitFlavor;
static const KitFlavor KIT_FLAVORS[] = {
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.22f, 0.15f, 0.18f, 0.30f, 0.05f, 0.40f, 1.20f, 0.80f, 0.20f }, { 1.000f, 0.891f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 1 STANDARD 2
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.28f, 0.22f, 0.18f, 0.30f, 0.05f, 0.40f, 1.20f, 0.80f, 0.20f }, { 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 2 STANDARD 3
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.40f, 0.30f, 0.18f, 0.45f, 0.05f, 0.55f, 1.80f, 1.10f, 0.20f }, { 0.891f, 0.891f, 1.000f, 0.891f, 1.000f, 0.891f, 0.891f, 0.891f, 1.000f } }, // 8 ROOM
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.40f, 0.12f, 0.18f, 0.30f, 0.03f, 0.40f, 1.20f, 0.80f, 0.20f }, { 1.000f, 1.000f, 1.000f, 1.000f, 0.794f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 9 HIP HOP
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.15f, 0.10f, 0.18f, 0.18f, 0.05f, 0.40f, 0.70f, 0.80f, 0.20f }, { 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 10 JUNGLE
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.50f, 0.14f, 0.20f, 0.30f, 0.05f, 0.40f, 1.20f, 0.80f, 0.20f }, { 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 11 TECHNO
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.45f, 0.18f, 0.18f, 0.30f, 0.05f, 0.50f, 1.20f, 0.80f, 0.20f }, { 1.000f, 1.000f, 0.891f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 13 HOUSE
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.40f, 0.30f, 0.18f, 0.40f, 0.05f, 0.40f, 1.60f, 0.80f, 0.20f }, { 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 16 POWER
    { { WAVE_SINE, WAVE_METAL32, WAVE_NOISE, WAVE_SINE, WAVE_METAL32, WAVE_METAL32, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.30f, 0.12f, 0.18f, 0.25f, 0.04f, 0.30f, 1.20f, 0.80f, 0.20f }, { 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 24 ELECTRONIC
    { { WAVE_SINE, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_METAL32 }, { 0.70f, 0.20f, 0.18f, 0.40f, 0.06f, 0.50f, 1.20f, 0.80f, 0.15f }, { 1.000f, 1.000f, 1.000f, 1.000f, 0.891f, 0.891f, 1.000f, 1.000f, 0.891f } }, // 25 TR-808
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.50f, 0.16f, 0.18f, 0.30f, 0.05f, 0.45f, 1.20f, 0.80f, 0.20f }, { 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 26 DANCE
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.18f, 0.10f, 0.18f, 0.20f, 0.04f, 0.40f, 1.20f, 0.80f, 0.20f }, { 0.794f, 0.794f, 1.000f, 0.794f, 0.708f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 27 CR-78
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL32, WAVE_METAL32, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.30f, 0.18f, 0.18f, 0.30f, 0.05f, 0.35f, 1.20f, 0.80f, 0.20f }, { 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 29 TR-707
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.45f, 0.22f, 0.18f, 0.30f, 0.05f, 0.60f, 1.40f, 0.80f, 0.20f }, { 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 30 TR-909
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.20f, 0.12f, 0.18f, 0.25f, 0.05f, 0.40f, 1.00f, 0.50f, 0.20f }, { 0.708f, 0.794f, 1.000f, 0.794f, 0.708f, 1.000f, 0.794f, 0.794f, 1.000f } }, // 32 JAZZ
    { { WAVE_SINE, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.50f, 0.25f, 0.18f, 0.50f, 0.05f, 0.40f, 2.00f, 1.20f, 0.20f }, { 1.000f, 0.891f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 0.891f, 1.000f } }, // 48 ORCHESTRA
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_METAL32 }, { 0.20f, 0.10f, 0.18f, 0.25f, 0.12f, 0.40f, 1.20f, 0.80f, 0.15f }, { 0.891f, 0.794f, 1.000f, 1.000f, 0.891f, 1.000f, 1.000f, 1.000f, 0.891f } }, // 49 ETHNIC
    { { WAVE_SINE_PLS, WAVE_NOISE, WAVE_NOISE, WAVE_SINE, WAVE_METAL_NOISE, WAVE_METAL_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_CHIP_NOISE }, { 0.30f, 0.20f, 0.18f, 0.30f, 0.05f, 0.40f, 1.20f, 0.80f, 0.20f }, { 1.000f, 1.000f, 0.158f, 0.158f, 0.158f, 0.158f, 0.158f, 0.158f, 0.158f } }, // 50 KICK & SNARE
    { { WAVE_METAL32, WAVE_CRACKLE, WAVE_NOISE, WAVE_GATE_NOISE, WAVE_METAL32, WAVE_METAL_NOISE, WAVE_NOISE, WAVE_METAL_NOISE, WAVE_GATE_NOISE }, { 0.30f, 0.25f, 0.18f, 0.30f, 0.08f, 0.40f, 1.00f, 0.80f, 0.25f }, { 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f, 1.000f } }, // 56 SFX
};
static const char *KIT_FLAVOR_NAMES[] = { "STANDARD 2", "STANDARD 3", "ROOM", "HIP HOP", "JUNGLE", "TECHNO", "HOUSE", "POWER", "ELECTRONIC", "TR-808", "DANCE", "CR-78", "TR-707", "TR-909", "JAZZ", "ORCHESTRA", "ETHNIC", "KICK & SNARE", "SFX" };

int get_wave_type(int prog, int ch) {
    if (global_auto_style == 4) {
        const GMVar *v = (ch >= 0 && ch < 16) ? gm_var_lookup(channel_bank[ch], prog) : NULL;
        if (v) return v->wave;
        return GM128[prog].wave;
    }
    if (global_auto_style == 1) return auto_wave_allchip(prog);
    if (global_auto_style == 2) return auto_wave_fmmix(prog);
    if (global_auto_style == 3) {
        if (ch < 0 || ch > 15) return auto_wave_standard(prog);
        if (auto_random_wave[ch] < 0) auto_random_wave[ch] = picker_order[2 + (rand() % (PICKER_COUNT - 2))];
        return auto_random_wave[ch];
    }
    return auto_wave_standard(prog);
}

int get_drum_voice(int note) {
    if (note == 35 || note == 36) return DRUM_KICK;
    if (note == 38 || note == 40) return DRUM_SNARE;
    if (note == 39) return DRUM_CLAP;
    if (note == 42 || note == 44 || note == 46) return DRUM_HAT;
    if (note >= 41 && note <= 50) return DRUM_TOM;
    if (note == 49 || note == 51 || note == 52 || note == 55 || note == 57 || note == 59) return DRUM_CYMBAL;
    return DRUM_SNARE;
}

void update_active_oscs(int track) {
    if (track < 0 || track >= MAX_TRACKS) return;
    for(int i = 0; i < MAX_OSC; i++) {
        if (oscs[i].active && oscs[i].track == track) {
            int ch = oscs[i].channel;
            if (track_override[track] == WAVE_AUTO) {
                if (ch == 9) oscs[i].waveform = WAVE_NOISE;
                else oscs[i].waveform = get_wave_type(channel_program[ch], ch);
            } else {
                oscs[i].waveform = track_override[track];
            }
        }
    }
}

void update_all_oscs_freq() {
    for(int i = 0; i < MAX_OSC; i++) {
        if(oscs[i].active) {
            int trans = (oscs[i].channel == 9) ? 0 : global_transpose; 
            float freq = 440.0f * powf(2.0f, (oscs[i].render_note + trans - 69) / 12.0f) * channel_pitchbend[oscs[i].channel];
            oscs[i].phase_inc = freq / SAMPLE_RATE;
        }
    }
}

void note_on(int track, int ch, int note, int vel) {
    if (vel == 0) {
        for(int i = 0; i < MAX_OSC; i++) {
            if(oscs[i].active && oscs[i].note == note && oscs[i].channel == ch && oscs[i].track == track) {
                oscs[i].env_state = ENV_RELEASE;
            }
        }
        return;
    }
    
    int target_osc = -1;
    for(int i = 0; i < MAX_OSC; i++) {
        if(oscs[i].active && oscs[i].note == note && oscs[i].channel == ch && oscs[i].track == track) {
            target_osc = i; break;
        }
    }
    if (target_osc == -1) {
        for(int i = 0; i < MAX_OSC; i++) {
            if(!oscs[i].active || oscs[i].env_state == ENV_IDLE) {
                target_osc = i; break;
            }
        }
    }
    if (target_osc == -1) {
        float min_env = 999.0f;
        for(int i = 0; i < MAX_OSC; i++) {
            if(oscs[i].env_state == ENV_RELEASE && oscs[i].env_val < min_env) {
                min_env = oscs[i].env_val; target_osc = i;
            }
        }
    }
    if (target_osc == -1) target_osc = rand() % MAX_OSC;
    
    int i = target_osc;
    oscs[i].active = true;
    oscs[i].note = note;
    oscs[i].render_note = note; 
    oscs[i].channel = ch;
    oscs[i].track = track;
    oscs[i].velocity = vel / 127.0f;
    oscs[i].drum_voice = DRUM_NONE;
    oscs[i].drum_age = 0.0f;
    oscs[i].drum_phase2 = 0.0f;
    oscs[i].drum_phase2_inc = 0.0f;
    oscs[i].drum_hp_in = 0.0f;
    oscs[i].drum_hp_out = 0.0f;
    
    oscs[i].attack_rate = 1.0f / (0.01f * SAMPLE_RATE);
    oscs[i].decay_rate = 1.0f / (0.1f * SAMPLE_RATE);
    oscs[i].sustain_level = 0.5f;
    oscs[i].release_rate = 1.0f / (0.2f * SAMPLE_RATE);
    
    int waveform_override = (track >= 0 && track < MAX_TRACKS) ? track_override[track] : channel_override[ch];
    if (waveform_override != WAVE_AUTO) {
        oscs[i].waveform = waveform_override;
    } else {
        if (ch == 9) {
            oscs[i].drum_voice = get_drum_voice(note);
            oscs[i].sustain_level = 0.0f; 
            oscs[i].velocity *= 2.0f; 

            if (global_drum_kit == DRUM_KIT_RETRO) {
                oscs[i].waveform = WAVE_NOISE;
                if (note == 35 || note == 36) { 
                    oscs[i].decay_rate = 1.0f / (0.12f * SAMPLE_RATE);
                    oscs[i].velocity *= 1.5f;
                } else if (note == 38 || note == 40) { 
                    oscs[i].decay_rate = 1.0f / (0.16f * SAMPLE_RATE);
                    oscs[i].velocity *= 1.2f;
                } else if (note == 42 || note == 44) { 
                    oscs[i].decay_rate = 1.0f / (0.03f * SAMPLE_RATE);
                    oscs[i].velocity *= 0.6f;
                } else if (note == 46) { 
                    oscs[i].decay_rate = 1.0f / (0.15f * SAMPLE_RATE);
                    oscs[i].velocity *= 0.6f;
                } else {
                    oscs[i].decay_rate = 1.0f / (0.1f * SAMPLE_RATE);
                }
            } else if (global_drum_kit == DRUM_KIT_808) {
                if (note == 35 || note == 36) { 
                    oscs[i].waveform = WAVE_TRIANGLE; 
                    oscs[i].render_note = 20; 
                    oscs[i].decay_rate = 1.0f / (0.7f * SAMPLE_RATE); 
                } else if (note == 38 || note == 40) { 
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.2f * SAMPLE_RATE);
                    oscs[i].velocity *= 1.3f; 
                } else if (note == 42 || note == 44) { 
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.02f * SAMPLE_RATE); 
                    oscs[i].velocity *= 0.4f; 
                } else if (note == 46) { 
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.22f * SAMPLE_RATE);
                    oscs[i].velocity *= 0.5f;
                } else if (note == 41 || note == 43 || note == 45 || note == 47 || note == 48 || note == 50) { 
                    oscs[i].waveform = WAVE_TRIANGLE;
                    oscs[i].render_note = note - 18; 
                    oscs[i].decay_rate = 1.0f / (0.4f * SAMPLE_RATE);
                } else { 
                    oscs[i].waveform = WAVE_NOISE; 
                    oscs[i].decay_rate = 1.0f / (0.1f * SAMPLE_RATE);
                }
            } else if (global_drum_kit == DRUM_KIT_BRUSH) {
                if (note == 35 || note == 36) {
                    oscs[i].waveform = WAVE_TRIANGLE;
                    oscs[i].render_note = 24;
                    oscs[i].decay_rate = 1.0f / (0.15f * SAMPLE_RATE);
                } else if (note == 38) { // Brush Tab
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.09f * SAMPLE_RATE);
                    oscs[i].velocity *= 0.9f;
                } else if (note == 39) { // Brush Slap
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.16f * SAMPLE_RATE);
                    oscs[i].velocity *= 1.1f;
                } else if (note == 40) { // Brush Swirl (slow swell, tone body off)
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].drum_voice = DRUM_NONE;
                    oscs[i].attack_rate = 1.0f / (0.35f * SAMPLE_RATE);
                    oscs[i].decay_rate = 1.0f / (1.1f * SAMPLE_RATE);
                    oscs[i].velocity *= 0.9f;
                } else if (note == 42 || note == 44) {
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.045f * SAMPLE_RATE);
                    oscs[i].velocity *= 0.45f;
                } else if (note == 46) {
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.30f * SAMPLE_RATE);
                    oscs[i].velocity *= 0.5f;
                } else if (note == 41 || note == 43 || note == 45 || note == 47 || note == 48 || note == 50) {
                    oscs[i].waveform = WAVE_TRIANGLE;
                    oscs[i].render_note = note - 12;
                    oscs[i].decay_rate = 1.0f / (0.25f * SAMPLE_RATE);
                } else if (note == 49 || note == 57) {
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.8f * SAMPLE_RATE);
                } else if (note == 51 || note == 59) {
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.4f * SAMPLE_RATE);
                } else {
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].render_note = 60;
                    oscs[i].decay_rate = 1.0f / (0.1f * SAMPLE_RATE);
                }
            } else if (global_drum_kit >= DRUM_KIT_STD2) {
                const KitFlavor *kf = &KIT_FLAVORS[global_drum_kit - DRUM_KIT_STD2];
                int cls;
                if (note == 35 || note == 36) cls = 0;
                else if (note == 38 || note == 40) cls = 1;
                else if (note == 39 || note == 54) cls = 2;
                else if (note == 41 || note == 43 || note == 45 || note == 47 || note == 48 || note == 50) cls = 3;
                else if (note == 42 || note == 44) cls = 4;
                else if (note == 46) cls = 5;
                else if (note == 49 || note == 57) cls = 6;
                else if (note == 51 || note == 59) cls = 7;
                else cls = 8;
                oscs[i].waveform = kf->wave[cls];
                if (cls == 3 && oscs[i].waveform == WAVE_SINE) oscs[i].waveform = WAVE_SINE_PLS;
                oscs[i].decay_rate = 1.0f / (kf->dec[cls] * SAMPLE_RATE);
                oscs[i].velocity *= kf->vel[cls];
                if (cls == 3) oscs[i].render_note = note - 12;
                if (cls == 8) oscs[i].render_note = 60;
            } else {
                if (note == 35 || note == 36) { 
                    oscs[i].waveform = WAVE_TRIANGLE; 
                    oscs[i].render_note = 24; 
                    oscs[i].decay_rate = 1.0f / (0.15f * SAMPLE_RATE);
                } else if (note == 38 || note == 40) { 
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.15f * SAMPLE_RATE);
                    oscs[i].velocity *= 1.5f; 
                } else if (note == 42 || note == 44) { 
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.05f * SAMPLE_RATE);
                    oscs[i].velocity *= 0.5f; 
                } else if (note == 46) { 
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.25f * SAMPLE_RATE);
                    oscs[i].velocity *= 0.5f;
                } else if (note == 41 || note == 43 || note == 45 || note == 47 || note == 48 || note == 50) { 
                    oscs[i].waveform = WAVE_TRIANGLE;
                    oscs[i].render_note = note - 12; 
                    oscs[i].decay_rate = 1.0f / (0.25f * SAMPLE_RATE);
                } else if (note == 49 || note == 57) { 
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.8f * SAMPLE_RATE); 
                    oscs[i].velocity *= 1.2f; 
                } else if (note == 51 || note == 59) { 
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.4f * SAMPLE_RATE);
                } else if (note == 39 || note == 54) { 
                    oscs[i].waveform = WAVE_NOISE;
                    oscs[i].decay_rate = 1.0f / (0.15f * SAMPLE_RATE);
                } else { 
                    oscs[i].waveform = WAVE_NOISE; 
                    oscs[i].render_note = 60; 
                    oscs[i].decay_rate = 1.0f / (0.1f * SAMPLE_RATE);
                }
            }
        } else {
            oscs[i].waveform = get_wave_type(channel_program[ch], ch);
            if (global_auto_style == 4) {
                GMInst gbase = GM128[channel_program[ch]];
                const GMVar *gv = gm_var_lookup(channel_bank[ch], channel_program[ch]);
                if (gv) { gbase.wave = gv->wave; gbase.atk = gv->atk; gbase.dec = gv->dec; gbase.sus = gv->sus; gbase.rel = gv->rel; gbase.gain = gv->gain; gbase.oct = gv->oct; }
                const GMInst *gi = &gbase;
                oscs[i].attack_rate = 1.0f / (gi->atk * SAMPLE_RATE);
                oscs[i].decay_rate = 1.0f / (gi->dec * SAMPLE_RATE);
                oscs[i].sustain_level = gi->sus;
                oscs[i].release_rate = 1.0f / (gi->rel * SAMPLE_RATE);
                oscs[i].velocity *= gi->gain;
                oscs[i].render_note += gi->oct * 12;
                if (oscs[i].render_note < 0) oscs[i].render_note = 0;
                if (oscs[i].render_note > 127) oscs[i].render_note = 127;
            } else if (channel_program[ch] >= 40 && channel_program[ch] <= 55) {
                oscs[i].attack_rate = 1.0f / (0.1f * SAMPLE_RATE);
                oscs[i].release_rate = 1.0f / (0.4f * SAMPLE_RATE);
                oscs[i].sustain_level = 0.8f;
            }
        }
    }

    if (oscs[i].waveform == WAVE_FADE_NOISE) {
        oscs[i].attack_rate = 1.0f / (0.8f * SAMPLE_RATE);
        oscs[i].decay_rate = 1.0f / (0.5f * SAMPLE_RATE);
        oscs[i].sustain_level = 0.6f;
        oscs[i].release_rate = 1.0f / (0.5f * SAMPLE_RATE);
    }
    
    int trans = (ch == 9) ? 0 : global_transpose; 
    float freq = 440.0f * powf(2.0f, (oscs[i].render_note + trans - 69) / 12.0f) * channel_pitchbend[ch]; 
    oscs[i].phase_inc = freq / SAMPLE_RATE;
    if (oscs[i].drum_voice == DRUM_KICK) {
        oscs[i].phase_inc = ((global_drum_kit == DRUM_KIT_808) ? 155.0f : 115.0f) / SAMPLE_RATE;
        oscs[i].drum_phase2_inc = 52.0f / SAMPLE_RATE;
    } else if (oscs[i].drum_voice == DRUM_SNARE || oscs[i].drum_voice == DRUM_CLAP) {
        oscs[i].drum_phase2_inc = 185.0f / SAMPLE_RATE;
    } else if (oscs[i].drum_voice == DRUM_TOM) {
        float tom_freq = 90.0f + (note - 41) * 12.0f;
        oscs[i].phase_inc = tom_freq / SAMPLE_RATE;
        oscs[i].drum_phase2_inc = (tom_freq * 1.5f) / SAMPLE_RATE;
    } else if (oscs[i].drum_voice == DRUM_HAT) {
        oscs[i].phase_inc = 3770.0f / SAMPLE_RATE;
        oscs[i].drum_phase2_inc = 5630.0f / SAMPLE_RATE;
    } else if (oscs[i].drum_voice == DRUM_CYMBAL) {
        oscs[i].phase_inc = 2310.0f / SAMPLE_RATE;
        oscs[i].drum_phase2_inc = 3670.0f / SAMPLE_RATE;
    }
    oscs[i].phase = 0.0f;
    oscs[i].lfo_phase = 0.0f;
    oscs[i].sub_phase = 0.0f;
    oscs[i].noise_held = 0.0f;
    oscs[i].noise_timer = 0;
    oscs[i].cycle_count = 0;
    oscs[i].pink_state = 0.0f;
    for (int k = 0; k < 8; k++) oscs[i].sh_steps[k] = (int8_t)((rand() % 9) - 4);
    oscs[i].filter_state = 0.0f;
    
    oscs[i].env_state = ENV_ATTACK;
    oscs[i].env_val = 0.0f;

    // [v2.3.0] 追加ボイス: ヒット系は +7/+12、width は ±7セント、octlayer は +12 を重ねる。
    if (global_auto_style == 4 && ch != 9 && waveform_override == WAVE_AUTO) {
        const GMVar *gv = gm_var_lookup(channel_bank[ch], channel_program[ch]);
        int vflags = gv ? gv->flags : 0;
        if (channel_bank[ch] == 0 && channel_program[ch] == 55) vflags |= 4;
        int ex_semi[3]; float ex_gain[3]; float ex_cent[3]; int ex_n = 0;
        if (vflags & 4) {
            ex_semi[0] = 7;  ex_gain[0] = 0.80f; ex_cent[0] = 0.0f;
            ex_semi[1] = 12; ex_gain[1] = 0.65f; ex_cent[1] = 0.0f;
            ex_n = 2;
        } else {
            if (vflags & 1) {
                ex_semi[0] = 0; ex_gain[0] = 0.90f; ex_cent[0] = -7.0f;
                ex_semi[1] = 0; ex_gain[1] = 0.90f; ex_cent[1] = 7.0f;
                ex_n = 2;
            }
            if (vflags & 2) { ex_semi[ex_n] = 12; ex_gain[ex_n] = 0.65f; ex_cent[ex_n] = 0.0f; ex_n++; }
        }
        for (int e = 0; e < ex_n; e++) {
            int j = -1;
            for (int k = 0; k < MAX_OSC; k++) {
                if (!oscs[k].active || oscs[k].env_state == ENV_IDLE) { j = k; break; }
            }
            if (j < 0) {
                float min_env = 999.0f;
                for (int k = 0; k < MAX_OSC; k++) {
                    if (oscs[k].env_state == ENV_RELEASE && oscs[k].env_val < min_env) { min_env = oscs[k].env_val; j = k; }
                }
            }
            if (j < 0 || j == i) continue;
            oscs[j] = oscs[i];
            oscs[j].render_note = oscs[i].render_note + ex_semi[e];
            if (oscs[j].render_note > 127) oscs[j].render_note = 127;
            float f2 = 440.0f * powf(2.0f, (oscs[j].render_note + trans - 69) / 12.0f) * channel_pitchbend[ch];
            if (ex_cent[e] != 0.0f) f2 *= powf(2.0f, ex_cent[e] / 1200.0f);
            oscs[j].phase_inc = f2 / SAMPLE_RATE;
            oscs[j].velocity = oscs[i].velocity * ex_gain[e];
            oscs[j].phase = 0.0f;
        }
    }

    // [v2.3.1] Kick presence layers (mirror the SF2 font): a TRI_SUB
    // harmonic layer and a short SQUARE_25 mid punch on kick notes.
    if (ch == 9 && waveform_override == WAVE_AUTO && (note == 35 || note == 36)) {
        const float kick_hz = (global_drum_kit == DRUM_KIT_808) ? 155.0f : 115.0f;
        for (int layer = 0; layer < 2; layer++) {
            int j = -1;
            for (int k = 0; k < MAX_OSC; k++) {
                if (!oscs[k].active || oscs[k].env_state == ENV_IDLE) { j = k; break; }
            }
            if (j < 0) {
                float min_env = 999.0f;
                for (int k = 0; k < MAX_OSC; k++) {
                    if (oscs[k].env_state == ENV_RELEASE && oscs[k].env_val < min_env) { min_env = oscs[k].env_val; j = k; }
                }
            }
            if (j < 0 || j == i) continue;
            oscs[j] = oscs[i];
            oscs[j].drum_voice = DRUM_NONE;
            oscs[j].drum_phase2_inc = 0.0f;
            oscs[j].phase_inc = kick_hz / SAMPLE_RATE;
            oscs[j].phase = 0.0f;
            oscs[j].sub_phase = 0.0f;
            if (layer == 0) {
                oscs[j].waveform = WAVE_TRI_SUB;
                oscs[j].decay_rate = 1.0f / (0.10f * SAMPLE_RATE);
                oscs[j].velocity = oscs[i].velocity * 0.40f;
            } else {
                oscs[j].waveform = WAVE_SQUARE_25;
                oscs[j].decay_rate = 1.0f / (0.05f * SAMPLE_RATE);
                oscs[j].velocity = oscs[i].velocity * 0.30f;
            }
        }
    }
}

void note_off(int track, int ch, int note) {
    for(int i = 0; i < MAX_OSC; i++) {
        if(oscs[i].active && oscs[i].note == note && oscs[i].channel == ch && oscs[i].track == track) {
            if (ch != 9) oscs[i].env_state = ENV_RELEASE; // ドラムはノートオフに関係なくワンショット再生
        }
    }
}

// [v2.3.2] UI warning beeps for the GM128 gate (square blips on a reserved
// track/channel so song voices are never matched by the release calls).
static void ui_warn_beep(int note) {
    int saved_ovr = channel_override[15];
    float saved_pb = channel_pitchbend[15];
    channel_override[15] = WAVE_SQUARE_25;
    channel_pitchbend[15] = 1.0f;
    note_on(-9, 15, note - global_transpose, 110);
    channel_override[15] = saved_ovr;
    channel_pitchbend[15] = saved_pb;
    gm128_beep_off_timer = 9;
}
static void ui_warn_beep_stop(void) {
    note_off(-9, 15, 81 - global_transpose);
    note_off(-9, 15, 88 - global_transpose);
    gm128_beep_off_timer = 0;
}
static void ui_warn_beep_tick(void) {
    if (gm128_beep_off_timer > 0 && --gm128_beep_off_timer == 0) ui_warn_beep_stop();
}

void audition_play(int track) {
    int ch = track_last_channel[track];
    if (ch < 0) ch = 0;
    if (audition_timer > 0) note_off(audition_track, audition_ch, 69);
    audition_track = track;
    audition_ch = ch;
    audition_timer = 36;
    note_on(track, ch, 69, 100);
}
void audition_tick() {
    if (audition_timer > 0) {
        audition_timer--;
        if (audition_timer == 0) note_off(audition_track, audition_ch, 69);
    }
}

typedef struct {
    u8* ptr;
    u8* end;
    u8 last_status;
    double next_tick;
    bool finished;
} MidiTrack;

MidiTrack tracks[MAX_TRACKS];
int num_tracks = 0;
u8* midi_data = NULL;
u16 division = 480;
double current_tick = 0.0;
double ticks_per_sample = 0.0;
bool playing = false;
double next_midi_event_tick = 0.0;
bool midi_tracks_finished = true;

u32 read_var_len(u8 **ptr, u8 *end) {
    u32 val = 0;
    u8 c;
    do {
        if (*ptr >= end) return val;
        c = *(*ptr)++;
        val = (val << 7) | (c & 0x7F);
    } while (c & 0x80);
    return val;
}

// 全トラックを毎サンプル走査せず、次にイベントが発生するtickだけを保持する。
void refresh_next_midi_event_tick() {
    midi_tracks_finished = true;
    next_midi_event_tick = 0.0;
    bool found = false;
    for (int t = 0; t < num_tracks; t++) {
        if (tracks[t].finished) continue;
        midi_tracks_finished = false;
        if (!found || tracks[t].next_tick < next_midi_event_tick) {
            next_midi_event_tick = tracks[t].next_tick;
            found = true;
        }
    }
}

const char* gm_family_name(int program) {
    static const char* names[16] = {"Piano", "Chromatic", "Organ", "Guitar", "Bass", "Strings", "Ensemble", "Brass", "Reed", "Pipe", "Synth Lead", "Synth Pad", "Synth FX", "Ethnic", "Percussive", "Sound FX"};
    if (program < 0 || program > 127) return "Unknown";
    return names[program / 8];
}

void copy_midi_text(char* dst, int dst_size, const u8* src, u32 len) {
    int n = (len < (u32)(dst_size - 1)) ? (int)len : dst_size - 1;
    for (int i = 0; i < n; i++) {
        u8 c = src[i];
        dst[i] = (c >= 32 && c != 127) ? (char)c : ' ';
    }
    dst[n] = '\0';
}

void analyze_track_metadata(int index, u8* start, u8* end) {
    snprintf(track_name[index], sizeof(track_name[index]), "Track %d", index + 1);
    strcpy(track_instrument[index], "Unknown");
    u8* q = start;
    u8 running = 0;
    int first_program = -1;
    int first_channel = -1;
    while (q < end) {
        read_var_len(&q, end);
        if (q >= end) break;
        u8 status = *q;
        if (status & 0x80) { running = status; q++; } else status = running;
        if (status == 0xFF) {
            if (q >= end) break;
            u8 meta_type = *q++;
            u32 len = read_var_len(&q, end);
            if (q + len > end) break;
            if (meta_type == 0x03 && len > 0) copy_midi_text(track_name[index], sizeof(track_name[index]), q, len);
            if (meta_type == 0x04 && len > 0) copy_midi_text(track_instrument[index], sizeof(track_instrument[index]), q, len);
            q += len;
            if (meta_type == 0x2F) break;
        } else if (status == 0xF0 || status == 0xF7) {
            u32 len = read_var_len(&q, end);
            if (q + len > end) break;
            q += len;
        } else {
            u8 type = status & 0xF0;
            int ch = status & 0x0F;
            int bytes = (type == 0xC0 || type == 0xD0) ? 1 : 2;
            if (q + bytes > end) break;
            if (first_channel < 0 && type >= 0x80 && type <= 0xE0) first_channel = ch;
            if (type == 0xC0 && first_program < 0) first_program = q[0];
            q += bytes;
        }
    }
    if (first_channel >= 0) track_last_channel[index] = first_channel;
    if (first_channel == 9) strcpy(track_instrument[index], "Drum Kit");
    else if (strcmp(track_instrument[index], "Unknown") == 0 && first_program >= 0) {
        strncpy(track_instrument[index], gm_family_name(first_program), sizeof(track_instrument[index]) - 1);
        track_instrument[index][sizeof(track_instrument[index]) - 1] = '\0';
    }
}

void set_tempo(u32 tempo_us) {
    if (tempo_us == 0) tempo_us = 500000;
    ticks_per_sample = (double)division / (((double)tempo_us / 1000000.0) * SAMPLE_RATE);
    current_bpm = 60000000.0 / (double)tempo_us;
}

// --- 曲の長さ計算をフレーム分割で行うための一時状態 ---
MidiTrack calc_tracks[MAX_TRACKS];
int calc_num_tracks = 0;
double calc_current_tick = 0.0;
double calc_time_sec = 0.0;
u32 calc_tempo_us = 500000;
double calc_last_note_time = 0.0;
bool calc_finished = false;

// 曲の長さ計算を開始する（最初に1回だけ呼ぶ）
void calculate_total_time_start() {
    memcpy(calc_tracks, tracks, sizeof(tracks));
    calc_num_tracks = num_tracks;
    calc_current_tick = 0.0;
    calc_time_sec = 0.0;
    calc_tempo_us = 500000;
    calc_last_note_time = 0.0;
    calc_finished = false;

    // ピアノロール用イベントの初期化
    note_event_count = 0;
    for (int ch = 0; ch < 16; ch++) {
        for (int note = 0; note < 128; note++) {
            calc_note_on_time[ch][note] = -1.0f;
        }
    }
}

// 曲の長さ計算をmax_eventsイベント分だけ進める（毎フレーム呼ぶ）
// 計算が完了したらtrueを返す
bool calculate_total_time_step(int max_events) {
    if (calc_finished) return true;

    for (int e = 0; e < max_events; e++) {
        bool all_finished = true;
        double min_next_tick = -1.0;
        int next_track = -1;

        for (int t = 0; t < calc_num_tracks; t++) {
            if (!calc_tracks[t].finished) {
                all_finished = false;
                if (min_next_tick < 0.0 || calc_tracks[t].next_tick < min_next_tick) {
                    min_next_tick = calc_tracks[t].next_tick;
                    next_track = t;
                }
            }
        }
        if (all_finished) {
            // 残ったノートオンを強制終了
            for (int ch = 0; ch < 16; ch++) {
                for (int note = 0; note < 128; note++) {
                    float start = calc_note_on_time[ch][note];
                    if (start >= 0.0f) {
                        if (note_event_count < MAX_NOTE_EVENTS) {
                            note_events[note_event_count].start_time = start;
                            note_events[note_event_count].end_time = (float)calc_time_sec;
                            note_events[note_event_count].note = note;
                            note_events[note_event_count].channel = ch;
                            note_event_count++;
                        }
                        calc_note_on_time[ch][note] = -1.0f;
                    }
                }
            }
            calc_finished = true;
            return true;
        }

        double delta_tick = min_next_tick - calc_current_tick;
        if (delta_tick > 0) {
            calc_time_sec += delta_tick * (calc_tempo_us / 1000000.0) / division;
            calc_current_tick = min_next_tick;
        }

        int t = next_track;
        u8 status = *(calc_tracks[t].ptr);
        if (status & 0x80) {
            calc_tracks[t].last_status = status;
            calc_tracks[t].ptr++;
        } else {
            status = calc_tracks[t].last_status;
        }

        u8 type = status & 0xF0;
        u8 ch = status & 0x0F;

        if (type == 0x90) {
            u8 note = calc_tracks[t].ptr[0];
            u8 vel = calc_tracks[t].ptr[1];
            calc_tracks[t].ptr += 2;
            
            if (vel > 0) {
                // ノートオン
                if (ch < 16 && note < 128) {
                    calc_note_on_time[ch][note] = (float)calc_time_sec;
                }
            } else {
                // ベロシティ0のノートオン＝ノートオフ
                if (ch < 16 && note < 128) {
                    float start = calc_note_on_time[ch][note];
                    if (start >= 0.0f) {
                        if (note_event_count < MAX_NOTE_EVENTS) {
                            note_events[note_event_count].start_time = start;
                            note_events[note_event_count].end_time = (float)calc_time_sec;
                            note_events[note_event_count].note = note;
                            note_events[note_event_count].channel = ch;
                            note_event_count++;
                        }
                        calc_note_on_time[ch][note] = -1.0f;
                    }
                }
            }
            calc_last_note_time = calc_time_sec;
        }
        else if (type == 0x80) {
            u8 note = calc_tracks[t].ptr[0];
            calc_tracks[t].ptr += 2; // ベロシティもスキップ
            if (ch < 16 && note < 128) {
                float start = calc_note_on_time[ch][note];
                if (start >= 0.0f) {
                    if (note_event_count < MAX_NOTE_EVENTS) {
                        note_events[note_event_count].start_time = start;
                        note_events[note_event_count].end_time = (float)calc_time_sec;
                        note_events[note_event_count].note = note;
                        note_events[note_event_count].channel = ch;
                        note_event_count++;
                    }
                    calc_note_on_time[ch][note] = -1.0f;
                }
            }
            calc_last_note_time = calc_time_sec;
        }
        else if (type == 0xC0 || type == 0xD0) { calc_tracks[t].ptr++; }
        else if (type == 0xB0 || type == 0xE0 || type == 0xA0) { calc_tracks[t].ptr += 2; }
        else if (status == 0xFF) {
            u8 meta_type = *calc_tracks[t].ptr++;
            u32 len = read_var_len(&(calc_tracks[t].ptr), calc_tracks[t].end);
            if (meta_type == 0x51 && len == 3) {
                calc_tempo_us = (calc_tracks[t].ptr[0] << 16) | (calc_tracks[t].ptr[1] << 8) | calc_tracks[t].ptr[2];
            } else if (meta_type == 0x2F) {
                calc_tracks[t].finished = true;
            }
            calc_tracks[t].ptr += len;
        } else if (status == 0xF0 || status == 0xF7) {
            u32 len = read_var_len(&(calc_tracks[t].ptr), calc_tracks[t].end);
            calc_tracks[t].ptr += len;
        }

        if (!calc_tracks[t].finished && calc_tracks[t].ptr < calc_tracks[t].end) {
            calc_tracks[t].next_tick += read_var_len(&(calc_tracks[t].ptr), calc_tracks[t].end);
        } else {
            calc_tracks[t].finished = true;
        }
    }
    return false; // まだ終わっていない
}

double calculate_total_time_result() {
    return calc_last_note_time > 0.0 ? calc_last_note_time : calc_time_sec;
}

// 互換性のための一括版（設定画面など、分割不要な場面用）
double calculate_total_time() {
    calculate_total_time_start();
    while (!calculate_total_time_step(100000)) { }
    return calculate_total_time_result();
}

void stop_midi() {
    picker_open = false;
    wave_edit_open = false;
    audition_timer = 0;
    playing = false;
    paused = false;
    if (wav_play_file) {
        fclose(wav_play_file);
        wav_play_file = NULL;
    }
    wav_playback = false;
    wav_playback_finished = false;
    wav_play_data_position = 0;
    wav_stage_len = 0;
    wav_stage_pos = 0;
    wav_file_read_position = 0;
    if (mp3_play_file) {
        fclose(mp3_play_file);
        mp3_play_file = NULL;
    }
    mp3_playback = false;
    mp3_playback_finished = false;
    mp3_inbuf_len = 0;
    mp3_inbuf_pos = 0;
    mp3_pcm_frames = 0;
    mp3_pcm_pos = 0;
    mp3_decoded_frames = 0;
    midi_tracks_finished = true;
    next_midi_event_tick = 0.0;
    if (midi_data) { free(midi_data); midi_data = NULL; }
    num_tracks = 0;
    global_midi_size = 0;
    for(int i=0; i<MAX_OSC; i++) { oscs[i].active = false; oscs[i].env_state = ENV_IDLE; }
    clear_pianoroll();
    
    memset(delay_buf_L, 0, sizeof(delay_buf_L));
    memset(delay_buf_R, 0, sizeof(delay_buf_R));
    memset(reverb_comb_buf, 0, sizeof(reverb_comb_buf));
    delay_ptr = 0;
    
    for(int i=0; i<16; i++) {
        channel_program[i] = 0;
        channel_bank[i] = 0;
        auto_random_wave[i] = -1;
        channel_volume_cc[i] = 100;
        channel_pan_cc[i] = 64;
        channel_pitchbend[i] = 1.0f;
        channel_peak[i] = 0.0f;
        channel_modulation[i] = 0;
        channel_cutoff[i] = 127;
    }
    
    current_time_sec = 0.0;
    current_bpm = 120.0;
}

void seek_midi(double target_sec) {
    if (!midi_data || global_midi_size == 0) return;
    bool was_playing = playing;
    playing = false; 

    u16 tracks_count = (midi_data[10] << 8) | midi_data[11];
    num_tracks = 0; 
    u8* p = midi_data + 14;
    
    for (int i = 0; i < tracks_count && p < midi_data + global_midi_size; i++) {
        if (memcmp(p, "MTrk", 4) == 0) {
            u32 track_len = (p[4] << 24) | (p[5] << 16) | (p[6] << 8) | p[7];
            if (num_tracks < MAX_TRACKS) {
                tracks[num_tracks].ptr = p + 8;
                tracks[num_tracks].end = tracks[num_tracks].ptr + track_len;
                tracks[num_tracks].last_status = 0;
                tracks[num_tracks].next_tick = read_var_len(&(tracks[num_tracks].ptr), tracks[num_tracks].end);
                tracks[num_tracks].finished = false;
                num_tracks++;
            }
            p += 8 + track_len;
        } else {
            u32 chunk_len = (p[4] << 24) | (p[5] << 16) | (p[6] << 8) | p[7];
            p += 8 + chunk_len;
        }
    }

    for(int i=0; i<MAX_OSC; i++) { oscs[i].active = false; oscs[i].env_state = ENV_IDLE; }
    clear_pianoroll();
    for(int i=0; i<16; i++) {
        channel_program[i] = 0;
        channel_bank[i] = 0;
        auto_random_wave[i] = -1;
        channel_volume_cc[i] = 100;
        channel_pan_cc[i] = 64;
        channel_pitchbend[i] = 1.0f;
        channel_modulation[i] = 0;
        channel_cutoff[i] = 127;
    }
    set_tempo(500000);
    current_tick = 0.0;
    current_time_sec = 0.0;
    
    while(current_time_sec < target_sec) {
        bool all_finished = true;
        double min_next_tick = -1.0;
        int next_track = -1;
        
        for (int t = 0; t < num_tracks; t++) {
            if (!tracks[t].finished) {
                all_finished = false;
                if (min_next_tick < 0.0 || tracks[t].next_tick < min_next_tick) {
                    min_next_tick = tracks[t].next_tick;
                    next_track = t;
                }
            }
        }
        if (all_finished) break;
        
        double delta_tick = min_next_tick - current_tick;
        if (delta_tick > 0) {
            double time_per_tick = 1.0 / (ticks_per_sample * SAMPLE_RATE);
            double delta_time = delta_tick * time_per_tick;
            
            if (current_time_sec + delta_time > target_sec) {
                current_tick += (target_sec - current_time_sec) / time_per_tick;
                current_time_sec = target_sec;
                break;
            }
            
            current_time_sec += delta_time;
            current_tick = min_next_tick;
        }
        
        int t = next_track;
        u8 status = *(tracks[t].ptr);
        if (status & 0x80) { tracks[t].last_status = status; tracks[t].ptr++; } 
        else { status = tracks[t].last_status; }
        
        u8 type = status & 0xF0;
        u8 ch = status & 0x0F;
        
        if (type == 0x90) { tracks[t].ptr += 2; }
        else if (type == 0x80) { tracks[t].ptr += 2; }
        else if (type == 0xC0) { channel_program[ch] = *tracks[t].ptr++; }
        else if (type == 0xD0) { tracks[t].ptr++; }
        else if (type == 0xB0) { 
            u8 cc_num = *tracks[t].ptr++;
            u8 cc_val = *tracks[t].ptr++;
            if (cc_num == 0) channel_bank[ch] = cc_val;
            if (cc_num == 7) channel_volume_cc[ch] = cc_val;
            if (cc_num == 10) channel_pan_cc[ch] = cc_val;
            if (cc_num == 1) channel_modulation[ch] = cc_val;
            if (cc_num == 74) channel_cutoff[ch] = cc_val;
        } else if (type == 0xE0) { 
            u8 lsb = *tracks[t].ptr++;
            u8 msb = *tracks[t].ptr++;
            int bend = (msb << 7) | lsb;
            channel_pitchbend[ch] = powf(2.0f, (bend - 8192) / 8192.0f * 2.0f / 12.0f);
            update_all_oscs_freq();
        } else if (type == 0xA0) { tracks[t].ptr += 2; }
        else if (status == 0xFF) {
            u8 meta_type = *tracks[t].ptr++;
            u32 len = read_var_len(&(tracks[t].ptr), tracks[t].end);
            if (meta_type == 0x51 && len == 3) {
                u32 tempo = (tracks[t].ptr[0] << 16) | (tracks[t].ptr[1] << 8) | tracks[t].ptr[2];
                set_tempo(tempo);
            } else if (meta_type == 0x2F) { tracks[t].finished = true; }
            tracks[t].ptr += len;
        } else if (status == 0xF0 || status == 0xF7) {
            u32 len = read_var_len(&(tracks[t].ptr), tracks[t].end);
            tracks[t].ptr += len;
        }
        
        if (!tracks[t].finished && tracks[t].ptr < tracks[t].end) {
            tracks[t].next_tick += read_var_len(&(tracks[t].ptr), tracks[t].end);
        } else { tracks[t].finished = true; }
    }
    
    refresh_next_midi_event_tick();
    update_all_oscs_freq();
    playing = was_playing;
}

bool load_midi(const char* filename) {
    stop_midi();
    ndspChnSetRate(0, SAMPLE_RATE);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    char path[512];
    size_t dir_len = strlen(current_dir_path);
    size_t file_len = filename ? strlen(filename) : 0;
    bool needs_slash = dir_len > 0 && current_dir_path[dir_len - 1] != '/';
    if (!filename || dir_len + (needs_slash ? 1u : 0u) + file_len + 1u > sizeof(path)) {
        return false;
    }
    memcpy(path, current_dir_path, dir_len);
    size_t path_pos = dir_len;
    if (needs_slash) path[path_pos++] = '/';
    memcpy(path + path_pos, filename, file_len + 1u);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
    global_midi_size = size; 
    midi_data = (u8*)malloc(size); fread(midi_data, 1, size, f); fclose(f);
    if (memcmp(midi_data, "MThd", 4) != 0) { stop_midi(); return false; }
    
    u16 tracks_count = (midi_data[10] << 8) | midi_data[11];
    division = (midi_data[12] << 8) | midi_data[13];
    num_tracks = 0; u8* p = midi_data + 14;
    for (int i = 0; i < tracks_count && p < midi_data + size; i++) {
        if (memcmp(p, "MTrk", 4) == 0) {
            u32 track_len = (p[4] << 24) | (p[5] << 16) | (p[6] << 8) | p[7];
            if (num_tracks < MAX_TRACKS) {
                tracks[num_tracks].ptr = p + 8;
                tracks[num_tracks].end = tracks[num_tracks].ptr + track_len;
                tracks[num_tracks].last_status = 0;
                analyze_track_metadata(num_tracks, p + 8, p + 8 + track_len);
                tracks[num_tracks].next_tick = read_var_len(&(tracks[num_tracks].ptr), tracks[num_tracks].end);
                tracks[num_tracks].finished = false;
                num_tracks++;
            }
            p += 8 + track_len;
        } else {
            u32 chunk_len = (p[4] << 24) | (p[5] << 16) | (p[6] << 8) | p[7];
            p += 8 + chunk_len;
        }
    }
    if (num_tracks > 0) {
        refresh_next_midi_event_tick();
        set_tempo(500000); 
        current_tick = 0.0; 

        // 曲の長さ計算はフレーム分割で行うため、ここではSTATE_LOADINGに遷移するだけ
        calculate_total_time_start();
        loading_progress = 0.0f;
        loading_kind = LOADING_MIDI;
        strncpy(loading_filename, filename, MAX_FILENAME - 1);
        loading_filename[MAX_FILENAME - 1] = '\0';
        app_state = STATE_LOADING;

        // 曲をロードした瞬間に、その曲の個別設定を読み込む
        load_midi_settings(filename);

        playing = false;  // 長さ計算が終わるまで再生は開始しない
        paused = false;
        return true;
    }
    stop_midi(); return false;
}

// 前方宣言（sort_file_list_stepは後方で定義される）
bool sort_file_list_step(int max_steps);

// STATE_LOADING中に毎フレーム呼ぶ（MIDIロード用）。完了したらtrueを返す。
bool update_loading_step_midi() {
    // 1フレームあたりの処理イベント数。多すぎるとフレームが重くなるので調整可能。
    const int EVENTS_PER_FRAME = 4000;
    bool done = calculate_total_time_step(EVENTS_PER_FRAME);

    // 進捗は「各トラックの読み取り位置(ptr) / トラック全体サイズ」の平均で概算する
    double total_ratio = 0.0;
    for (int t = 0; t < calc_num_tracks; t++) {
        long full_size = (long)(tracks[t].end - tracks[t].ptr);
        if (full_size <= 0) { total_ratio += 1.0; continue; }
        long read_size = (long)(calc_tracks[t].ptr - tracks[t].ptr);
        if (read_size < 0) read_size = 0;
        if (read_size > full_size) read_size = full_size;
        total_ratio += (double)read_size / (double)full_size;
    }
    loading_progress = calc_num_tracks > 0 ? (float)(total_ratio / calc_num_tracks) : 1.0f;
    if (loading_progress > 0.98f && !done) loading_progress = 0.98f; // 完了直前で頭打ちにして滑らかに見せる

    if (done) {
        total_time_sec = calculate_total_time_result();
        loading_progress = 1.0f;
        playing = true;
        paused = false;
        app_state = STATE_PLAYING;
        return true;
    }
    return false;
}

static void wav_write_u16(FILE* f, u16 value) {
    u8 b[2] = {(u8)(value & 0xFF), (u8)((value >> 8) & 0xFF)};
    fwrite(b, 1, sizeof(b), f);
}

static void wav_write_u32(FILE* f, u32 value) {
    u8 b[4] = {
        (u8)(value & 0xFF), (u8)((value >> 8) & 0xFF),
        (u8)((value >> 16) & 0xFF), (u8)((value >> 24) & 0xFF)
    };
    fwrite(b, 1, sizeof(b), f);
}

static bool write_wav_header(FILE* f, u32 data_bytes) {
    if (!f || fseek(f, 0, SEEK_SET) != 0) return false;
    fwrite("RIFF", 1, 4, f);
    wav_write_u32(f, 36u + data_bytes);
    fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f);
    wav_write_u32(f, 16);
    wav_write_u16(f, 1);
    wav_write_u16(f, 2);
    wav_write_u32(f, SAMPLE_RATE);
    wav_write_u32(f, SAMPLE_RATE * 2u * sizeof(s16));
    wav_write_u16(f, 2u * sizeof(s16));
    wav_write_u16(f, 16);
    fwrite("data", 1, 4, f);
    wav_write_u32(f, data_bytes);
    return ferror(f) == 0;
}

void finish_wav_export(bool cancelled) {
    if (!wav_export_file) {
        wav_exporting = false;
        wav_export_reached_end = false;
        return;
    }
    if (!cancelled) {
        u32 data_bytes = wav_export_data_bytes > 0xFFFFFF00ULL ? 0xFFFFFF00u : (u32)wav_export_data_bytes;
        write_wav_header(wav_export_file, data_bytes);
        fflush(wav_export_file);
    }
    fclose(wav_export_file);
    wav_export_file = NULL;
    if (cancelled && wav_export_path[0] != '\0') remove(wav_export_path);
    wav_exporting = false;
    wav_export_reached_end = false;
    wav_export_data_bytes = 0;
    if (!cancelled) request_completion_notification();
}

bool start_wav_export(const char* filename) {
    if (!filename || wav_exporting) return false;
    mkdir("sdmc:/midi", 0777);
    mkdir("sdmc:/midi/export", 0777);

    char base[MAX_FILENAME];
    size_t base_len = strnlen(filename, sizeof(base) - 1);
    memcpy(base, filename, base_len);
    base[base_len] = '\0';
    char* dot = strrchr(base, '.');
    if (dot && (strcasecmp(dot, ".mid") == 0 || strcasecmp(dot, ".midi") == 0)) *dot = '\0';
    for (char* p = base; *p; p++) {
        if (*p == '/' || *p == '\\' || *p == ':' || *p == '*' || *p == '?' ||
            *p == '"' || *p == '<' || *p == '>' || *p == '|') *p = '_';
    }
    if (base[0] == '\0') strcpy(base, "export");

    int path_len = snprintf(wav_export_path, sizeof(wav_export_path),
                            "sdmc:/midi/export/%s.wav", base);
    if (path_len < 0 || (size_t)path_len >= sizeof(wav_export_path)) return false;

    FILE* out = fopen(wav_export_path, "wb+");
    if (!out) return false;
    setvbuf(out, wav_export_io_buffer, _IOFBF, sizeof(wav_export_io_buffer));
    if (!write_wav_header(out, 0)) {
        fclose(out);
        remove(wav_export_path);
        return false;
    }
    if (!load_midi(filename)) {
        fclose(out);
        remove(wav_export_path);
        return false;
    }

    wav_export_file = out;
    wav_export_data_bytes = 0;
    wav_export_reached_end = false;
    wav_exporting = true;
    return true;
}

static u16 wav_read_u16(const u8* p) {
    return (u16)(p[0] | (p[1] << 8));
}

static u32 wav_read_u32(const u8* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

bool filename_ext_is(const char* filename, const char* ext) {
    if (!filename || !ext) return false;
    const char* dot = strrchr(filename, '.');
    return dot && strcasecmp(dot, ext) == 0;
}

bool load_wav(const char* filename) {
    if (!filename) return false;
    stop_midi();

    char path[512];
    size_t dir_len = strlen(current_dir_path);
    size_t file_len = strlen(filename);
    bool needs_slash = dir_len > 0 && current_dir_path[dir_len - 1] != '/';
    if (dir_len + (needs_slash ? 1u : 0u) + file_len + 1u > sizeof(path)) return false;
    memcpy(path, current_dir_path, dir_len);
    size_t path_pos = dir_len;
    if (needs_slash) path[path_pos++] = '/';
    memcpy(path + path_pos, filename, file_len + 1u);

    FILE* f = fopen(path, "rb");
    if (!f) return false;

    u8 riff[12];
    if (fread(riff, 1, sizeof(riff), f) != sizeof(riff) ||
        memcmp(riff, "RIFF", 4) != 0 || memcmp(riff + 8, "WAVE", 4) != 0) {
        fclose(f);
        return false;
    }

    bool fmt_found = false;
    bool data_found = false;
    u16 audio_format = 0;
    u16 channels = 0;
    u16 bits = 0;
    u32 sample_rate = 0;
    u32 data_offset = 0;
    u32 data_size = 0;
    u8 chunk_header[8];

    while (fread(chunk_header, 1, sizeof(chunk_header), f) == sizeof(chunk_header)) {
        u32 chunk_size = wav_read_u32(chunk_header + 4);
        long chunk_data_pos = ftell(f);
        if (memcmp(chunk_header, "fmt ", 4) == 0 && chunk_size >= 16) {
            u8 fmt[16];
            if (fread(fmt, 1, sizeof(fmt), f) != sizeof(fmt)) break;
            audio_format = wav_read_u16(fmt);
            channels = wav_read_u16(fmt + 2);
            sample_rate = wav_read_u32(fmt + 4);
            bits = wav_read_u16(fmt + 14);
            fmt_found = true;
        } else if (memcmp(chunk_header, "data", 4) == 0) {
            data_offset = (u32)chunk_data_pos;
            data_size = chunk_size;
            data_found = true;
            break;
        }
        long next_chunk = chunk_data_pos + chunk_size + (chunk_size & 1u);
        if (fseek(f, next_chunk, SEEK_SET) != 0) break;
    }

    if (!fmt_found || !data_found || audio_format != 1 || bits != 16 ||
        (channels != 1 && channels != 2) || sample_rate < 8000 || sample_rate > 48000 || data_size == 0) {
        fclose(f);
        return false;
    }
    if (fseek(f, data_offset, SEEK_SET) != 0) {
        fclose(f);
        return false;
    }

    wav_play_file = f;
    wav_playback = true;
    wav_playback_finished = false;
    wav_play_data_offset = data_offset;
    wav_play_data_size = data_size;
    wav_play_data_position = 0;
    wav_stage_reset();
    wav_play_sample_rate = sample_rate;
    wav_play_channels = channels;
    current_time_sec = 0.0;
    total_time_sec = (double)data_size / (sample_rate * channels * sizeof(s16));
    playing = true;
    paused = false;
    show_keyboard = false;
    if (!is_view_mode_available(top_screen_mode)) top_screen_mode = 0;
    app_state = STATE_PLAYING;
    ndspChnSetRate(0, sample_rate);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    return true;
}

static bool mp3_refill(void) {
    if (mp3_inbuf_pos > 0) {
        memmove(mp3_inbuf, mp3_inbuf + mp3_inbuf_pos, mp3_inbuf_len - mp3_inbuf_pos);
        mp3_inbuf_len -= mp3_inbuf_pos;
        mp3_inbuf_pos = 0;
    }
    if (mp3_inbuf_len >= (int)sizeof(mp3_inbuf)) return true;
    size_t want = sizeof(mp3_inbuf) - (size_t)mp3_inbuf_len;
    size_t got = fread(mp3_inbuf + mp3_inbuf_len, 1, want, mp3_play_file);
    mp3_inbuf_len += (int)got;
    // DL追尾中は「今のファイル端」が本当の終端ではない。EOFラッチを外して次回読めるようにする
    if (got < want && g_follow_dl && mp3_play_file) clearerr(mp3_play_file);
    return got > 0 || mp3_inbuf_len > 0;
}

static int mp3_decode_next(void) {
    // 1フレーム分デコードして mp3_pcm へ。per-channel のフレーム数を返す（0=終了/異常）
    for (int guard = 0; guard < 128; guard++) {
        int remaining = mp3_inbuf_len - mp3_inbuf_pos;
        if (remaining <= 0) {
            if (!mp3_refill()) return 0;
            remaining = mp3_inbuf_len - mp3_inbuf_pos;
            if (remaining <= 0) return 0;
        }
        mp3dec_frame_info_t info;
        int samples = mp3dec_decode_frame(&mp3_dec, mp3_inbuf + mp3_inbuf_pos, remaining, mp3_pcm, &info);
        if (info.frame_bytes <= 0) {
            if (!mp3_refill()) return 0;
            continue;
        }
        mp3_inbuf_pos += info.frame_bytes;
        if (info.bitrate_kbps > 0) mp3_bitrate_kbps = info.bitrate_kbps;
        if (samples > 0) {
            if (info.hz > 0 && info.channels > 0) {
                mp3_play_sample_rate = (u32)info.hz;
                mp3_play_channels = (u16)info.channels;
            }
            mp3_pcm_frames = samples;
            mp3_pcm_pos = 0;
            return samples;
        }
        // samples==0 はID3等のメタ情報。通過して次のフレームへ
    }
    return 0;
}

static void mp3_rewind(void) {
    if (!mp3_play_file) return;
    fseek(mp3_play_file, 0, SEEK_SET);
    mp3dec_init(&mp3_dec);
    mp3_inbuf_len = 0;
    mp3_inbuf_pos = 0;
    mp3_pcm_frames = 0;
    mp3_pcm_pos = 0;
    mp3_decoded_frames = 0;
    current_time_sec = 0.0;
}

// ---------- MP3タグ (ID3v2 / ID3v1) ----------
static char tag_title[256] = "";
static char tag_artist[256] = "";
static char tag_album[256] = "";

static void tag_convert(const u8* p, size_t len, int enc, char* out, size_t cap) {
    size_t o = 0;
    if (cap == 0) return;
    if (enc == 1 || enc == 2) {
        // UTF-16 (enc1=BOM付き, enc2=BE固定) → UTF-8 (BMPのみ)
        bool le = false;
        if (enc == 1 && len >= 2) {
            if (p[0] == 0xFF && p[1] == 0xFE) { le = true; p += 2; len -= 2; }
            else if (p[0] == 0xFE && p[1] == 0xFF) { p += 2; len -= 2; }
        }
        for (size_t i = 0; i + 1 < len; i += 2) {
            u32 cp = le ? (u32)(p[i] | (p[i + 1] << 8)) : (u32)((p[i] << 8) | p[i + 1]);
            if (cp == 0) break;
            if (cp >= 0xD800 && cp <= 0xDFFF) cp = '?';
            if (cp < 0x80) { if (o + 1 >= cap) break; out[o++] = (char)cp; }
            else if (cp < 0x800) { if (o + 2 >= cap) break; out[o++] = (char)(0xC0 | (cp >> 6)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
            else { if (o + 3 >= cap) break; out[o++] = (char)(0xE0 | (cp >> 12)); out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
        }
    } else if (enc == 3) {
        // UTF-8 そのまま
        for (size_t i = 0; i < len && p[i]; i++) { if (o + 1 >= cap) break; out[o++] = (char)p[i]; }
    } else {
        // Latin-1 → UTF-8
        for (size_t i = 0; i < len && p[i]; i++) {
            u32 cp = p[i];
            if (cp < 0x80) { if (o + 1 >= cap) break; out[o++] = (char)cp; }
            else { if (o + 2 >= cap) break; out[o++] = (char)(0xC0 | (cp >> 6)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
        }
    }
    out[o] = 0;
}

static void tag_trim_spaces(char* s) {
    size_t n = strlen(s);
    while (n > 0 && s[n - 1] == ' ') s[--n] = 0;
}

// ファイル先頭のID3v2、無ければ末尾のID3v1を読む。読み終わったら位置を先頭へ戻す。
// ストリーミング中（ファイルが伸びている途中）でも、先頭にあるv2はそのまま読める。
static void parse_id3_tags(FILE* f) {
    tag_title[0] = tag_artist[0] = tag_album[0] = 0;
    u8 hdr[10];
    fseek(f, 0, SEEK_SET);
    if (fread(hdr, 1, 10, f) == 10 && hdr[0] == 'I' && hdr[1] == 'D' && hdr[2] == '3') {
        int ver = hdr[3];
        long tsize = ((long)(hdr[6] & 0x7F) << 21) | ((long)(hdr[7] & 0x7F) << 14) |
                     ((long)(hdr[8] & 0x7F) << 7) | (long)(hdr[9] & 0x7F);
        if (tsize > 0) {
            if (tsize > 1024 * 1024) tsize = 1024 * 1024;
            u8* buf = (u8*)malloc((size_t)tsize);
            if (buf) {
                fseek(f, 10, SEEK_SET);
                size_t got = fread(buf, 1, (size_t)tsize, f);
                size_t pos = 0;
                while (pos + 10 <= got) {
                    if (buf[pos] == 0) break;
                    char id[5] = { (char)buf[pos], (char)buf[pos + 1], (char)buf[pos + 2], (char)buf[pos + 3], 0 };
                    long fsz;
                    if (ver >= 4) fsz = ((long)(buf[pos + 4] & 0x7F) << 21) | ((long)(buf[pos + 5] & 0x7F) << 14) |
                                        ((long)(buf[pos + 6] & 0x7F) << 7) | (long)(buf[pos + 7] & 0x7F);
                    else fsz = ((long)buf[pos + 4] << 24) | ((long)buf[pos + 5] << 16) |
                               ((long)buf[pos + 6] << 8) | (long)buf[pos + 7];
                    if (fsz <= 0) break;
                    size_t payload = pos + 10;
                    char* dst = NULL;
                    if (strcmp(id, "TIT2") == 0) dst = tag_title;
                    else if (strcmp(id, "TPE1") == 0) dst = tag_artist;
                    else if (strcmp(id, "TALB") == 0) dst = tag_album;
                    if (dst && dst[0] == 0 && payload < got) {
                        size_t avail = got - payload;
                        size_t use = (size_t)fsz < avail ? (size_t)fsz : avail;
                        if (use >= 2) tag_convert(buf + payload + 1, use - 1, buf[payload], dst, 256);
                    }
                    if (payload + (size_t)fsz >= got) break;
                    pos += 10 + (size_t)fsz;
                }
                free(buf);
            }
        }
        fseek(f, 0, SEEK_SET);
        return;
    }
    // ID3v1: 末尾128バイト
    if (fseek(f, -128, SEEK_END) == 0) {
        u8 v1[128];
        if (fread(v1, 1, 128, f) == 128 && v1[0] == 'T' && v1[1] == 'A' && v1[2] == 'G') {
            tag_convert(v1 + 3, 30, 0, tag_title, sizeof(tag_title));
            tag_convert(v1 + 33, 30, 0, tag_artist, sizeof(tag_artist));
            tag_convert(v1 + 63, 30, 0, tag_album, sizeof(tag_album));
            tag_trim_spaces(tag_title);
            tag_trim_spaces(tag_artist);
            tag_trim_spaces(tag_album);
        }
    }
    fseek(f, 0, SEEK_SET);
}

bool load_mp3(const char* filename) {
    if (!filename) return false;
    stop_midi();

    char path[512];
    size_t dir_len = strlen(current_dir_path);
    size_t file_len = strlen(filename);
    bool needs_slash = dir_len > 0 && current_dir_path[dir_len - 1] != '/';
    if (dir_len + (needs_slash ? 1u : 0u) + file_len + 1u > sizeof(path)) return false;
    memcpy(path, current_dir_path, dir_len);
    size_t path_pos = dir_len;
    if (needs_slash) path[path_pos++] = '/';
    memcpy(path + path_pos, filename, file_len + 1u);

    FILE* f = fopen(path, "rb");
    if (!f) return false;

    // マジックバイト判定: ID3 か MPEG同期(0xFF 0xEx) のみ許可。ftyp(M4A等)は弾く
    unsigned char magic[8];
    size_t mlen = fread(magic, 1, sizeof(magic), f);
    bool looks_mp3 = false;
    if (mlen >= 3 && magic[0] == 'I' && magic[1] == 'D' && magic[2] == '3') looks_mp3 = true;
    if (mlen >= 2 && magic[0] == 0xFF && (magic[1] & 0xE0) == 0xE0) looks_mp3 = true;
    if (mlen >= 8 && memcmp(magic + 4, "ftyp", 4) == 0) looks_mp3 = false;
    if (!looks_mp3) {
        fclose(f);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize <= 0) {
        fclose(f);
        return false;
    }

    parse_id3_tags(f);
    mp3_play_file = f;
    mp3_file_size = fsize;
    mp3_bitrate_kbps = 0;
    mp3_inbuf_len = 0;
    mp3_inbuf_pos = 0;
    mp3_pcm_frames = 0;
    mp3_pcm_pos = 0;
    mp3_decoded_frames = 0;
    mp3dec_init(&mp3_dec);

    // 先頭フレームで形式を確定させる（hz>0 && channels が 1/2 のときだけ採用）
    int first = mp3_decode_next();
    if (first <= 0 || mp3_play_sample_rate == 0 ||
        (mp3_play_channels != 1 && mp3_play_channels != 2)) {
        fclose(f);
        mp3_play_file = NULL;
        return false;
    }

    mp3_playback = true;
    mp3_playback_finished = false;
    current_time_sec = 0.0;
    total_time_sec = mp3_bitrate_kbps > 0
        ? (double)fsize * 8.0 / ((double)mp3_bitrate_kbps * 1000.0)
        : 0.0;
    playing = true;
    paused = false;
    show_keyboard = false;
    if (!is_view_mode_available(top_screen_mode)) top_screen_mode = 0;
    app_state = STATE_PLAYING;
    ndspChnSetRate(0, mp3_play_sample_rate);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    return true;
}

void fill_mp3_playback_buffer(s16* buf, int samples) {
    if (!mp3_play_file || !mp3_playback || paused) {
        memset(buf, 0, samples * 2 * sizeof(s16));
        for (int c = 0; c < 16; c++) channel_peak[c] *= 0.85f;
        return;
    }

    int frames_done = 0;
    float gain = global_master_volume * (1.0f / 100.0f);
    while (frames_done < samples) {
        if (mp3_pcm_pos >= mp3_pcm_frames) {
            int n = mp3_decode_next();
            if (n <= 0 && follow_active()) {
                // DL追尾中: データ待ち（アンダーラン）。終了にせず無音でやり過ごす
                break;
            }
            if (n <= 0) {
                if (current_play_mode == PLAY_REPEAT) {
                    mp3_rewind();
                    n = mp3_decode_next();
                }
                if (n <= 0) {
                    mp3_playback_finished = true;
                    playing = false;
                    break;
                }
            }
        }
        int avail = mp3_pcm_frames - mp3_pcm_pos;
        int frames = samples - frames_done;
        if (frames > avail) frames = avail;
        if (mp3_play_channels == 2) {
            for (int j = 0; j < frames * 2; j++) {
                int v = (int)(mp3_pcm[mp3_pcm_pos * 2 + j] * gain);
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                buf[frames_done * 2 + j] = (s16)v;
            }
        } else {
            for (int j = 0; j < frames; j++) {
                int v = (int)(mp3_pcm[mp3_pcm_pos + j] * gain);
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                buf[(frames_done + j) * 2] = (s16)v;
                buf[(frames_done + j) * 2 + 1] = (s16)v;
            }
        }
        mp3_pcm_pos += frames;
        frames_done += frames;
        mp3_decoded_frames += (u64)frames;
        current_time_sec = mp3_play_sample_rate
            ? (double)mp3_decoded_frames / (double)mp3_play_sample_rate : 0.0;
    }
    if (frames_done < samples) {
        memset(buf + frames_done * 2, 0, (samples - frames_done) * 2 * sizeof(s16));
    }

    // WAVと同様にLRピークを生成（METER/STARS/CUBE用）
    int peak_l = 0;
    int peak_r = 0;
    for (int i = 0; i < samples; i++) {
        int l = buf[i * 2];
        int r = buf[i * 2 + 1];
        if (l < 0) l = -l;
        if (r < 0) r = -r;
        if (l > peak_l) peak_l = l;
        if (r > peak_r) peak_r = r;
    }
    channel_peak[0] = (peak_l / 32768.0f) * 0.1f;
    channel_peak[1] = (peak_r / 32768.0f) * 0.1f;
    for (int c = 2; c < 16; c++) channel_peak[c] *= 0.75f;
}

bool load_audio_file(const char* filename) {
    picker_open = false;
    wave_edit_open = false;
    audition_timer = 0;
    // OST LINK のDL先フォルダから読み込んだ曲だけ「リンク再生中」と印を付ける。
    // それ以外の読み込み（ブラウザのローカル曲）では印を消す。
    ostlink_playing = (strcmp(current_dir_path, "sdmc:/3ds/MIDIPlayer/ostlink") == 0);
    g_follow_dl = false;
    tag_title[0] = tag_artist[0] = tag_album[0] = 0;
    if (filename_ext_is(filename, ".wav")) return load_wav(filename);
    if (filename_ext_is(filename, ".mp3")) return load_mp3(filename);
    ndspChnSetRate(0, SAMPLE_RATE);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    return load_midi(filename);
}

void seek_current_audio(double target_sec) {
    if (mp3_playback && mp3_play_file) {
        if (target_sec < 0.0) target_sec = 0.0;
        if (total_time_sec > 0.0 && target_sec > total_time_sec) target_sec = total_time_sec;
        // 先頭からデコードしながら読み飛ばす簡易シーク
        mp3_rewind();
        u64 target_frames = (u64)(target_sec * (double)mp3_play_sample_rate);
        while (mp3_decoded_frames < target_frames) {
            if (mp3_pcm_pos >= mp3_pcm_frames) {
                if (mp3_decode_next() <= 0) break;
            }
            u64 remain = target_frames - mp3_decoded_frames;
            int avail = mp3_pcm_frames - mp3_pcm_pos;
            int consume = remain < (u64)avail ? (int)remain : avail;
            mp3_pcm_pos += consume;
            mp3_decoded_frames += (u64)consume;
        }
        current_time_sec = mp3_play_sample_rate
            ? (double)mp3_decoded_frames / (double)mp3_play_sample_rate : 0.0;
        mp3_playback_finished = false;
        playing = true;
        return;
    }
    if (!wav_playback || !wav_play_file) {
        seek_midi(target_sec);
        return;
    }
    if (target_sec < 0.0) target_sec = 0.0;
    if (target_sec > total_time_sec) target_sec = total_time_sec;
    u32 frame_bytes = wav_play_channels * sizeof(s16);
    u64 target_frame = (u64)(target_sec * wav_play_sample_rate);
    u64 byte_pos = target_frame * frame_bytes;
    if (byte_pos > wav_play_data_size) byte_pos = wav_play_data_size;
    byte_pos -= byte_pos % frame_bytes;
    if (fseek(wav_play_file, wav_play_data_offset + (long)byte_pos, SEEK_SET) == 0) {
        wav_play_data_position = (u32)byte_pos;
        wav_stage_reset();
        current_time_sec = (double)byte_pos / (wav_play_sample_rate * frame_bytes);
        wav_playback_finished = false;
        playing = true;
    }
}

void fill_wav_playback_buffer(s16* buf, int samples) {
    if (!wav_play_file || !wav_playback || paused) {
        memset(buf, 0, samples * 2 * sizeof(s16));
        for (int c = 0; c < 16; c++) channel_peak[c] *= 0.85f;
        return;
    }

    int frames_done = 0;
    float gain = global_master_volume * (1.0f / 100.0f);
    while (frames_done < samples) {
        u32 frame_bytes = wav_play_channels * sizeof(s16);
        u32 remaining_bytes = wav_play_data_size - wav_play_data_position;
        int available_frames = remaining_bytes / frame_bytes;
        if (available_frames <= 0) {
            if (current_play_mode == PLAY_REPEAT) {
                fseek(wav_play_file, wav_play_data_offset, SEEK_SET);
                wav_play_data_position = 0;
                wav_stage_reset();
                current_time_sec = 0.0;
                continue;
            }
            wav_playback_finished = true;
            playing = false;
            break;
        }

        int frames = samples - frames_done;
        if (frames > available_frames) frames = available_frames;
        // 先読みステージから供給する（空のときだけ64KB読み直す）
        if (wav_stage_pos >= wav_stage_len) wav_stage_refill();
        u32 staged_bytes = wav_stage_len - wav_stage_pos;
        if (staged_bytes == 0) {
            if (follow_active() && wav_file_read_position < wav_play_data_size) {
                // DL追尾中: データ待ち（アンダーラン）。終了にしない
                break;
            }
            wav_playback_finished = true;
            playing = false;
            break;
        }
        int staged_frames = (int)(staged_bytes / frame_bytes);
        if (frames > staged_frames) frames = staged_frames;
        if (frames <= 0) break; // 端数バイトのみ（壊れたWAV）
        const s16* src = (const s16*)(wav_stage + wav_stage_pos);
        if (wav_play_channels == 2) {
            for (int j = 0; j < frames * 2; j++) {
                int v = (int)(src[j] * gain);
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                buf[frames_done * 2 + j] = (s16)v;
            }
        } else {
            for (int j = 0; j < frames; j++) {
                int v = (int)(src[j] * gain);
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                buf[(frames_done + j) * 2] = (s16)v;
                buf[(frames_done + j) * 2 + 1] = (s16)v;
            }
        }
        u32 used_bytes = (u32)frames * frame_bytes;
        wav_stage_pos += used_bytes;
        wav_play_data_position += used_bytes;
        frames_done += frames;
        current_time_sec = (double)wav_play_data_position / (wav_play_sample_rate * frame_bytes);
    }
    if (frames_done < samples) {
        memset(buf + frames_done * 2, 0, (samples - frames_done) * 2 * sizeof(s16));
    }

    // WAVでもMETER/STARS/CUBEが音量へ反応するようLRピークを生成する。
    int peak_l = 0;
    int peak_r = 0;
    for (int i = 0; i < samples; i++) {
        int l = buf[i * 2];
        int r = buf[i * 2 + 1];
        if (l < 0) l = -l;
        if (r < 0) r = -r;
        if (l > peak_l) peak_l = l;
        if (r > peak_r) peak_r = r;
    }
    channel_peak[0] = (peak_l / 32768.0f) * 0.1f;
    channel_peak[1] = (peak_r / 32768.0f) * 0.1f;
    for (int c = 2; c < 16; c++) channel_peak[c] *= 0.75f;
}

void fill_audio_buffer(s16* buf, int samples) {
    if (mp3_playback) {
        fill_mp3_playback_buffer(buf, samples);
        return;
    }
    if (wav_playback) {
        fill_wav_playback_buffer(buf, samples);
        return;
    }
    if (!playing && !paused) {
        memset(buf, 0, samples * 2 * sizeof(s16));
        return;
    }

    // チャンネル設定は1バッファ中ほぼ不変なので、発音×サンプルごとの
    // 除算・分岐を避けるため先に展開しておく。
    float cached_volume[16];
    float cached_pan_l[16];
    float cached_pan_r[16];
    float cached_cutoff[16];
    float cached_mod_depth[16];
    bool cached_muted[16];
    bool any_solo = false;

    for (int c = 0; c < 16; c++) {
        channel_peak[c] *= 0.85f;
        if (channel_solo[c]) any_solo = true;
    }
    for (int c = 0; c < 16; c++) {
        cached_volume[c] = channel_volume_cc[c] * (1.0f / 127.0f);
        cached_pan_r[c] = channel_pan_cc[c] * (1.0f / 127.0f);
        cached_pan_l[c] = 1.0f - cached_pan_r[c];
        cached_cutoff[c] = channel_cutoff[c] * (1.0f / 127.0f);
        cached_mod_depth[c] = channel_modulation[c] * (0.02888f / 127.0f);
        cached_muted[c] = any_solo ? !channel_solo[c] : channel_mute[c];
    }

    float cached_track_volume[MAX_TRACKS];
    float cached_track_pan_l[MAX_TRACKS];
    float cached_track_pan_r[MAX_TRACKS];
    bool cached_track_muted[MAX_TRACKS];
    bool any_track_solo = false;
    for (int t = 0; t < num_tracks; t++) {
        if (track_solo[t]) any_track_solo = true;
    }
    for (int t = 0; t < num_tracks; t++) {
        cached_track_volume[t] = track_volume[t] * (1.0f / 127.0f);
        cached_track_pan_r[t] = track_pan[t] * (1.0f / 127.0f);
        cached_track_pan_l[t] = 1.0f - cached_track_pan_r[t];
        cached_track_muted[t] = any_track_solo ? !track_solo[t] : track_mute[t];
    }

    const float master_gain = global_master_volume * (1.0f / 100.0f);
    const float time_per_sample = global_tempo_scale * (1.0f / SAMPLE_RATE);
    const float lfo_step = 6.0f / SAMPLE_RATE;

    // アクティブな発音だけを処理し、発音ごとの固定値はバッファ単位で���開する。
    int render_voice_indices[MAX_OSC];
    int render_voice_count = 0;
    float render_base_gain[MAX_OSC];
    float render_pan_l[MAX_OSC];
    float render_pan_r[MAX_OSC];
    float render_cutoff[MAX_OSC];
    float render_mod_depth[MAX_OSC];
    bool render_muted[MAX_OSC];
    bool render_voice_cache_dirty = true;

#define REFRESH_RENDER_VOICES() do { \
        render_voice_count = 0; \
        for (int rv = 0; rv < MAX_OSC; rv++) { \
            if (!oscs[rv].active) continue; \
            int rv_ch = oscs[rv].channel; \
            int rv_track = oscs[rv].track; \
            float rv_user_gain = 1.0f; \
            float rv_pan_l = cached_pan_l[rv_ch]; \
            float rv_pan_r = cached_pan_r[rv_ch]; \
            bool rv_muted = cached_muted[rv_ch]; \
            if (rv_track >= 0 && rv_track < num_tracks) { \
                rv_user_gain = cached_track_volume[rv_track]; \
                rv_pan_l = cached_track_pan_l[rv_track]; \
                rv_pan_r = cached_track_pan_r[rv_track]; \
                rv_muted = cached_track_muted[rv_track]; \
            } \
            float rv_base_vol = (oscs[rv].waveform == WAVE_NOISE || oscs[rv].waveform == WAVE_FADE_NOISE || oscs[rv].waveform == WAVE_CHIP_NOISE || oscs[rv].waveform == WAVE_LO_NOISE) ? 0.064f : 0.160f; \
            render_voice_indices[render_voice_count++] = rv; \
            render_base_gain[rv] = rv_base_vol * oscs[rv].velocity * cached_volume[rv_ch] * rv_user_gain; \
            render_pan_l[rv] = rv_pan_l; \
            render_pan_r[rv] = rv_pan_r; \
            render_cutoff[rv] = cached_cutoff[rv_ch]; \
            render_mod_depth[rv] = cached_mod_depth[rv_ch]; \
            render_muted[rv] = rv_muted; \
        } \
        render_voice_cache_dirty = false; \
    } while (0)

    REFRESH_RENDER_VOICES();

    for (int i = 0; i < samples; i++) {
        float mix_L = 0.0f;
        float mix_R = 0.0f;

        // 一時停止中でない場合のみMIDI解析とオシレータ合成を進める
        if (!paused && playing) {
            // イベントのないサンプルではトラック配列を走査しない。
            if (!midi_tracks_finished && current_tick >= next_midi_event_tick) {
                for (int t = 0; t < num_tracks; t++) {
                    if (tracks[t].finished) continue;

                    while (current_tick >= tracks[t].next_tick && !tracks[t].finished) {
                    u8 status = *(tracks[t].ptr);
                    if (status & 0x80) { tracks[t].last_status = status; tracks[t].ptr++; } 
                    else { status = tracks[t].last_status; }

                    u8 type = status & 0xF0;
                    u8 ch = status & 0x0F;
                    if (type >= 0x80 && type <= 0xE0) track_last_channel[t] = ch;

                    if (type == 0x90) { 
                        u8 note = *tracks[t].ptr++;
                        u8 vel = *tracks[t].ptr++;
                        note_on(t, ch, note, vel);
                    } else if (type == 0x80) { 
                        u8 note = *tracks[t].ptr++;
                        tracks[t].ptr++; 
                        note_off(t, ch, note);
                    } else if (type == 0xC0) { 
                        u8 prog = *tracks[t].ptr++;
                        channel_program[ch] = prog;
                    } else if (type == 0xD0) { tracks[t].ptr++; } 
                    else if (type == 0xB0) { 
                        u8 cc_num = *tracks[t].ptr++;
                        u8 cc_val = *tracks[t].ptr++;
                        if (cc_num == 0) channel_bank[ch] = cc_val;
                        if (cc_num == 7) {
                            channel_volume_cc[ch] = cc_val;
                            cached_volume[ch] = cc_val * (1.0f / 127.0f);
                        }
                        if (cc_num == 10) {
                            channel_pan_cc[ch] = cc_val;
                            cached_pan_r[ch] = cc_val * (1.0f / 127.0f);
                            cached_pan_l[ch] = 1.0f - cached_pan_r[ch];
                        }
                        if (cc_num == 1) {
                            channel_modulation[ch] = cc_val;
                            cached_mod_depth[ch] = cc_val * (0.02888f / 127.0f);
                        }
                        if (cc_num == 74) {
                            channel_cutoff[ch] = cc_val;
                            cached_cutoff[ch] = cc_val * (1.0f / 127.0f);
                        }
                    } else if (type == 0xE0) { 
                        u8 lsb = *tracks[t].ptr++;
                        u8 msb = *tracks[t].ptr++;
                        int bend = (msb << 7) | lsb;
                        channel_pitchbend[ch] = powf(2.0f, (bend - 8192) / 8192.0f * 2.0f / 12.0f);
                        update_all_oscs_freq();
                    } else if (type == 0xA0) { tracks[t].ptr += 2; } 
                    else if (status == 0xFF) { 
                        u8 meta_type = *tracks[t].ptr++;
                        u32 len = read_var_len(&(tracks[t].ptr), tracks[t].end);
                        if (meta_type == 0x51 && len == 3) {
                            u32 tempo = (tracks[t].ptr[0] << 16) | (tracks[t].ptr[1] << 8) | tracks[t].ptr[2];
                            set_tempo(tempo);
                        } else if (meta_type == 0x2F) { tracks[t].finished = true; }
                        tracks[t].ptr += len;
                    } else if (status == 0xF0 || status == 0xF7) { 
                        u32 len = read_var_len(&(tracks[t].ptr), tracks[t].end);
                        tracks[t].ptr += len;
                    }

                        if (!tracks[t].finished && tracks[t].ptr < tracks[t].end) {
                            tracks[t].next_tick += read_var_len(&(tracks[t].ptr), tracks[t].end);
                        } else { tracks[t].finished = true; }
                    }
                }
                refresh_next_midi_event_tick();
                // Note/CCイベントで発音やチャンネル値が変わった可能性がある。
                render_voice_cache_dirty = true;
            }

            // MIDIの終端に到達したか、無音が続いて指定時間(トータルタイム+余韻2秒)を過ぎたら終了
            if (midi_tracks_finished || (total_time_sec > 0.0 && current_time_sec >= total_time_sec + 2.0)) {
                if (wav_exporting) {
                    playing = false;
                    wav_export_reached_end = true;
                    memset(&buf[i*2], 0, (samples - i) * 2 * sizeof(s16));
                    break;
                }
                if (!ptmu_available) {
                    virtual_play_coins++;
                    save_config();
                }
                playing = false;
                memset(&buf[i*2], 0, (samples - i) * 2 * sizeof(s16));
                if (current_play_mode == PLAY_NORMAL) request_completion_notification();

                if (ostlink_playing) {
                    // リンクの曲は1曲で止めてリンク画面へ戻る。
                    // ブラウザの一覧（sdmcのローカル曲）を勝手に続けて再生しない。
                    app_state = STATE_OSTLINK;
                    needs_draw = true;
                } else if (current_play_mode == PLAY_REPEAT) {
                    if (!filtered_file_list[selected_file].is_dir) {
                        load_audio_file(filtered_file_list[selected_file].name);
                    }
                    needs_draw = true;
                } else if (current_play_mode == PLAY_RANDOM && filtered_file_count > 0) {
                    int attempts = 0;
                    do {
                        selected_file = rand() % filtered_file_count;
                        attempts++;
                    } while (filtered_file_list[selected_file].is_dir && attempts < 100);
                    if (!filtered_file_list[selected_file].is_dir) {
                        load_audio_file(filtered_file_list[selected_file].name);
                    }
                    needs_draw = true;
                } else if (filtered_file_count > 0) {
                    selected_file++;
                    while (selected_file < filtered_file_count && filtered_file_list[selected_file].is_dir) {
                        selected_file++;
                    }
                    if (selected_file < filtered_file_count) {
                        load_audio_file(filtered_file_list[selected_file].name);
                        needs_draw = true;
                    } else { 
                        selected_file = 0; app_state = STATE_BROWSER; needs_draw = true; 
                    }
                }
                break;
            }

            if (render_voice_cache_dirty) REFRESH_RENDER_VOICES();
            for(int rv = 0; rv < render_voice_count; rv++) {
                int o = render_voice_indices[rv];
                if(oscs[o].active) {
                    const int osc_ch = oscs[o].channel;
                    switch(oscs[o].env_state) {
                        case ENV_IDLE: break;
                        case ENV_ATTACK:
                            oscs[o].env_val += oscs[o].attack_rate;
                            if(oscs[o].env_val >= 1.0f) { oscs[o].env_val = 1.0f; oscs[o].env_state = ENV_DECAY; }
                            break;
                        case ENV_DECAY:
                            oscs[o].env_val -= oscs[o].decay_rate;
                            if(oscs[o].env_val <= oscs[o].sustain_level) { oscs[o].env_val = oscs[o].sustain_level; oscs[o].env_state = ENV_SUSTAIN; }
                            break;
                        case ENV_SUSTAIN: break;
                        case ENV_RELEASE:
                            oscs[o].env_val -= oscs[o].release_rate;
                            if(oscs[o].env_val <= 0.0f) {
                                oscs[o].env_val = 0.0f;
                                oscs[o].env_state = ENV_IDLE;
                                oscs[o].active = false;
                                render_voice_cache_dirty = true;
                            }
                            break;
                        default: break;
                    }
                    
                    if(!oscs[o].active) continue;

                    float sample = 0.0f;
                    if (oscs[o].drum_voice != DRUM_NONE) {
                        float noise = fast_noise();
                        float hp = 0.88f * (oscs[o].drum_hp_out + noise - oscs[o].drum_hp_in);
                        oscs[o].drum_hp_in = noise;
                        oscs[o].drum_hp_out = hp;
                        int p1 = ((int)(oscs[o].phase * LUT_SIZE)) & LUT_MASK;
                        int p2 = ((int)(oscs[o].drum_phase2 * LUT_SIZE)) & LUT_MASK;
                        if (oscs[o].drum_voice == DRUM_KICK) {
                            float click = (oscs[o].drum_age < 0.012f) ? noise * (1.0f - oscs[o].drum_age / 0.012f) * 0.28f : 0.0f;
                            sample = sine_lut[p1] * 0.82f + sine_lut[p2] * 0.18f + click;
                            float target = 48.0f / SAMPLE_RATE;
                            oscs[o].phase_inc += (target - oscs[o].phase_inc) * 0.0012f;
                        } else if (oscs[o].drum_voice == DRUM_SNARE) {
                            sample = hp * 0.72f + sine_lut[p2] * 0.28f;
                        } else if (oscs[o].drum_voice == DRUM_CLAP) {
                            int burst = ((int)(oscs[o].drum_age * 1000.0f) / 18) & 1;
                            sample = burst ? hp * 0.9f : hp * 0.25f;
                        } else if (oscs[o].drum_voice == DRUM_HAT) {
                            float metal = ((oscs[o].phase < 0.5f) ? 1.0f : -1.0f) * ((oscs[o].drum_phase2 < 0.5f) ? 1.0f : -1.0f);
                            sample = hp * 0.72f + metal * 0.28f;
                        } else if (oscs[o].drum_voice == DRUM_TOM) {
                            sample = sine_lut[p1] * 0.82f + sine_lut[p2] * 0.18f;
                            oscs[o].phase_inc *= 0.99997f;
                        } else if (oscs[o].drum_voice == DRUM_CYMBAL) {
                            float metal = ((oscs[o].phase < 0.5f) ? 1.0f : -1.0f) + ((oscs[o].drum_phase2 < 0.5f) ? 1.0f : -1.0f);
                            sample = hp * 0.65f + metal * 0.18f;
                        }
                        oscs[o].drum_phase2 += oscs[o].drum_phase2_inc;
                        if (oscs[o].drum_phase2 >= 1.0f) oscs[o].drum_phase2 -= 1.0f;
                        oscs[o].drum_age += 1.0f / SAMPLE_RATE;
                    } else switch (oscs[o].waveform) {
                        case WAVE_SQUARE_12: sample = oscs[o].phase < 0.125f ? 1.0f : -1.0f; break;
                        case WAVE_SQUARE_25: sample = oscs[o].phase < 0.25f ? 1.0f : -1.0f; break;
                        case WAVE_SQUARE_50: sample = oscs[o].phase < 0.5f ? 1.0f : -1.0f; break;
                        case WAVE_TRIANGLE: 
                            {
                                float p = oscs[o].phase - 0.5f;
                                if (p < 0.0f) p = -p;
                                sample = 4.0f * p - 1.0f; 
                            }
                            break;
                        case WAVE_SAWTOOTH: sample = oscs[o].phase * 2.0f - 1.0f; break;
                        case WAVE_NOISE: 
                        case WAVE_FADE_NOISE: 
                            sample = fast_noise(); break;
                        case WAVE_SINE: 
                            sample = sine_lut[(int)(oscs[o].phase * LUT_SIZE)]; break;
                        case WAVE_SQUARE_6: sample = oscs[o].phase < 0.0625f ? 1.0f : -1.0f; break;
                        case WAVE_SQUARE_37: sample = oscs[o].phase < 0.375f ? 1.0f : -1.0f; break;
                        case WAVE_STEP_SAW: {
                            float st = floorf(oscs[o].phase * 8.0f);
                            sample = st * 0.25f - 0.875f;
                        } break;
                        case WAVE_STEP_SINE: {
                            float sn = sine_lut[(int)(oscs[o].phase * LUT_SIZE)];
                            sample = floorf(sn * 2.0f + 0.5f) * 0.5f;
                        } break;
                        case WAVE_FAT_SQ: {
                            float mq = oscs[o].phase < 0.5f ? 1.0f : -1.0f;
                            float sq2 = oscs[o].sub_phase < 0.5f ? 1.0f : -1.0f;
                            sample = (mq + 0.7f * sq2) / 1.7f;
                        } break;
                        case WAVE_DBL_SAW: {
                            float s1 = oscs[o].phase * 2.0f - 1.0f;
                            float p2 = oscs[o].phase * 2.0f; if (p2 >= 1.0f) p2 -= 1.0f;
                            sample = (s1 + 0.6f * (p2 * 2.0f - 1.0f)) / 1.6f;
                        } break;
                        case WAVE_CHIP_NOISE:
                            chip_tbl_init();
                            sample = chip_tbl[(int)(oscs[o].phase * 64.0f) & 63]; break;
                        case WAVE_LO_NOISE:
                            if (oscs[o].noise_timer > 0) oscs[o].noise_timer--;
                            if (oscs[o].noise_timer <= 0) { oscs[o].noise_held = fast_noise(); oscs[o].noise_timer = 24; }
                            sample = oscs[o].noise_held; break;
                        case WAVE_USER: {
                            int ui = (int)(oscs[o].phase * 32.0f);
                            if (ui > 31) ui = 31;
                            if (ui < 0) ui = 0;
                            sample = user_wave[ui] * 0.125f;
                        } break;
                        case WAVE_SQUARE_3: sample = oscs[o].phase < 0.03125f ? 1.0f : -1.0f; break;
                        case WAVE_SQUARE_9: sample = oscs[o].phase < 0.09375f ? 1.0f : -1.0f; break;
                        case WAVE_SQUARE_18: sample = oscs[o].phase < 0.1875f ? 1.0f : -1.0f; break;
                        case WAVE_SQUARE_31: sample = oscs[o].phase < 0.3125f ? 1.0f : -1.0f; break;
                        case WAVE_SQUARE_43: sample = oscs[o].phase < 0.4375f ? 1.0f : -1.0f; break;
                        case WAVE_SUB_SQ: sample = oscs[o].sub_phase < 0.5f ? 1.0f : -1.0f; break;
                        case WAVE_SQ_STACK: {
                            float a = oscs[o].phase < 0.5f ? 1.0f : -1.0f;
                            float q2 = oscs[o].phase * 2.0f; if (q2 >= 1.0f) q2 -= 1.0f;
                            float b = q2 < 0.5f ? 1.0f : -1.0f;
                            float q4 = q2 * 2.0f; if (q4 >= 1.0f) q4 -= 1.0f;
                            float c = q4 < 0.5f ? 1.0f : -1.0f;
                            sample = (a + 0.6f * b + 0.35f * c) / 1.95f;
                        } break;
                        case WAVE_TWIN_SQ: {
                            float d = (oscs[o].cycle_count % 2 == 0) ? 0.125f : 0.5f;
                            sample = oscs[o].phase < d ? 1.0f : -1.0f;
                        } break;
                        case WAVE_TRPL_SAW: {
                            float s1 = oscs[o].phase * 2.0f - 1.0f;
                            float q2 = oscs[o].phase * 2.0f; if (q2 >= 1.0f) q2 -= 1.0f;
                            float q4 = q2 * 2.0f; if (q4 >= 1.0f) q4 -= 1.0f;
                            sample = (s1 + 0.6f * (q2 * 2.0f - 1.0f) + 0.35f * (q4 * 2.0f - 1.0f)) / 1.95f;
                        } break;
                        case WAVE_QUAD_SAW: {
                            float s1 = oscs[o].phase * 2.0f - 1.0f;
                            float q2 = oscs[o].phase * 2.0f; if (q2 >= 1.0f) q2 -= 1.0f;
                            float q4 = q2 * 2.0f; if (q4 >= 1.0f) q4 -= 1.0f;
                            float q8 = q4 * 2.0f; if (q8 >= 1.0f) q8 -= 1.0f;
                            sample = (s1 + 0.6f * (q2 * 2.0f - 1.0f) + 0.35f * (q4 * 2.0f - 1.0f) + 0.2f * (q8 * 2.0f - 1.0f)) / 2.15f;
                        } break;
                        case WAVE_SAW_FIFTH: {
                            float s1 = oscs[o].phase * 2.0f - 1.0f;
                            float q = oscs[o].phase * 1.5f; if (q >= 1.0f) q -= 1.0f;
                            sample = (s1 + 0.6f * (q * 2.0f - 1.0f)) / 1.6f;
                        } break;
                        case WAVE_SAW_SUB: {
                            float s1 = oscs[o].phase * 2.0f - 1.0f;
                            float tp = oscs[o].sub_phase - 0.5f; if (tp < 0.0f) tp = -tp;
                            sample = (s1 + 0.7f * (4.0f * tp - 1.0f)) / 1.7f;
                        } break;
                        case WAVE_SAW_SIN: {
                            float s1 = oscs[o].phase * 2.0f - 1.0f;
                            sample = (s1 + 0.8f * sine_lut[(int)(oscs[o].phase * LUT_SIZE) & LUT_MASK]) / 1.8f;
                        } break;
                        case WAVE_SAW_CHOP: {
                            float q2 = oscs[o].phase * 2.0f;
                            sample = (q2 - floorf(q2)) < 0.5f ? (oscs[o].phase * 2.0f - 1.0f) : 0.0f;
                        } break;
                        case WAVE_STEP_SAW3: {
                            float st = floorf(oscs[o].phase * 3.0f);
                            sample = st * (2.0f / 3.0f) - (2.0f / 3.0f);
                        } break;
                        case WAVE_STEP_SAW4: {
                            float st = floorf(oscs[o].phase * 4.0f);
                            sample = st * 0.5f - 0.75f;
                        } break;
                        case WAVE_STEP_TRI: {
                            float tp = oscs[o].phase - 0.5f; if (tp < 0.0f) tp = -tp;
                            float tv = 4.0f * tp - 1.0f;
                            sample = floorf(tv * 4.0f + 0.5f) * 0.25f;
                        } break;
                        case WAVE_HALF_TRI: {
                            float tp = oscs[o].phase - 0.5f; if (tp < 0.0f) tp = -tp;
                            sample = fabsf(4.0f * tp - 1.0f);
                        } break;
                        case WAVE_TRI_OCT: {
                            float tp = oscs[o].phase - 0.5f; if (tp < 0.0f) tp = -tp;
                            float tv = 4.0f * tp - 1.0f;
                            float q2 = oscs[o].phase * 2.0f; if (q2 >= 1.0f) q2 -= 1.0f;
                            float tp2 = q2 - 0.5f; if (tp2 < 0.0f) tp2 = -tp2;
                            sample = (tv + 0.5f * (4.0f * tp2 - 1.0f)) / 1.5f;
                        } break;
                        case WAVE_TRI_SUB: {
                            float tp = oscs[o].phase - 0.5f; if (tp < 0.0f) tp = -tp;
                            float tv = 4.0f * tp - 1.0f;
                            sample = (tv + 0.7f * sine_lut[(int)(oscs[o].sub_phase * LUT_SIZE) & LUT_MASK]) / 1.7f;
                        } break;
                        case WAVE_STEP_SINE8: {
                            float sn = sine_lut[(int)(oscs[o].phase * LUT_SIZE) & LUT_MASK];
                            sample = floorf(sn * 4.0f + 0.5f) * 0.25f;
                        } break;
                        case WAVE_HALF_SINE:
                            sample = fabsf(sine_lut[(int)(oscs[o].phase * LUT_SIZE) & LUT_MASK]); break;
                        case WAVE_SINE_OCT: {
                            float sn = sine_lut[(int)(oscs[o].phase * LUT_SIZE) & LUT_MASK];
                            float q2 = oscs[o].phase * 2.0f; if (q2 >= 1.0f) q2 -= 1.0f;
                            sample = (sn + 0.5f * sine_lut[(int)(q2 * LUT_SIZE) & LUT_MASK]) / 1.5f;
                        } break;
                        case WAVE_SINE_3RD: {
                            float sn = sine_lut[(int)(oscs[o].phase * LUT_SIZE) & LUT_MASK];
                            float q3 = oscs[o].phase * 3.0f; q3 -= floorf(q3);
                            sample = (sn + 0.4f * sine_lut[(int)(q3 * LUT_SIZE) & LUT_MASK]) / 1.4f;
                        } break;
                        case WAVE_SINE_5TH: {
                            float sn = sine_lut[(int)(oscs[o].phase * LUT_SIZE) & LUT_MASK];
                            float q5 = oscs[o].phase * 5.0f; q5 -= floorf(q5);
                            sample = (sn + 0.35f * sine_lut[(int)(q5 * LUT_SIZE) & LUT_MASK]) / 1.35f;
                        } break;
                        case WAVE_SIN_SQ: {
                            float sn = sine_lut[(int)(oscs[o].phase * LUT_SIZE) & LUT_MASK];
                            sample = (sn + 0.7f * (oscs[o].phase < 0.5f ? 1.0f : -1.0f)) / 1.7f;
                        } break;
                        case WAVE_CLIP_SINE: {
                            float sn = sine_lut[(int)(oscs[o].phase * LUT_SIZE) & LUT_MASK] * 1.8f;
                            if (sn > 0.8f) sn = 0.8f;
                            if (sn < -0.8f) sn = -0.8f;
                            sample = sn * 1.25f;
                        } break;
                        case WAVE_SINE_PLS:
                            sample = oscs[o].phase < 0.5f ? sine_lut[(int)(oscs[o].phase * LUT_SIZE) & LUT_MASK] : 0.0f; break;
                        case WAVE_HI_NOISE:
                            if (oscs[o].noise_timer > 0) oscs[o].noise_timer--;
                            if (oscs[o].noise_timer <= 0) { oscs[o].noise_held = fast_noise(); oscs[o].noise_timer = 4; }
                            sample = oscs[o].noise_held; break;
                        case WAVE_METAL_NOISE:
                            metal_tbl_init();
                            sample = metal_tbl[(int)(oscs[o].phase * 16.0f) & 15]; break;
                        case WAVE_METAL32:
                            metal_tbl_init();
                            sample = metal32_tbl[(int)(oscs[o].phase * 32.0f) & 31]; break;
                        case WAVE_PINK_NOISE:
                            if (oscs[o].noise_timer > 0) oscs[o].noise_timer--;
                            if (oscs[o].noise_timer <= 0) { oscs[o].noise_held = fast_noise(); oscs[o].noise_timer = 16; }
                            oscs[o].pink_state += 0.08f * (oscs[o].noise_held - oscs[o].pink_state);
                            sample = oscs[o].pink_state * 1.6f; break;
                        case WAVE_1BIT_NOISE:
                            if (oscs[o].noise_timer > 0) oscs[o].noise_timer--;
                            if (oscs[o].noise_timer <= 0) { oscs[o].noise_held = fast_noise() >= 0.0f ? 0.8f : -0.8f; oscs[o].noise_timer = 2; }
                            sample = oscs[o].noise_held; break;
                        case WAVE_CRACKLE:
                            if (oscs[o].noise_timer > 0) oscs[o].noise_timer--;
                            if (oscs[o].noise_timer <= 0) {
                                oscs[o].noise_held = fast_noise();
                                oscs[o].noise_timer = 200 + (int)(fabsf(fast_noise()) * 2500.0f);
                            } else {
                                oscs[o].noise_held *= 0.80f;
                            }
                            sample = oscs[o].noise_held; break;
                        case WAVE_GATE_NOISE: {
                            float gp = oscs[o].phase * 8.0f;
                            sample = (gp - floorf(gp)) < 0.5f ? fast_noise() : 0.0f;
                        } break;
                        case WAVE_FM_BELL: {
                            float mp = oscs[o].phase * 3.5f; mp -= floorf(mp);
                            float mod = sine_lut[(int)(mp * LUT_SIZE) & LUT_MASK];
                            float cp = oscs[o].phase + 0.14f * mod; if (cp >= 1.0f) cp -= 1.0f;
                            sample = sine_lut[(int)(cp * LUT_SIZE) & LUT_MASK];
                        } break;
                        case WAVE_FM_BELL2: {
                            float mp = oscs[o].phase * 5.4f; mp -= floorf(mp);
                            float mod = sine_lut[(int)(mp * LUT_SIZE) & LUT_MASK];
                            float cp = oscs[o].phase + 0.12f * mod; if (cp >= 1.0f) cp -= 1.0f;
                            sample = sine_lut[(int)(cp * LUT_SIZE) & LUT_MASK];
                        } break;
                        case WAVE_FM_EPIANO: {
                            float mp = oscs[o].phase * 1.0f; mp -= floorf(mp);
                            float mod = sine_lut[(int)(mp * LUT_SIZE) & LUT_MASK];
                            float cp = oscs[o].phase + 0.10f * mod; if (cp >= 1.0f) cp -= 1.0f;
                            sample = sine_lut[(int)(cp * LUT_SIZE) & LUT_MASK];
                        } break;
                        case WAVE_FM_BASS: {
                            float mp = oscs[o].phase * 1.0f; mp -= floorf(mp);
                            float mod = sine_lut[(int)(mp * LUT_SIZE) & LUT_MASK];
                            float cp = oscs[o].phase + 0.24f * mod; if (cp >= 1.0f) cp -= 1.0f;
                            sample = sine_lut[(int)(cp * LUT_SIZE) & LUT_MASK];
                        } break;
                        case WAVE_FM_LEAD: {
                            float mp = oscs[o].phase * 1.5f; mp -= floorf(mp);
                            float mod = sine_lut[(int)(mp * LUT_SIZE) & LUT_MASK];
                            float cp = oscs[o].phase + 0.12f * mod; if (cp >= 1.0f) cp -= 1.0f;
                            sample = sine_lut[(int)(cp * LUT_SIZE) & LUT_MASK];
                        } break;
                        case WAVE_FM_GROWL: {
                            float mp = oscs[o].phase * 2.0f; mp -= floorf(mp);
                            float mod = sine_lut[(int)(mp * LUT_SIZE) & LUT_MASK];
                            float cp = oscs[o].phase + 0.30f * mod; if (cp >= 1.0f) cp -= 1.0f;
                            sample = sine_lut[(int)(cp * LUT_SIZE) & LUT_MASK];
                        } break;
                        case WAVE_FM_CLAR: {
                            float mp = oscs[o].phase * 3.0f; mp -= floorf(mp);
                            float mod = sine_lut[(int)(mp * LUT_SIZE) & LUT_MASK];
                            float cp = oscs[o].phase + 0.10f * mod; if (cp >= 1.0f) cp -= 1.0f;
                            sample = sine_lut[(int)(cp * LUT_SIZE) & LUT_MASK];
                        } break;
                        case WAVE_FM_PAD: {
                            float sn = sine_lut[(int)(oscs[o].phase * LUT_SIZE) & LUT_MASK];
                            float q2 = oscs[o].phase * 2.0f; if (q2 >= 1.0f) q2 -= 1.0f;
                            float cp2 = q2 + 0.08f * sn; if (cp2 >= 1.0f) cp2 -= 1.0f;
                            sample = (sn + 0.6f * sine_lut[(int)(cp2 * LUT_SIZE) & LUT_MASK]) / 1.6f;
                        } break;
                        case WAVE_PWM: {
                            int idx = ((oscs[o].cycle_count % 512) * LUT_SIZE / 512) & LUT_MASK;
                            float duty = 0.3f + 0.25f * sine_lut[idx];
                            sample = oscs[o].phase < duty ? 1.0f : -1.0f;
                        } break;
                        case WAVE_PWM_FAST: {
                            int idx = ((oscs[o].cycle_count % 48) * LUT_SIZE / 48) & LUT_MASK;
                            float duty = 0.3f + 0.25f * sine_lut[idx];
                            sample = oscs[o].phase < duty ? 1.0f : -1.0f;
                        } break;
                        case WAVE_RING: {
                            float sn = sine_lut[(int)(oscs[o].phase * LUT_SIZE) & LUT_MASK];
                            float q = oscs[o].phase * 2.5f; q -= floorf(q);
                            sample = sn * sine_lut[(int)(q * LUT_SIZE) & LUT_MASK] * 1.4f;
                        } break;
                        case WAVE_SYNC: {
                            float q = oscs[o].phase * 1.5f; if (q >= 1.0f) q -= 1.0f;
                            sample = q * 2.0f - 1.0f;
                        } break;
                        case WAVE_SYNC_SQ: {
                            float q = oscs[o].phase * 1.5f; if (q >= 1.0f) q -= 1.0f;
                            sample = q < 0.5f ? 1.0f : -1.0f;
                        } break;
                        case WAVE_XOR: {
                            float q = oscs[o].phase * 1.5f; if (q >= 1.0f) q -= 1.0f;
                            float a = oscs[o].phase < 0.5f ? 1.0f : -1.0f;
                            float b = q < 0.5f ? 1.0f : -1.0f;
                            sample = a * b;
                        } break;
                        case WAVE_PD_SINE: {
                            float ph = oscs[o].phase;
                            float w = ph < 0.5f ? ph * 1.6f : 0.8f + (ph - 0.5f) * 0.4f;
                            sample = sine_lut[(int)(w * LUT_SIZE) & LUT_MASK];
                        } break;
                        case WAVE_PD_SAW: {
                            float ph = oscs[o].phase;
                            float w = ph < 0.3f ? ph * 2.2f : 0.66f + (ph - 0.3f) * (0.34f / 0.7f);
                            sample = w * 2.0f - 1.0f;
                        } break;
                        case WAVE_ALT_OCT: {
                            if (oscs[o].cycle_count % 2 == 0) {
                                sample = oscs[o].phase < 0.5f ? 1.0f : -1.0f;
                            } else {
                                float q2 = oscs[o].phase * 2.0f; if (q2 >= 1.0f) q2 -= 1.0f;
                                sample = q2 < 0.5f ? 1.0f : -1.0f;
                            }
                        } break;
                        case WAVE_SH_WAVE:
                            sample = oscs[o].sh_steps[(int)(oscs[o].phase * 8.0f) & 7] * 0.25f; break;
                        case WAVE_NOTCH_SQ: {
                            float q4 = oscs[o].phase * 4.0f;
                            float g = (q4 - floorf(q4)) < 0.7f ? 1.0f : 0.15f;
                            sample = (oscs[o].phase < 0.5f ? 1.0f : -1.0f) * g;
                        } break;
                        case WAVE_FOLD_SINE: {
                            float v = sine_lut[(int)(oscs[o].phase * LUT_SIZE) & LUT_MASK] * 2.2f;
                            float t = v * 0.5f + 0.5f;
                            if (t > 1.0f) t = 2.0f - t;
                            if (t < 0.0f) t = -t;
                            sample = t * 2.0f - 1.0f;
                        } break;
                        default: break;
                    }

                    // --- LPF (CC#74 カットオフ) 適用 ---
                    float cutoff = render_cutoff[o];
                    if (cutoff < 0.999f) {
                        oscs[o].filter_state += cutoff * (sample - oscs[o].filter_state);
                        sample = oscs[o].filter_state;
                    } else {
                        // CC#74が全開ならLPF演算は不要。
                        oscs[o].filter_state = sample;
                    }
                    
                    float volume = render_base_gain[o] * oscs[o].env_val;
                    
                    if (volume > channel_peak[osc_ch]) {
                        channel_peak[osc_ch] = volume;
                    }

                    if (!render_muted[o]) {
                        mix_L += sample * volume * render_pan_l[o];
                        mix_R += sample * volume * render_pan_r[o];
                    }
                    
                    // LFOもsinf()を毎回呼ばず、音色用と同じLUTを使う。
                    oscs[o].lfo_phase += lfo_step;
                    if (oscs[o].lfo_phase >= 1.0f) oscs[o].lfo_phase -= 1.0f;

                    int lfo_index = ((int)(oscs[o].lfo_phase * LUT_SIZE)) & LUT_MASK;
                    float vib_factor = 1.0f + sine_lut[lfo_index] * render_mod_depth[o];

                    oscs[o].phase += oscs[o].phase_inc * vib_factor;
                    if(oscs[o].phase >= 1.0f) { oscs[o].phase -= 1.0f; oscs[o].cycle_count++; }
                    oscs[o].sub_phase += oscs[o].phase_inc * vib_factor * 0.5f;
                    if (oscs[o].sub_phase >= 1.0f) oscs[o].sub_phase -= 1.0f;
                }
            }

            mix_L *= master_gain;
            mix_R *= master_gain;

            // テンポイベントでticks_per_sampleがバッファ途中に変わるため、ここは都度参照する。
            current_tick += ticks_per_sample * global_tempo_scale;
            current_time_sec += time_per_sample;
        }

        // --- ステレオ・ディレイ（エコー）処理 ---
        float final_L = mix_L;
        float final_R = mix_R;
        if (global_delay_enabled) {
            float delayed_L = delay_buf_L[delay_ptr];
            float delayed_R = delay_buf_R[delay_ptr];
            final_L += delayed_L * global_delay_mix;
            final_R += delayed_R * global_delay_mix;
            delay_buf_L[delay_ptr] = mix_L + delayed_L * global_delay_feedback;
            delay_buf_R[delay_ptr] = mix_R + delayed_R * global_delay_feedback;
            delay_ptr++;
            if (delay_ptr >= DELAY_BUF_SIZE) delay_ptr = 0;
        }

        // --- リバーブ処理（並列コムフィルタ×4本の平均） ---
        if (global_reverb_enabled) {
            float rev_in = (final_L + final_R) * 0.5f; // モノラルでリバーブをかけてLR同じ残響にする
            float rev_sum = 0.0f;
            for (int c = 0; c < REVERB_COMB_COUNT; c++) {
                int sz = reverb_comb_sizes[c];
                int p = reverb_comb_ptr[c];
                float delayed = reverb_comb_buf[c][p];
                reverb_comb_buf[c][p] = rev_in + delayed * global_reverb_decay;
                rev_sum += delayed;
                p++;
                if (p >= sz) p = 0;
                reverb_comb_ptr[c] = p;
            }
            float rev_out = (rev_sum / REVERB_COMB_COUNT);
            final_L += rev_out * global_reverb_mix;
            final_R += rev_out * global_reverb_mix;
        }

        if(final_L > 1.0f) final_L = 1.0f; 
        if(final_L < -1.0f) final_L = -1.0f;
        if(final_R > 1.0f) final_R = 1.0f; 
        if(final_R < -1.0f) final_R = -1.0f;

        buf[i*2] = (s16)(final_L * 32767.0f);
        buf[i*2+1] = (s16)(final_R * 32767.0f);
    }

#undef REFRESH_RENDER_VOICES
}

// --- 上画面のGPU描画 ---
void draw_oscilloscope(s16* buf, int samples) {
    int zoom = 2, start_idx = 0;
    for (int i = 0; i < samples - 400 * zoom; i++) {
        if (buf[i * 2] < 0 && buf[(i + 1) * 2] >= 0) {
            start_idx = i; break;
        }
    }
    
    float prev_x = -1.0f, prev_yL = -1.0f, prev_yR = -1.0f;
    u32 colorL = col_accent;
    u32 colorR = col_text_sel;
    
    for (int x = 0; x < 400; x++) {
        int idx = start_idx + (x * zoom);
        if (idx >= samples) break;
        float yL = 60.0f - (buf[idx * 2] * 40.0f / 32768.0f); 
        float yR = 180.0f - (buf[idx * 2 + 1] * 40.0f / 32768.0f); 
        
        if (prev_x >= 0.0f) {
            C2D_DrawLine(prev_x, prev_yL, colorL, (float)x, yL, colorL, 1.5f, 0.5f);
            C2D_DrawLine(prev_x, prev_yR, colorR, (float)x, yR, colorR, 1.5f, 0.5f);
        }
        prev_x = (float)x; prev_yL = yL; prev_yR = yR;
    }
}

void draw_level_meter() {
    if (wav_playback || mp3_playback) {
        for (int c = 0; c < 2; c++) {
            float peak = channel_peak[c] * 10.0f;
            if (peak > 1.0f) peak = 1.0f;
            float bar_h = peak * 160.0f;
            float bar_x = c == 0 ? 45.0f : 225.0f;
            u32 meter_bg = (col_bg == C2D_Color32(240, 240, 240, 255)) ?
                           C2D_Color32(210, 210, 210, 255) : C2D_Color32(30, 30, 30, 255);
            C2D_DrawRectSolid(bar_x, 30.0f, 0.5f, 130.0f, 160.0f, meter_bg);
            if (bar_h > 0.0f) {
                u32 color = bar_h > 145.0f ? C2D_Color32(255, 100, 100, 255) : col_accent;
                C2D_DrawRectSolid(bar_x, 190.0f - bar_h, 0.5f, 130.0f, bar_h, color);
            }
            draw_shared_string_raw(bar_x + 58.0f, 195.0f, 0.40f,
                                   C2D_Color32(255, 255, 255, 255), c == 0 ? "L" : "R");
        }
        return;
    }

    bool any_solo = false;
    for (int i = 0; i < 16; i++) if (channel_solo[i]) any_solo = true;
    
    for (int c = 0; c < 16; c++) {
        float bar_x = c * 25.0f + 2.0f;
        float peak = channel_peak[c] * 10.0f; 
        if (peak > 1.0f) peak = 1.0f;
        float bar_h = peak * 180.0f;
        
        u32 color;
        if (channel_mute[c] || (any_solo && !channel_solo[c])) {
            color = C2D_Color32(100, 100, 100, 255);
        } else {
            color = col_accent;
            if (bar_h > 135.0f) color = col_text_sel;
            if (bar_h > 160.0f) color = C2D_Color32(255, 100, 100, 255);
        }
        
        // メーターの土台ライン
        u32 meter_bg = (col_bg == C2D_Color32(240, 240, 240, 255)) ? C2D_Color32(210, 210, 210, 255) : C2D_Color32(30, 30, 30, 255);
        C2D_DrawRectSolid(bar_x, 20.0f, 0.5f, 18.0f, 180.0f, meter_bg);
        // 音量に合わせたバー描画 (下から上に伸びる)
        if (bar_h > 0.0f) {
            C2D_DrawRectSolid(bar_x, 200.0f - bar_h, 0.5f, 18.0f, bar_h, color);
        }
    }
}

void update_and_draw_stars(float speed_multiplier, float eye_shift, bool advance) {
    float sum_peak = 0.0f;
    for (int c = 0; c < 16; c++) {
        sum_peak += channel_peak[c];
    }
    float volume_factor = sum_peak * 4.0f;
    if (volume_factor > 12.0f) volume_factor = 12.0f;

    float speed = (3.0f + volume_factor) * global_tempo_scale * speed_multiplier;
    if (speed < 0.5f) speed = 0.5f;

    int pg_lvl_stars = perf_guard_level();
    for (int i = 0; i < MAX_STARS; i++) {
        if (advance) stars[i].z -= speed;
        
        if (stars[i].z <= 0) {
            stars[i].x = (float)((rand() % 400) - 200);
            stars[i].y = (float)((rand() % 240) - 120);
            stars[i].z = 1000.0f;
            int br = (rand() % 155) + 100;
            stars[i].color = C2D_Color32(br, (u8)(br * 0.95f), (u8)(br * 0.90f), 255);
        }

        float depth_ratio = 1.0f - (stars[i].z / 1000.0f);
        if (depth_ratio < 0.0f) depth_ratio = 0.0f;
        float px = (stars[i].x * 220.0f / stars[i].z) + 200.0f + eye_shift * depth_ratio * 7.0f;
        float py = (stars[i].y * 220.0f / stars[i].z) + 120.0f;

        if (px >= 0.0f && px < 400.0f && py >= 0.0f && py < 240.0f) {
            float dist_ratio = depth_ratio;
            if (dist_ratio < 0.0f) dist_ratio = 0.0f;
            
            float size = 1.0f;
            if (stars[i].z < 250.0f) size = 3.0f;
            else if (stars[i].z < 500.0f) size = 2.0f;

            u32 star_color = stars[i].color;
            if (global_current_theme == THEME_GAMING) {
                star_color = get_gaming_color((float)i / MAX_STARS);
            } else if (col_bg == C2D_Color32(240, 240, 240, 255)) {
                u8 br = (stars[i].color >> 24) & 0xFF;
                star_color = C2D_Color32(100, 150, br, 255);
            }

            if (!((pg_lvl_stars >= 3 && (i & 3)) || (pg_lvl_stars == 2 && (i & 1)))) C2D_DrawCircleSolid(px, py, 0.5f, size, star_color);
        }
    }
}

void update_and_draw_pianoroll() {
    float key_y = 180.0f;   
    float key_h = 30.0f;    
    float roll_top_y = 20.0f; 
    float roll_h = key_y - roll_top_y; // 160.0f
    float view_duration = 1.5f; // 今から1.5秒先までの未来を表示する
    float time_to_pixels = roll_h / view_duration; 
    
    // 1. 背景（白鍵・黒鍵レーン）の描画
    bool is_light = (col_bg == C2D_Color32(240, 240, 240, 255));
    for (int note = 24; note <= 107; note++) {
        float x = 11.0f + (note - 24) * 4.5f;
        u32 bg_color;
        if (is_light) {
            bg_color = is_black_key(note) ? C2D_Color32(220, 220, 220, 255) : C2D_Color32(245, 245, 245, 255);
        } else {
            bg_color = is_black_key(note) ? C2D_Color32(20, 20, 20, 255) : C2D_Color32(35, 35, 35, 255);
        }
        C2D_DrawRectSolid(x, roll_top_y, 0.1f, 4.5f, roll_h, bg_color);
        if (note % 12 == 0) {
            u32 line_color = is_light ? C2D_Color32(180, 180, 180, 255) : C2D_Color32(60, 60, 60, 255);
            C2D_DrawLine(x, roll_top_y, line_color, x, key_y, line_color, 1.0f, 0.15f);
        }
    }

    // 2. 未来から降ってくるノートブロックの描画
    double cur_time = current_time_sec;
    double future_limit = cur_time + view_duration;

    for (int i = 0; i < note_event_count; i++) {
        MidiNoteEvent ev = note_events[i];
        if (ev.end_time >= cur_time && ev.start_time <= future_limit) {
            int note = ev.note;
            if (note >= 24 && note <= 107) {
                float x = 11.0f + (note - 24) * 4.5f;
                
                // Y座標の計算（上から下へ降る）
                float y_start = key_y - (ev.start_time - cur_time) * time_to_pixels;
                float y_end = key_y - (ev.end_time - cur_time) * time_to_pixels;
                
                // 再生中（発音中）のクランプ処理：下端は鍵盤にくっつける
                if (y_start > key_y) {
                    y_start = key_y;
                }
                // 画面上端でのクランプ
                if (y_end < roll_top_y) {
                    y_end = roll_top_y;
                }
                
                float h = y_start - y_end;
                if (h > 0.0f) {
                    u32 color = get_channel_color(ev.channel);
                    // ゲーミングテーマ時は降ってくるノートも虹色にする
                    if (global_current_theme == THEME_GAMING) {
                        color = get_gaming_color((float)ev.channel / 16.0f);
                    }
                    C2D_DrawRectSolid(x + 0.5f, y_end, 0.3f, 3.5f, h, color);
                }
            }
        }
    }

    // 3. ピアノ鍵盤の描画
    u32 kbd_base = is_light ? C2D_Color32(200, 200, 200, 255) : C2D_Color32(50, 50, 50, 255);
    C2D_DrawRectSolid(11.0f, key_y, 0.4f, 378.0f, key_h, kbd_base);
    // 白鍵
    for (int note = 24; note <= 107; note++) {
        if (!is_black_key(note)) {
            float x = 11.0f + (note - 24) * 4.5f;
            bool note_playing = false;
            for (int o = 0; o < MAX_OSC; o++) {
                if (oscs[o].active && oscs[o].note == note && oscs[o].env_state != ENV_IDLE && oscs[o].env_state != ENV_RELEASE) {
                    note_playing = true;
                    break;
                }
            }
            u32 color = note_playing ? col_text_sel : (is_light ? C2D_Color32(255, 255, 255, 255) : C2D_Color32(230, 230, 230, 255));
            C2D_DrawRectSolid(x + 0.5f, key_y, 0.41f, 3.5f, key_h, color);
        }
    }
    // 黒鍵
    for (int note = 24; note <= 107; note++) {
        if (is_black_key(note)) {
            float x = 11.0f + (note - 24) * 4.5f;
            bool note_playing = false;
            for (int o = 0; o < MAX_OSC; o++) {
                if (oscs[o].active && oscs[o].note == note && oscs[o].env_state != ENV_IDLE && oscs[o].env_state != ENV_RELEASE) {
                    note_playing = true;
                    break;
                }
            }
            u32 color = note_playing ? col_accent : (is_light ? C2D_Color32(80, 80, 80, 255) : C2D_Color32(30, 30, 30, 255));
            C2D_DrawRectSolid(x + 0.5f, key_y, 0.42f, 3.5f, 18.0f, color);
        }
    }
}

typedef struct {
    float x, y, z;
} Point3D;

const Point3D cube_vertices[8] = {
    {-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
    {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1}
};

const int cube_edges[12][2] = {
    {0, 1}, {1, 2}, {2, 3}, {3, 0},
    {4, 5}, {5, 6}, {6, 7}, {7, 4},
    {0, 4}, {1, 5}, {2, 6}, {3, 7}
};

void draw_3d_cube(float eye_shift, bool advance) {
    static float angle_x = 0.0f;
    static float angle_y = 0.0f;
    static float angle_z = 0.0f;

    float sum_peak = 0.0f;
    for (int c = 0; c < 16; c++) sum_peak += channel_peak[c];
    float size_factor = 35.0f + sum_peak * 80.0f;
    if (size_factor > 110.0f) size_factor = 110.0f;

    float speed = 0.015f + sum_peak * 0.08f;
    if (advance) {
        angle_x += speed;
        angle_y += speed * 1.5f;
        angle_z += speed * 0.5f;
    }

    float cx = cosf(angle_x), sx = sinf(angle_x);
    float cy = cosf(angle_y), sy = sinf(angle_y);
    float cz = cosf(angle_z), sz = sinf(angle_z);

    Point3D proj_vertices[8];
    for (int i = 0; i < 8; i++) {
        float x = cube_vertices[i].x * size_factor;
        float y = cube_vertices[i].y * size_factor;
        float z = cube_vertices[i].z * size_factor;

        float y1 = y * cx - z * sx;
        float z1 = y * sx + z * cx;

        float x2 = x * cy + z1 * sy;
        float z2 = -x * sy + z1 * cy;

        float x3 = x2 * cz - y1 * sz;
        float y3 = x2 * sz + y1 * cz;

        float dist = 300.0f;
        float depth = z2 + dist;
        if (depth <= 1.0f) depth = 1.0f;
        float normalized_depth = z2 / (size_factor > 1.0f ? size_factor : 1.0f);
        proj_vertices[i].x = 200.0f + (x3 * dist) / depth + eye_shift * normalized_depth * 4.0f;
        proj_vertices[i].y = 120.0f + (y3 * dist) / depth;
    }

    u32 color = col_accent;
    for (int i = 0; i < 12; i++) {
        int u = cube_edges[i][0];
        int v = cube_edges[i][1];
        C2D_DrawLine(proj_vertices[u].x, proj_vertices[u].y, color,
                     proj_vertices[v].x, proj_vertices[v].y, color,
                     2.0f, 0.5f);
    }
}

void draw_spectrum_analyzer() {
    float band_val[24] = {0.0f};
    
    for (int o = 0; o < MAX_OSC; o++) {
        if (oscs[o].active && oscs[o].env_state != ENV_IDLE) {
            int note = oscs[o].render_note;
            if (note >= 24 && note <= 107) {
                int band = (note - 24) * 24 / 84;
                if (band >= 0 && band < 24) {
                    band_val[band] += oscs[o].env_val * oscs[o].velocity;
                }
            }
        }
    }

    float start_x = 8.0f;
    float bottom_y = 200.0f;
    float max_h = 160.0f;

    for (int i = 0; i < 24; i++) {
        float val = band_val[i];
        if (val > 1.0f) val = 1.0f;
        float h = val * max_h;
        float x = start_x + i * 16.0f;
        
        u32 color = col_accent;
        if (i < 8) color = col_accent;      
        else if (i < 16) color = col_text_val; 
        else color = col_text_sel;             

        C2D_DrawRectSolid(x, bottom_y - h, 0.5f, 12.0f, h, color);
        u32 meter_bg = (col_bg == C2D_Color32(240, 240, 240, 255)) ? C2D_Color32(210, 210, 210, 255) : C2D_Color32(25, 25, 25, 255);
        C2D_DrawRectSolid(x, bottom_y - max_h, 0.1f, 12.0f, max_h - h, meter_bg);
    }
}

int get_hakodate_time_period() {
    time_t now = time(NULL);
    struct tm local_tm;
    if (!localtime_r(&now, &local_tm)) return 0;
    if (local_tm.tm_hour >= 6 && local_tm.tm_hour < 17) return 0;  // DAY
    if (local_tm.tm_hour >= 17 && local_tm.tm_hour < 20) return 1; // SUNSET
    return 2;                                                       // NIGHT
}

void draw_top_theme_background() {
    if (global_current_theme == THEME_CLASSIC_NIGHT && bg_top_sheet) {
        C2D_Image img = C2D_SpriteSheetGetImage(bg_top_sheet, bg_top_idx);
        C2D_DrawImageAt(img, 0.0f, 0.0f, 0.0f, NULL, 1.0f, 1.0f);
    } else if (global_current_theme == THEME_AERO_GLASS && aero_top_sheet) {
        C2D_Image img = C2D_SpriteSheetGetImage(aero_top_sheet, aero_top_idx);
        C2D_DrawImageAt(img, 0.0f, 0.0f, 0.0f, NULL, 1.0f, 1.0f);
    } else if (global_current_theme == THEME_INDUSTRIAL_SYNTH && industrial_top_sheet) {
        C2D_Image img = C2D_SpriteSheetGetImage(industrial_top_sheet, industrial_top_idx);
        C2D_DrawImageAt(img, 0.0f, 0.0f, 0.0f, NULL, 1.0f, 1.0f);
    } else if (global_current_theme == THEME_DMG_LCD && dmg_top_sheet) {
        C2D_Image img = C2D_SpriteSheetGetImage(dmg_top_sheet, dmg_top_idx);
        C2D_DrawImageAt(img, 0.0f, 0.0f, 0.0f, NULL, 1.0f, 1.0f);
    } else if (global_current_theme == THEME_HAKODATE_CHRONO) {
        int period = get_hakodate_time_period();
        C2D_SpriteSheet sheet = period == 0 ? hakodate_day_sheet :
                                 period == 1 ? hakodate_sunset_sheet : hakodate_night_sheet;
        if (sheet) {
            C2D_Image img = C2D_SpriteSheetGetImage(sheet, 0);
            C2D_DrawImageAt(img, 0.0f, 0.0f, 0.0f, NULL, 1.0f, 1.0f);
        }
    }
}

// --- 上画面の描画管理 ---
void draw_file_info_view() {
    draw_plain_string(30.0f, 36.0f, 0.52f, col_accent, tr4("ファイル情報", "FILE INFORMATION", "文件信息", "파일 정보"));

    const char* filename = (selected_file >= 0 && selected_file < filtered_file_count) ?
                           filtered_file_list[selected_file].name : "(unknown)";
    draw_plain_string_f(30.0f, 58.0f, 0.38f, col_text_sel, tr4("ファイル: %.42s", "FILE: %.42s", "文件: %.42s", "파일: %.42s"), filename);

    int total_sec = (int)total_time_sec;
    int total_min = total_sec / 60;
    total_sec %= 60;
    if (wav_playback) {
        double data_mb = wav_play_data_size / (1024.0 * 1024.0);
        draw_plain_string(30.0f, 82.0f, 0.40f, col_text_nrm, "TYPE     : PCM WAV");
        draw_plain_string_f(30.0f, 104.0f, 0.40f, col_text_nrm,
                            "FORMAT   : %u Hz / 16 bit / %s",
                            wav_play_sample_rate, wav_play_channels == 2 ? "STEREO" : "MONO");
        draw_plain_string_f(30.0f, 126.0f, 0.40f, col_text_nrm,
                            "LENGTH   : %d:%02d", total_min, total_sec);
        draw_plain_string_f(30.0f, 148.0f, 0.40f, col_text_nrm,
                            "PCM DATA : %.2f MB", data_mb);
        draw_plain_string_f(30.0f, 170.0f, 0.40f, col_text_nrm,
                            "POSITION : %.1f%%",
                            total_time_sec > 0.0 ? current_time_sec * 100.0 / total_time_sec : 0.0);
    } else if (mp3_playback) {
        double data_mb = mp3_file_size / (1024.0 * 1024.0);
        draw_plain_string(30.0f, 82.0f, 0.40f, col_text_nrm, "TYPE     : MP3");
        draw_plain_string_f(30.0f, 104.0f, 0.40f, col_text_nrm,
                            "FORMAT   : %u Hz / %d kbps / %s",
                            mp3_play_sample_rate, mp3_bitrate_kbps, mp3_play_channels == 2 ? "STEREO" : "MONO");
        draw_plain_string_f(30.0f, 126.0f, 0.40f, col_text_nrm,
                            "LENGTH   : %d:%02d", total_min, total_sec);
        draw_plain_string_f(30.0f, 148.0f, 0.40f, col_text_nrm,
                            "MP3 DATA : %.2f MB", data_mb);
        draw_plain_string_f(30.0f, 170.0f, 0.40f, col_text_nrm,
                            "POSITION : %.1f%%",
                            total_time_sec > 0.0 ? current_time_sec * 100.0 / total_time_sec : 0.0);
    } else {
        int midi_format = (midi_data && global_midi_size >= 10) ? ((midi_data[8] << 8) | midi_data[9]) : 0;
        double size_kb = global_midi_size / 1024.0;
        draw_plain_string_f(30.0f, 82.0f, 0.40f, col_text_nrm,
                            "TYPE     : MIDI FORMAT %d", midi_format);
        draw_plain_string_f(30.0f, 104.0f, 0.40f, col_text_nrm,
                            "TRACKS   : %d / %d max", num_tracks, MAX_TRACKS);
        draw_plain_string_f(30.0f, 126.0f, 0.40f, col_text_nrm,
                            "DIVISION : %d   BPM: %.1f", division, current_bpm);
        draw_plain_string_f(30.0f, 148.0f, 0.40f, col_text_nrm,
                            "LENGTH   : %d:%02d", total_min, total_sec);
        draw_plain_string_f(30.0f, 170.0f, 0.40f, col_text_nrm,
                            "SIZE     : %.1f KB   NOTES: %d", size_kb, note_event_count);
    }
}

void draw_tag_info_view() {
    draw_plain_string(30.0f, 36.0f, 0.52f, col_accent, tr4("タグ情報", "TAG INFORMATION", "标签信息", "태그 정보"));
    if (tag_title[0]) {
        draw_plain_string_f(30.0f, 66.0f, 0.46f, col_text_sel, "%.28s", tag_title);
    } else {
        const char* filename = (selected_file >= 0 && selected_file < filtered_file_count) ?
                               filtered_file_list[selected_file].name : "(unknown)";
        draw_plain_string_f(30.0f, 66.0f, 0.46f, col_text_sel, "%.28s", filename);
    }
    draw_plain_string_f(30.0f, 102.0f, 0.40f, col_text_nrm, "%s: %.30s",
                        tr4("アーティスト", "ARTIST", "艺术家", "아티스트"),
                        tag_artist[0] ? tag_artist : "-");
    draw_plain_string_f(30.0f, 128.0f, 0.40f, col_text_nrm, "%s: %.30s",
                        tr4("アルバム", "ALBUM", "专辑", "앨범"),
                        tag_album[0] ? tag_album : "-");
    draw_plain_string_f(30.0f, 160.0f, 0.38f, col_text_nrm,
                        "MP3 %u Hz / %d kbps / %s", mp3_play_sample_rate, mp3_bitrate_kbps,
                        mp3_play_channels == 2 ? "STEREO" : "MONO");
    if (g_follow_dl) {
        draw_plain_string(30.0f, 186.0f, 0.38f, col_text_nrm, "OST LINK STREAMING...");
    }
}

void render_top_screen(s16* draw_buf, int samples, float eye_shift, bool advance_animation) {
    if (!is_view_mode_available(top_screen_mode)) top_screen_mode = 0;
    if (top_screen_mode == 0) {
        draw_oscilloscope(draw_buf, samples);
    } else if (top_screen_mode == 1) {
        draw_level_meter();
    } else if (top_screen_mode == 2) {
        update_and_draw_stars(paused ? 0.2f : 1.0f, eye_shift, advance_animation);
    } else if (top_screen_mode == 3) {
        update_and_draw_pianoroll();
    } else if (top_screen_mode == 4) {
        draw_3d_cube(eye_shift, advance_animation);
    } else if (top_screen_mode == 5) {
        draw_spectrum_analyzer();
    } else if (top_screen_mode == 7) {
        draw_tag_info_view();
    } else {
        draw_file_info_view();
    }

    if (!font_initialized) return;

    if (app_state == STATE_PLAYING) {
        const char* mode_text = "NORMAL";
        if (current_play_mode == PLAY_REPEAT) {
            mode_text = "LOOP";
        } else if (current_play_mode == PLAY_RANDOM) {
            mode_text = "SHUFFLE";
        }
        draw_plain_string_f(8.0f, 3.0f, 0.28f, C2D_Color32(255, 255, 100, 255),
                            "%.22s", filtered_file_list[selected_file].name);
        draw_plain_string_f(115.0f, 3.0f, 0.28f, C2D_Color32(254, 254, 254, 255),
                            "MODE:%s", mode_text);

        int cur_sec = (int)current_time_sec;
        int cur_m = cur_sec / 60, cur_s = cur_sec % 60;
        int tot_m = (int)total_time_sec / 60, tot_s = (int)total_time_sec % 60;
        draw_plain_string_f(195.0f, 3.0f, 0.28f, C2D_Color32(255, 255, 255, 255),
                            "%d:%02d/%d:%02d", cur_m, cur_s, tot_m, tot_s);
    } else {
        draw_plain_string(8.0f, 3.0f, 0.28f, C2D_Color32(200, 255, 200, 255), tr4("ファイルブラウザ", "File Browser", "文件浏览器", "파일 브라우저"));
    }
    draw_plain_string_f(270.0f, 3.0f, 0.28f,
                        system_battery_level <= 1 ? C2D_Color32(255, 100, 100, 255) : C2D_Color32(255, 255, 255, 255),
                        "%s  BAT:%u/5%s", system_clock_text, system_battery_level,
                        system_charge_state ? "+" : "");

    const char* vStr = get_view_mode_name(top_screen_mode);

    const char* footer_mode = current_play_mode == PLAY_REPEAT ? "LOOP" :
                              current_play_mode == PLAY_RANDOM ? "SHUFFLE" : "NORMAL";
    if (wav_playback) {
        draw_plain_string_f(8.0f, 222.0f, 0.36f, C2D_Color32(255, 255, 255, 255),
                            "WAV:%uHz %s  VIEW:%s  MODE:%s",
                            wav_play_sample_rate, wav_play_channels == 2 ? "ST" : "MONO", vStr, footer_mode);
    } else {
        draw_plain_string_f(8.0f, 222.0f, 0.32f, C2D_Color32(255, 255, 255, 255),
                            "BPM:%3d VOL:%3d VIEW:%s MODE:%s D:%s R:%s",
                            (int)current_bpm, global_master_volume, vStr, footer_mode,
                            global_delay_enabled ? "ON" : "OFF",
                            global_reverb_enabled ? "ON" : "OFF");
    }
}

// --- 下画面のGPU描画管理 ---
// --- 設定画面描画 ---
void render_settings_screen() {
    draw_shared_string(8.0f, 4.0f, 0.50f, C2D_Color32(100, 220, 255, 255), tr4("== 設定 ==", "== SETTINGS ==", "== 设置 ==", "== 설정 =="));
    draw_shared_string(8.0f, 22.0f, 0.34f, C2D_Color32(150, 150, 150, 255), tr4("↑↓:選択 ←→:変更 B:閉じる", "UP/DOWN:Select LEFT/RIGHT:Change B:Close", "↑↓:选择 ←→:更改 B:关闭", "↑↓:선택 ←→:변경 B:닫기"));

    const u32 COL_SEL = C2D_Color32(255, 255, 50, 255);
    const u32 COL_NRM = C2D_Color32(200, 200, 200, 255);
    const u32 COL_VAL = C2D_Color32(100, 255, 150, 255);
    const int visible_items = 8;
    float y = 44.0f;
    const float row = 22.0f;
    char buf[64];

    for (int visible = 0; visible < visible_items; visible++) {
        int i = settings_scroll_offset + visible;
        if (i >= SETTINGS_ITEM_COUNT) break;
        u32 c = (settings_cursor == i) ? COL_SEL : COL_NRM;
        if (settings_cursor == i) draw_shared_string(4.0f, y, 0.38f, c, ">");

        const char* label = "";
        switch (i) {
            case 0:
                label = tr4("言語", "Language", "语言", "언어");
                snprintf(buf, sizeof(buf), "%s", language_setting_name());
                break;
            case 1: label = tr4("マスター音量", "Master Volume", "主音量", "마스터 볼륨"); snprintf(buf, sizeof(buf), "%d%%", global_master_volume); break;
            case 2: label = tr4("ディレイ", "Delay", "延迟", "딜레이"); snprintf(buf, sizeof(buf), "%s", global_delay_enabled ? "ON" : "OFF"); break;
            case 3: label = tr4("ディレイ反響", "Delay Feedback", "延迟反馈", "딜레이 피드백"); snprintf(buf, sizeof(buf), "%.2f", global_delay_feedback); break;
            case 4: label = tr4("ディレイ量", "Delay Mix", "延迟混合", "딜레이 믹스"); snprintf(buf, sizeof(buf), "%.2f", global_delay_mix); break;
            case 5: label = tr4("リバーブ", "Reverb", "混响", "리버브"); snprintf(buf, sizeof(buf), "%s", global_reverb_enabled ? "ON" : "OFF"); break;
            case 6: label = tr4("リバーブ量", "Reverb Mix", "混响混合", "리버브 믹스"); snprintf(buf, sizeof(buf), "%.2f", global_reverb_mix); break;
            case 7:
                label = tr4("ドラムキット", "Drum Kit", "鼓组", "드럼 킷");
                if (global_drum_kit == DRUM_KIT_STANDARD) snprintf(buf, sizeof(buf), "STANDARD");
                else if (global_drum_kit == DRUM_KIT_808) snprintf(buf, sizeof(buf), "808/ELEC");
                else if (global_drum_kit == DRUM_KIT_BRUSH) snprintf(buf, sizeof(buf), "BRUSH");
                else if (global_drum_kit >= DRUM_KIT_STD2) snprintf(buf, sizeof(buf), "%s", KIT_FLAVOR_NAMES[global_drum_kit - DRUM_KIT_STD2]);
                else snprintf(buf, sizeof(buf), "RETRO");
                break;
            case 8:
                label = tr4("スリープ", "Sleep Mode", "休眠", "절전 모드");
                snprintf(buf, sizeof(buf), "%s", global_sleep_mode == SLEEP_ALLOW ? tr4("許可", "ALLOW", "允许", "허용") : tr4("禁止", "DENY", "禁止", "금지"));
                break;
            case 9:
                label = tr4("負荷メーター", "Performance Meter", "性能监视", "성능 미터");
                snprintf(buf, sizeof(buf), "%s", global_show_performance_meter ? "ON" : "OFF");
                break;
            case 10:
                label = tr4("AUTOスタイル", "AUTO Style", "AUTO风格", "AUTO 스타일");
                if (global_auto_style == 4) snprintf(buf, sizeof(buf), "GM128");
                else if (global_auto_style == 1) snprintf(buf, sizeof(buf), "ALL CHIP");
                else if (global_auto_style == 2) snprintf(buf, sizeof(buf), "FM MIX");
                else if (global_auto_style == 3) snprintf(buf, sizeof(buf), "RANDOM");
                else snprintf(buf, sizeof(buf), "STANDARD");
                break;
            case 11:
                label = tr4("軽量化", "Perf Guard", "轻量化", "경량화");
                if (global_perf_guard == 1) snprintf(buf, sizeof(buf), "LIGHT");
                else if (global_perf_guard == 2) snprintf(buf, sizeof(buf), "OFF");
                else snprintf(buf, sizeof(buf), "AUTO");
                break;
        }
        draw_shared_string(16.0f, y, 0.38f, c, label);
        draw_shared_string(178.0f, y, 0.38f, COL_VAL, buf);
        y += row;
    }

    if (settings_scroll_offset > 0) {
        draw_shared_string(306.0f, 42.0f, 0.34f, COL_VAL, "▲");
    }
    if (settings_scroll_offset + visible_items < SETTINGS_ITEM_COUNT) {
        draw_shared_string(306.0f, 218.0f, 0.34f, COL_VAL, "▼");
    }

    if (gm128_gate_frames != 0) {
        C2D_DrawRectSolid(20.0f, 52.0f, 0.6f, 280.0f, 140.0f, C2D_Color32(40, 8, 8, 255));
        C2D_DrawRectSolid(20.0f, 52.0f, 0.61f, 280.0f, 3.0f, C2D_Color32(255, 60, 60, 255));
        draw_shared_string(36.0f, 64.0f, 0.55f, C2D_Color32(255, 80, 80, 255), tr4("注意！", "WARNING!", "注意！", "주의!"));
        draw_shared_string(36.0f, 94.0f, 0.42f, C2D_Color32(255, 255, 255, 255), tr4("GM128は重いスタイルです", "GM128 is a heavy style.", "GM128 是较重的样式。", "GM128은 무거운 스타일입니다."));
        if (gm128_gate_frames > 0) {
            char nbuf[8];
            snprintf(nbuf, sizeof(nbuf), "%d", (gm128_gate_frames + 59) / 60);
            draw_shared_string(150.0f, 116.0f, 1.10f, C2D_Color32(255, 200, 60, 255), nbuf);
        } else {
            draw_shared_string(56.0f, 130.0f, 0.45f, C2D_Color32(120, 255, 140, 255), tr4("A: 許可する  B: やめる", "A: Allow  B: Cancel", "A: 允许  B: 取消", "A: 허용  B: 취소"));
        }
    }
}

Result my_ptmuGetPlayCoins(u16* coins) {
    Handle* handle = ptmuGetSessionHandle();
    if (!handle) return -1;
    u32* cmd = getThreadCommandBuffer();
    cmd[0] = 0x000E0000;
    Result rc = svcSendSyncRequest(*handle);
    if (R_SUCCEEDED(rc)) {
        rc = cmd[1];
        if (R_SUCCEEDED(rc)) {
            *coins = (u16)cmd[2];
        }
    }
    return rc;
}

Result my_ptmuSetPlayCoins(u16 coins) {
    Handle* handle = ptmuGetSessionHandle();
    if (!handle) return -1;
    u32* cmd = getThreadCommandBuffer();
    cmd[0] = 0x000F0040;
    cmd[1] = coins;
    Result rc = svcSendSyncRequest(*handle);
    if (R_SUCCEEDED(rc)) {
        rc = cmd[1];
    }
    return rc;
}

u16 get_current_play_coins() {
    if (!ptmu_available) {
        return (u16)virtual_play_coins;
    }
    u16 coins = 0;
    if (R_SUCCEEDED(ptmuInit())) {
        my_ptmuGetPlayCoins(&coins);
        ptmuExit();
    }
    return coins;
}

void add_play_coins(int amount) {
    if (!ptmu_available) {
        virtual_play_coins += amount;
        if (virtual_play_coins < 0) virtual_play_coins = 0;
        if (virtual_play_coins > 9999) virtual_play_coins = 9999;
        save_config();
        return;
    }
    u16 coins = 0;
    if (R_SUCCEEDED(ptmuInit())) {
        if (R_SUCCEEDED(my_ptmuGetPlayCoins(&coins))) {
            int new_coins = (int)coins + amount;
            if (new_coins < 0) new_coins = 0;
            if (new_coins > 300) new_coins = 300;
            my_ptmuSetPlayCoins((u16)new_coins);
        }
        ptmuExit();
    }
}

void consume_play_coins(u16 amount) {
    if (global_infinite_coins) return;
    if (!ptmu_available) {
        if (virtual_play_coins >= amount) {
            virtual_play_coins -= amount;
            save_config();
        }
        return;
    }
    u16 coins = 0;
    if (R_SUCCEEDED(ptmuInit())) {
        if (R_SUCCEEDED(my_ptmuGetPlayCoins(&coins))) {
            if (coins >= amount) {
                coins -= amount;
                my_ptmuSetPlayCoins(coins);
            }
        }
        ptmuExit();
    }
}

void render_secret_screen() {
    draw_shared_string(8.0f, 4.0f, 0.50f, C2D_Color32(255, 215, 0, 255), "== SECRET DEBUG MENU ==");
    draw_shared_string(8.0f, 22.0f, 0.36f, C2D_Color32(150, 150, 150, 255), "UP/DOWN: Select   LEFT/RIGHT/A: Toggle/Edit   B: Exit");

    const u32 COL_SEL = C2D_Color32(255, 215, 0, 255); // Gold
    const u32 COL_NRM = C2D_Color32(180, 180, 180, 255);
    const u32 COL_VAL = C2D_Color32(0, 255, 255, 255); // Cyan
    
    float y = 50.0f;
    float row = 25.0f;
    char buf[64];
    
    for (int i = 0; i < 4; i++) {
        u32 c = (secret_cursor == i) ? COL_SEL : COL_NRM;
        if (secret_cursor == i) draw_shared_string(4.0f, y, 0.40f, c, ">");
        
        const char* label = "";
        switch (i) {
            case 0:
                label = "Modify Coins";
                u16 coins = get_current_play_coins();
                if (ptmu_available) {
                    snprintf(buf, sizeof(buf), "%d (3DS System)", coins);
                } else {
                    snprintf(buf, sizeof(buf), "%d (Virtual)", coins);
                }
                break;
            case 1:
                label = "Infinite Coins";
                snprintf(buf, sizeof(buf), "%s", global_infinite_coins ? "ENABLED" : "DISABLED");
                break;
            case 2:
                label = "Unlock All Themes";
                bool all_unlocked = (global_unlocked_themes == 0xFFFFFFFF);
                snprintf(buf, sizeof(buf), "%s", all_unlocked ? "UNLOCKED" : "LOCKED");
                break;
            case 3:
                label = "Exit";
                buf[0] = '\0';
                break;
        }
        
        draw_shared_string(16.0f, y, 0.40f, c, label);
        if (buf[0] != '\0') {
            draw_shared_string(170.0f, y, 0.40f, COL_VAL, buf);
        }
        y += row;
    }
}

void render_themes_screen() {
    draw_shared_string(8.0f, 4.0f, 0.50f, col_text_val, tr4("== スキン / テーマショップ ==", "== SKIN / THEME SHOP ==", "== 皮肤 / 主题商店 ==", "== 스킨 / 테마 상점 =="));
    
    u16 coins = get_current_play_coins();
    if (ptmu_available) {
        draw_shared_string_f(180.0f, 4.0f, 0.40f, C2D_Color32(255, 215, 0, 255), tr4("コイン: %d", "Coins: %d", "金币: %d", "코인: %d"), coins);
    } else {
        draw_shared_string_f(170.0f, 4.0f, 0.35f, C2D_Color32(255, 215, 0, 255), tr4("コイン: %d (V)", "Coins: %d (V)", "金币: %d (V)", "코인: %d (V)"), coins);
    }
    draw_shared_string(8.0f, 22.0f, 0.35f, col_text_nrm, tr4("↑↓:選択 A:解放/適用 B:戻る", "UP/DOWN:Select A:Unlock/Apply B:Back", "↑↓:选择 A:解锁/应用 B:返回", "↑↓:선택 A:해제/적용 B:뒤로"));

    float y = 44.0f;
    float row = 16.0f;
    int max_visible = 10;
    
    for (int i = 0; i < max_visible; i++) {
        int idx = i + theme_scroll_offset;
        if (idx >= THEME_COUNT) break;
        
        bool unlocked = (global_unlocked_themes & (1 << idx)) != 0;
        bool current = (global_current_theme == idx);
        
        u32 color = col_text_nrm;
        if (idx == theme_cursor) {
            color = col_text_sel;
            draw_shared_string(4.0f, y, 0.40f, color, ">");
        }
        
        char buf[128];
        if (current) {
            snprintf(buf, sizeof(buf), tr4("[使用中]", "[EQUIPPED]", "[使用中]", "[사용 중]"));
        } else if (unlocked) {
            snprintf(buf, sizeof(buf), tr4("[解放済み]", "[UNLOCKED]", "[已解锁]", "[해제됨]"));
        } else {
            snprintf(buf, sizeof(buf), tr4("[%d コイン]", "[%d Coins]", "[%d 金币]", "[%d 코인]"), themes[idx].cost);
        }
        
        draw_shared_string(14.0f, y, 0.38f, color, themes[idx].name);
        draw_shared_string(180.0f, y, 0.38f, unlocked ? col_text_val : C2D_Color32(255, 215, 0, 255), buf);
        
        y += row;
    }

    if (theme_cursor == THEME_HAKODATE_CHRONO) {
        int period = get_hakodate_time_period();
        const char* period_name = period == 0 ? "DAY" : period == 1 ? "SUNSET" : "NIGHT";
        draw_shared_string_raw_f(14.0f, 172.0f, 0.32f, col_accent,
                                 "TOP AUTO: %s  DAY 06-17 / SUNSET 17-20 / NIGHT 20-06",
                                 period_name);
        draw_shared_string_raw(14.0f, 188.0f, 0.30f, col_text_nrm,
                               tr4("上画面のみ自動変更。下画面は固定です。", "Upper screen only. Lower screen stays fixed.", "仅上屏自动变化，下屏固定。", "상단 화면만 자동 변경. 하단 화면은 고정."));
    }
}


// --- ロード画面描画 ---
void render_loading_screen() {
    const char* title = (loading_kind == LOADING_SORT) ? tr4("並べ替え中...", "Sorting...", "排序中...", "정렬 중...") : tr4("読み込み中...", "Loading...", "加载中...", "불러오는 중...");
    draw_shared_string(8.0f, 4.0f, 0.50f, C2D_Color32(100, 220, 255, 255), title);
    draw_shared_string(8.0f, 26.0f, 0.40f, C2D_Color32(200, 200, 200, 255), loading_filename);

    // 進捗バー本体（外枠）
    float bar_x = 16.0f, bar_y = 100.0f, bar_w = 288.0f, bar_h = 20.0f;
    C2D_DrawRectSolid(bar_x, bar_y, 0.5f, bar_w, bar_h, C2D_Color32(60, 60, 60, 255));

    // 進捗バー本体（中身）
    float fill_w = bar_w * loading_progress;
    if (fill_w > 0.0f) {
        C2D_DrawRectSolid(bar_x, bar_y, 0.5f, fill_w, bar_h, C2D_Color32(100, 220, 150, 255));
    }
    // 枠線
    C2D_DrawRectSolid(bar_x, bar_y, 0.5f, bar_w, 2.0f, C2D_Color32(255, 255, 255, 255));
    C2D_DrawRectSolid(bar_x, bar_y + bar_h - 2.0f, 0.5f, bar_w, 2.0f, C2D_Color32(255, 255, 255, 255));
    C2D_DrawRectSolid(bar_x, bar_y, 0.5f, 2.0f, bar_h, C2D_Color32(255, 255, 255, 255));
    C2D_DrawRectSolid(bar_x + bar_w - 2.0f, bar_y, 0.5f, 2.0f, bar_h, C2D_Color32(255, 255, 255, 255));

    draw_shared_string_f(bar_x + bar_w / 2.0f - 14.0f, bar_y + bar_h + 6.0f, 0.42f,
                         C2D_Color32(255, 255, 255, 255), "%d%%", (int)(loading_progress * 100.0f));
}

int get_touch_note(int px, int py) {
    if (py < 35 || py > 190) return -1;
    if (px < 6 || px > 314) return -1;

    int base_note = 60 + global_transpose;

    if (py <= 130) {
        const int black_key_white_indices[10] = {1, 2, 4, 5, 6, 8, 9, 11, 12, 13};
        const int black_offsets[10] = {1, 3, 6, 8, 10, 13, 15, 18, 20, 22};
        for (int i = 0; i < 10; i++) {
            int w_idx = black_key_white_indices[i];
            float x_center = 6.0f + w_idx * 22.0f;
            float left = x_center - 6.0f;
            float right = x_center + 6.0f;
            if (px >= left && px <= right) {
                return base_note + black_offsets[i];
            }
        }
    }

    int w_idx = (px - 6) / 22;
    if (w_idx >= 0 && w_idx < 14) {
        const int white_offsets[14] = {0, 2, 4, 5, 7, 9, 11, 12, 14, 16, 17, 19, 21, 23};
        return base_note + white_offsets[w_idx];
    }

    return -1;
}

void render_version_info_screen() {
    const u32 title = C2D_Color32(100, 220, 255, 255);
    const u32 label = C2D_Color32(185, 185, 185, 255);
    const u32 value = C2D_Color32(255, 255, 255, 255);
    const u32 accent = C2D_Color32(120, 255, 170, 255);
    draw_shared_string(8.0f, 5.0f, 0.52f, title, tr4("== バージョン / 更新 ==", "== VERSION / UPDATE ==", "== 版本 / 更新 ==", "== 버전 / 업데이트 =="));
    draw_shared_string(8.0f, 31.0f, 0.48f, value, "3DS MIDI PLAYER");
    draw_shared_string(12.0f, 61.0f, 0.38f, label, tr4("インストール済み", "INSTALLED", "已安装", "설치됨"));
    draw_shared_string_f(142.0f, 61.0f, 0.42f, accent, "v%s (%d)", APP_VERSION, APP_VERSION_CODE);
    draw_shared_string(12.0f, 83.0f, 0.38f, label, tr4("最新版", "REMOTE", "最新版", "최신 버전"));
    draw_shared_string(142.0f, 83.0f, 0.38f, value, updaterGetRemoteVersion());
    draw_shared_string(12.0f, 105.0f, 0.38f, label, tr4("チャンネル", "CHANNEL", "频道", "채널"));
    draw_shared_string(142.0f, 105.0f, 0.38f, accent, APP_UPDATE_CHANNEL);
    draw_shared_string(12.0f, 127.0f, 0.38f, label, tr4("配布元", "SOURCE", "分发源", "배포처"));
    draw_shared_string(142.0f, 127.0f, 0.32f, value, "GitHub Releases");
    draw_shared_string(12.0f, 149.0f, 0.38f, label, tr4("保存先", "SAVE TO", "保存位置", "저장 위치"));
    draw_shared_string(70.0f, 166.0f, 0.28f, value, APP_UPDATE_CIA_PATH);
    UpdaterState ust = updaterGetState();
    int pct = updaterGetProgressPercent();
    if ((pct > 0 && pct < 100) || ust == UPDATER_DOWNLOADING || ust == UPDATER_INSTALLING) {
        C2D_DrawRectSolid(10.0f, 188.0f, 0.4f, 300.0f, 6.0f, C2D_Color32(60,60,60,255));
        C2D_DrawRectSolid(10.0f, 188.0f, 0.5f, 3.0f * pct, 6.0f, accent);
    }
    draw_shared_string(8.0f, 201.0f, 0.31f, value, updaterGetMessage());
    const char *a_label, *b_label;
    if (ust == UPDATER_AVAILABLE) {
        a_label = tr4("A: 更新する", "A: UPDATE", "A: 更新", "A: 업데이트");
        b_label = tr4("B: あとで", "B: LATER", "B: 以后再说", "B: 나중에");
    } else if (updaterIsBusy()) {
        a_label = tr4("処理中…", "WORKING...", "处理中…", "처리 중…");
        b_label = tr4("B: キャンセル", "B: CANCEL", "B: 取消", "B: 취소");
    } else {
        a_label = tr4("A: 確認", "A: CHECK", "A: 检查", "A: 확인");
        b_label = tr4("B: 戻る", "B: BACK", "B: 返回", "B: 뒤로");
    }
    draw_shared_string(8.0f, 224.0f, 0.36f, title, a_label);
    draw_shared_string(168.0f, 224.0f, 0.32f, title, "X: OST LINK");
    draw_shared_string(250.0f, 224.0f, 0.36f, title, b_label);
}

void render_ostlink_screen() {
    const u32 title = C2D_Color32(100, 220, 255, 255);
    const u32 label = C2D_Color32(185, 185, 185, 255);
    const u32 value = C2D_Color32(255, 255, 255, 255);
    const u32 accent = C2D_Color32(120, 255, 170, 255);
    if (ostlink_logo_sheet) {
        // OST LINK ロゴ（504x72 を 0.25 倍 = 126x18 で表示）
        C2D_Image logo_img = C2D_SpriteSheetGetImage(ostlink_logo_sheet, ostlink_logo_idx);
        C2D_DrawImageAt(logo_img, 8.0f, 4.0f, 0.5f, NULL, 0.25f, 0.25f);
    } else {
        draw_shared_string(8.0f, 5.0f, 0.52f, title, "== OST LINK ==");
    }
    if (ostlink_np_title[0]) {
        draw_shared_string_f(8.0f, 31.0f, 0.36f, label, "NP: %.38s", ostlink_np_title);
        draw_shared_string_f(8.0f, 47.0f, 0.32f, label, "%s %.40s", ostlink_np_playing ? ">" : "-", ostlink_np_artist);
    } else {
        draw_shared_string(8.0f, 31.0f, 0.36f, label, "NP: -");
    }
    if (ostlink_busy) {
        // 通信中アニメーション（通信は裏スレッド、描画は止まらない）
        static const char* spin[4] = { "|", "/", "-", "\\" };
        u64 now_ms = osGetTime();
        int phase = (int)((now_ms / 120) % 4);
        int dots = (int)((now_ms / 400) % 4);
        char dotsbuf[5] = "";
        for (int i = 0; i < dots; i++) dotsbuf[i] = '.';
        bool is_dl = (ostlink_job == 2);
        draw_shared_string_f(8.0f, 76.0f, 0.44f, accent, "%s %s%s",
                             spin[phase],
                             is_dl ? "DOWNLOADING" : "LOADING",
                             dotsbuf);
        C2D_DrawRectSolid(10.0f, 106.0f, 0.4f, 300.0f, 6.0f, C2D_Color32(60, 60, 60, 255));
        if (ostlink_progress >= 0) {
            C2D_DrawRectSolid(10.0f, 106.0f, 0.5f, 3.0f * (float)ostlink_progress, 6.0f, accent);
            draw_shared_string_f(8.0f, 122.0f, 0.36f, label, "%d%%  %lld KB",
                                 (int)ostlink_progress,
                                 (long long)(ostlink_progress_bytes / 1024));
        } else {
            float seg = (float)((now_ms / 6) % 240);
            C2D_DrawRectSolid(10.0f + seg, 106.0f, 0.5f, 60.0f, 6.0f, accent);
            if (is_dl) {
                // 総量不明（チャンク転送）でも、落ちた量だけは数字で出す
                draw_shared_string_f(8.0f, 122.0f, 0.36f, label, "%lld KB",
                                     (long long)(ostlink_progress_bytes / 1024));
            }
        }
    } else if (!ostlink_configured()) {
        draw_shared_string(8.0f, 80.0f, 0.40f, value, "X: SET OST PLAYER URL");
        draw_shared_string(8.0f, 104.0f, 0.32f, label, "COPY THE OST LINK URL FROM OST PLAYER");
    } else if (ostlink_item_count == 0) {
        draw_shared_string(8.0f, 80.0f, 0.40f, value, "NO TRACKS (Y: RELOAD)");
    } else {
        for (int r = 0; r < 9; r++) {
            int idx = ostlink_scroll + r;
            if (idx >= ostlink_item_count) break;
            float y = 66.0f + r * 16.0f;
            u32 col = (idx == ostlink_cursor) ? accent : value;
            draw_shared_string_f(8.0f, y, 0.36f, col, "%s%s %.32s [%s]",
                                 (idx == ostlink_now_index) ? "*" : " ",
                                 (idx == ostlink_cursor) ? ">" : " ",
                                 ostlink_items[idx].title, ostlink_items[idx].kind);
        }
    }
    draw_shared_string(8.0f, 214.0f, 0.31f,
                       ostlink_last_error != 0 ? C2D_Color32(255, 110, 110, 255) : label,
                       ostlink_status);
    draw_shared_string(8.0f, 227.0f, 0.33f, title,
                       ostlink_busy ? "B: CANCEL" : "A: PLAY  Y: RELOAD  X: URL  B: BACK");
}

void render_bottom_screen() {
    if (!font_initialized) return;

    if (app_state == STATE_BROWSER) {
        char truncated_dir[64];
        if (strlen(current_dir_path) > 28) {
            snprintf(truncated_dir, sizeof(truncated_dir), "...%s", current_dir_path + strlen(current_dir_path) - 25);
        } else {
            strcpy(truncated_dir, current_dir_path);
        }
        draw_shared_string_f(8.0f, 4.0f, 0.42f, C2D_Color32(255, 255, 255, 255), "MIDI/WAV - %s", truncated_dir);
        draw_shared_string(166.0f, 4.0f, 0.34f, C2D_Color32(120, 220, 255, 255), "[INFO]");
        draw_shared_string(216.0f, 4.0f, 0.34f, col_accent, "[SKIN]");
        draw_shared_string(266.0f, 4.0f, 0.32f, C2D_Color32(100, 255, 150, 255), tr4("[設定]", "[SETTING]", "[设置]", "[설정]"));

        if (urlfetch_status[0]) {
            // URL取得の状態 (実行中・結果) を検索ヒントより優先して出す
            u32 fetch_col = C2D_Color32(255, 255, 255, 255);
            if (urlfetch_status_kind == 2) fetch_col = C2D_Color32(100, 255, 100, 255);
            else if (urlfetch_status_kind == 3) fetch_col = C2D_Color32(255, 110, 110, 255);
            else if (urlfetch_status_kind == 4) fetch_col = C2D_Color32(255, 220, 100, 255);
            draw_shared_string(8.0f, 20.0f, 0.40f, fetch_col, urlfetch_status);
            if (urlfetch_busy && urlfetch_progress >= 0) {
                C2D_DrawRectSolid(8.0f, 33.0f, 0.5f, 3.0f * (float)urlfetch_progress, 3.0f, C2D_Color32(120, 220, 255, 255));
            }
        } else if (strlen(search_query) > 0) {
            draw_shared_string_f(8.0f, 20.0f, 0.40f, C2D_Color32(100, 255, 100, 255), tr4("[検索中: %s]", "[SEARCH: %s]", "[搜索中: %s]", "[검색 중: %s]"), search_query);
        } else {
            draw_shared_string(8.0f, 20.0f, 0.40f, C2D_Color32(150, 150, 150, 255), tr4("X: 検索ワード入力  Y: クリア", "X: Search  Y: Clear", "X: 输入搜索词  Y: 清除", "X: 검색어 입력  Y: 지우기"));
        }

        int start_y = 38;
        int row_h = 16;
        int max_visible = 10;

        if (filtered_file_count == 0) {
            draw_shared_string(10.0f, start_y, 0.45f, C2D_Color32(255, 100, 100, 255), tr4("ファイルが見つかりません。", "No files found.", "未找到文件。", "파일을 찾을 수 없습니다."));
        } else {
            for (int i = 0; i < max_visible; i++) {
                int idx = i + scroll_offset;
                if (idx < filtered_file_count) {
                    float draw_y = start_y + i * row_h;
                    u32 color = C2D_Color32(200, 200, 200, 255);
                    if (idx == selected_file) {
                        color = C2D_Color32(255, 255, 50, 255);
                        draw_shared_string(4.0f, draw_y, 0.45f, color, ">");
                    }
                    char disp_name[MAX_FILENAME + 8];
                    if (filtered_file_list[idx].is_dir) {
                        snprintf(disp_name, sizeof(disp_name), "[DIR] %s", filtered_file_list[idx].name);
                    } else {
                        strncpy(disp_name, filtered_file_list[idx].name, sizeof(disp_name));
                        disp_name[sizeof(disp_name)-1] = '\0';
                    }
                    draw_shared_string(16.0f, draw_y, 0.45f, color, disp_name);
                }
            }
        }

        draw_shared_string(8.0f, 202.0f, 0.36f, C2D_Color32(220, 220, 220, 255), tr4("A:再生 R+X:WAV出力 B:戻る Y:ソート L:URL取得", "A:Play R+X:Export WAV B:Back Y:Sort L:URL", "A:播放 R+X:导出WAV B:返回 Y:排序 L:URL获取", "A:재생 R+X:WAV 내보내기 B:뒤로 Y:정렬 L:URL"));

        const char* mStr = "NORMAL";
        if(current_play_mode == PLAY_REPEAT) mStr = "REPEAT";
        if(current_play_mode == PLAY_RANDOM) mStr = "RANDOM";
        const char* sStr = current_sort_mode == SORT_ABC ? "ABC" : "DATE";
        draw_shared_string_f(8.0f, 214.0f, 0.38f, C2D_Color32(100, 200, 255, 255), "[MODE:%s] [SORT:%s]", mStr, sStr);

    } else if (app_state == STATE_PLAYING) {
        if (show_keyboard && !wav_playback) {
            draw_shared_string(8.0f, 4.0f, 0.45f, C2D_Color32(150, 200, 255, 255), tr4("タッチキーボード演奏モード", "Touch keyboard mode", "触摸键盘演奏模式", "터치 키보드 연주 모드"));
            draw_shared_string(275.0f, 4.0f, 0.40f, C2D_Color32(100, 255, 150, 255), "[MIXER]");
            draw_shared_string_f(8.0f, 20.0f, 0.36f, C2D_Color32(150, 150, 150, 255), tr4("タッチで演奏 (Ch:%2d) X/Y:移調(%+d)", "Touch to play (Ch:%2d) X/Y:Transpose(%+d)", "触摸演奏 (Ch:%2d) X/Y:移调(%+d)", "터치로 연주 (Ch:%2d) X/Y:조옷김(%+d)"), selected_channel + 1, global_transpose);

            float key_y = 35.0f;
            float key_h = 155.0f;
            int base_note = 60 + global_transpose;

            // 白���描画
            bool is_light = (col_bg == C2D_Color32(240, 240, 240, 255));
            u32 kbd_base = is_light ? C2D_Color32(200, 200, 200, 255) : C2D_Color32(50, 50, 50, 255);
            C2D_DrawRectSolid(6.0f, key_y, 0.4f, 308.0f, key_h, kbd_base);
            const int white_offsets[14] = {0, 2, 4, 5, 7, 9, 11, 12, 14, 16, 17, 19, 21, 23};
            for (int i = 0; i < 14; i++) {
                float x = 6.0f + i * 22.0f;
                int note = base_note + white_offsets[i];
                bool active = (kbd_last_note == note);
                u32 color = active ? col_text_sel : (is_light ? C2D_Color32(255, 255, 255, 255) : C2D_Color32(230, 230, 230, 255));
                C2D_DrawRectSolid(x + 1.0f, key_y, 0.41f, 20.0f, key_h, color);
            }

            // 黒鍵描画
            const int black_key_white_indices[10] = {1, 2, 4, 5, 6, 8, 9, 11, 12, 13};
            const int black_offsets[10] = {1, 3, 6, 8, 10, 13, 15, 18, 20, 22};
            for (int i = 0; i < 10; i++) {
                int w_idx = black_key_white_indices[i];
                float x = 6.0f + w_idx * 22.0f - 6.0f;
                int note = base_note + black_offsets[i];
                bool active = (kbd_last_note == note);
                u32 color = active ? col_accent : (is_light ? C2D_Color32(80, 80, 80, 255) : C2D_Color32(30, 30, 30, 255));
                C2D_DrawRectSolid(x, key_y, 0.42f, 12.0f, 95.0f, color);
            }
        } else {
            if (wav_playback) {
                draw_shared_string(8.0f, 4.0f, 0.46f, C2D_Color32(150, 220, 255, 255), "WAV PLAYER");
                draw_shared_string_f(8.0f, 20.0f, 0.36f, C2D_Color32(255, 255, 255, 255),
                                     "%u Hz  %s  16bit PCM",
                                     wav_play_sample_rate, wav_play_channels == 2 ? "STEREO" : "MONO");
            } else {
                draw_shared_string_f(8.0f, 4.0f, 0.42f, C2D_Color32(150, 200, 255, 255), tr4("Tr%d/%d 楽器:%s", "Tr%d/%d Instrument:%s", "Tr%d/%d 乐器:%s", "Tr%d/%d 악기:%s"), selected_track + 1, num_tracks, track_instrument[selected_track]);
                draw_shared_string(275.0f, 4.0f, 0.40f, C2D_Color32(255, 255, 100, 255), "[KBD]");
            int selected_override = track_override[selected_track];
            int selected_ch = track_last_channel[selected_track];
            const char* selected_wname = wave_name(selected_override);
            if (selected_override == WAVE_AUTO && selected_ch == 9) selected_wname = "DRUM KIT";
            draw_shared_string_f(8.0f, 20.0f, 0.35f, C2D_Color32(255, 245, 120, 255),
                                 tr4("音色:%s L+A:楽器 A:ミュート L+SEL:ソロ", "Wave:%s L+A:PICKER A:MUTE L+SEL:SOLO", "音色:%s L+A:乐器 A:静音 L+SEL:独奏", "음색:%s L+A:악기 A:음소거 L+SEL:솔로"), selected_wname);
            }

            if (picker_open) {
                // 楽器ピッカー(選択中トラック専用、カーソル移動で即試聴)
                C2D_DrawRectSolid(14.0f, 26.0f, 0.45f, 292.0f, 170.0f, C2D_Color32(24, 24, 34, 255));
                C2D_DrawRectSolid(14.0f, 26.0f, 0.46f, 292.0f, 2.0f, C2D_Color32(200, 200, 200, 255));
                C2D_DrawRectSolid(14.0f, 194.0f, 0.46f, 292.0f, 2.0f, C2D_Color32(200, 200, 200, 255));
                C2D_DrawRectSolid(14.0f, 26.0f, 0.46f, 2.0f, 170.0f, C2D_Color32(200, 200, 200, 255));
                C2D_DrawRectSolid(304.0f, 26.0f, 0.46f, 2.0f, 170.0f, C2D_Color32(200, 200, 200, 255));
                int pch = track_last_channel[selected_track];
                draw_shared_string_f(22.0f, 30.0f, 0.42f, C2D_Color32(150, 200, 255, 255),
                    tr4("楽器を選ぶ: Tr%d (Ch%d) 現在:%s", "PICK: Tr%d (Ch%d) NOW:%s", "选择乐器: Tr%d (Ch%d) 现在:%s", "악기 선택: Tr%d (Ch%d) 현재:%s"),
                    selected_track + 1, pch >= 0 ? pch + 1 : 0, wave_name(track_override[selected_track]));
                if (wave_edit_open) {
                    // 波形エディタ: 32ステップをバーで表示(入力側と寸法を一致させること)
                    draw_shared_string_f(22.0f, 46.0f, 0.33f, C2D_Color32(255, 245, 120, 255),
                        "STEP %d/32  LEVEL %+d", wave_edit_cursor + 1, user_wave[wave_edit_cursor]);
                    C2D_DrawRectSolid(30.0f, 112.0f, 0.46f, 256.0f, 1.0f, C2D_Color32(90, 90, 110, 255));
                    for (int wi = 0; wi < USER_WAVE_STEPS; wi++) {
                        float bx = 30.0f + wi * 8.0f;
                        int lv = user_wave[wi];
                        if (wi == wave_edit_cursor)
                            C2D_DrawRectSolid(bx - 1.0f, 56.0f, 0.46f, 8.0f, 114.0f, C2D_Color32(80, 70, 16, 255));
                        u32 wcol = (wi == wave_edit_cursor) ? C2D_Color32(255, 255, 50, 255) : C2D_Color32(120, 220, 255, 255);
                        if (lv > 0) C2D_DrawRectSolid(bx, 112.0f - lv * 6.5f, 0.47f, 6.0f, lv * 6.5f, wcol);
                        else if (lv < 0) C2D_DrawRectSolid(bx, 113.0f, 0.47f, 6.0f, -lv * 6.5f, wcol);
                        else C2D_DrawRectSolid(bx, 111.0f, 0.47f, 6.0f, 2.0f, wcol);
                    }
                    draw_shared_string(22.0f, 172.0f, 0.31f, C2D_Color32(255, 200, 120, 255),
                        tr4("十字キー/タッチで描く Y:試し聞き X:ゼロ", "DPAD/TOUCH:DRAW Y:AUDITION X:FLAT", "十字键/触摸:绘制 Y:试听 X:清零", "십자키/터치:그리기 Y:시연 X:0"));
                    draw_shared_string(22.0f, 184.0f, 0.29f, C2D_Color32(140, 140, 140, 255),
                        tr4("A:保存 B:もどす", "A:SAVE B:UNDO", "A:保存 B:撤销", "A:저장 B:되돌리기"));
                } else {
                {
                    static const int tab_w[GENRE_COUNT] = {28, 38, 42, 38, 38, 22, 38};
                    float tx = 22.0f;
                    for (int g = 0; g < GENRE_COUNT; g++) {
                        if (g == picker_genre) {
                            C2D_DrawRectSolid(tx, 44.0f, 0.46f, (float)tab_w[g], 13.0f, C2D_Color32(200, 170, 40, 255));
                            draw_shared_string(tx + 3.0f, 46.5f, 0.28f, C2D_Color32(20, 20, 20, 255), genre_name(g));
                        } else {
                            C2D_DrawRectSolid(tx, 44.0f, 0.46f, (float)tab_w[g], 1.0f, C2D_Color32(90, 90, 110, 255));
                            C2D_DrawRectSolid(tx, 56.0f, 0.46f, (float)tab_w[g], 1.0f, C2D_Color32(90, 90, 110, 255));
                            C2D_DrawRectSolid(tx, 44.0f, 0.46f, 1.0f, 13.0f, C2D_Color32(90, 90, 110, 255));
                            C2D_DrawRectSolid(tx + (float)tab_w[g] - 1.0f, 44.0f, 0.46f, 1.0f, 13.0f, C2D_Color32(90, 90, 110, 255));
                            draw_shared_string(tx + 3.0f, 46.5f, 0.28f, C2D_Color32(170, 170, 180, 255), genre_name(g));
                        }
                        tx += (float)tab_w[g] + 3.0f;
                    }
                }
                {
                    int cnt = genre_count[picker_genre];
                    int rows = (cnt + 1) / 2;
                    float rh = rows > 6 ? 12.0f : 14.0f;
                    for (int ci = 0; ci < cnt; ci++) {
                        int wv = picker_order[genre_start[picker_genre] + ci];
                        float px = 22.0f + (ci % 2) * 142.0f;
                        float py = 62.0f + (ci / 2) * rh;
                        if (ci == picker_cursor) {
                            C2D_DrawRectSolid(px - 3.0f, py - 1.0f, 0.46f, 134.0f, 12.0f, C2D_Color32(70, 60, 10, 255));
                            draw_shared_string_f(px, py, 0.35f, C2D_Color32(255, 255, 50, 255), ">%s", wave_name(wv));
                        } else {
                            draw_shared_string_f(px, py, 0.35f, C2D_Color32(200, 200, 200, 255), " %s", wave_name(wv));
                        }
                    }
                }
                draw_shared_string(22.0f, 172.0f, 0.31f, C2D_Color32(255, 200, 120, 255),
                    tr4("L/R:ジャンル 十字キー:移動 Y:試し聞き", "L/R:GENRE DPAD:MOVE Y:AUDITION", "L/R:类别 十字键:移动 Y:试听", "L/R:장르 십자키:이동 Y:시연"));
                if (picker_order[picker_global_index()] == WAVE_USER) {
                    draw_shared_string(22.0f, 184.0f, 0.29f, C2D_Color32(140, 200, 255, 255),
                        tr4("A:決定 B:もどす X:波形を描く", "A:OK B:CANCEL X:DRAW WAVE", "A:确定 B:取消 X:绘制波形", "A:확인 B:취소 X:파형 그리기"));
                } else {
                    draw_shared_string(22.0f, 184.0f, 0.29f, C2D_Color32(140, 140, 140, 255),
                        tr4("A:決定 B:もどす", "A:OK B:CANCEL", "A:确定 B:取消", "A:확인 B:취소"));
                }
                }
            } else {
            int start_y = 35;
            int row_h = 10;
            int visible_tracks = 16;
            for (int row = 0; row < visible_tracks; row++) {
                int t = track_scroll_offset + row;
                if (t >= num_tracks) break;
                float draw_y = start_y + row * row_h;
                int w_override = track_override[t];
                int track_ch = track_last_channel[t];
                const char* wname = wave_name_short(w_override);
                if (w_override == WAVE_AUTO && track_ch == 9) wname = "DRUM KIT";

                char stat[16] = "";
                if (track_solo[t]) strcpy(stat, "[SOLO]");
                else if (track_mute[t]) strcpy(stat, "[MUTE]");

                u32 color = C2D_Color32(200, 200, 200, 255);
                if (t == selected_track) {
                    color = C2D_Color32(255, 255, 50, 255);
                    draw_shared_string(2.0f, draw_y, 0.35f, color, ">");
                }

                draw_shared_string_f(12.0f, draw_y, 0.35f, color, "Tr%2d  %-9s  V:%3d P:%3d %s",
                                     t + 1, wname, track_volume[t], track_pan[t], stat);
            }
            }
        }

        // シークバー枠
        C2D_DrawRectSolid(40.0f, 198.0f, 0.5f, 240.0f, 4.0f, C2D_Color32(80, 80, 80, 255));
        float progress = total_time_sec > 0 ? (current_time_sec / total_time_sec) : 0;
        if (progress > 1.0f) progress = 1.0f;
        if (progress > 0.0f) {
            C2D_DrawRectSolid(40.0f, 198.0f, 0.5f, progress * 240.0f, 4.0f, C2D_Color32(100, 255, 100, 255));
        }

        // 既存の下画面操作欄へ状態を直接表示し、追加ウィンドウに依存しない。
        const char* bottom_mode = current_play_mode == PLAY_REPEAT ? "LOOP" :
                                  current_play_mode == PLAY_RANDOM ? "SHUFFLE" : "NORMAL";
        if (wav_exporting) {
            int export_percent = total_time_sec > 0.0 ? (int)(current_time_sec * 100.0 / total_time_sec) : 0;
            if (export_percent < 0) export_percent = 0;
            if (export_percent > 100) export_percent = 100;
            draw_shared_string_f(8.0f, 203.0f, 0.31f, C2D_Color32(255, 220, 80, 255),
                                 tr4("WAV出力:%3d%% %llu KB B:中止", "WAV EXPORT:%3d%% %llu KB B:CANCEL", "WAV导出:%3d%% %llu KB B:取消", "WAV 내보내기:%3d%% %llu KB B:중지"),
                                 export_percent, (unsigned long long)(wav_export_data_bytes / 1024));
        } else if (wav_playback) {
            draw_shared_string_f(8.0f, 203.0f, 0.29f, C2D_Color32(180, 230, 255, 255),
                                 "WAV %uHz %s VIEW:%s MODE:%s",
                                 wav_play_sample_rate, wav_play_channels == 2 ? "ST" : "MONO",
                                 get_view_mode_name(top_screen_mode), bottom_mode);
        } else if (global_show_performance_meter) {
            int active_voices = 0;
            for (int o = 0; o < MAX_OSC; o++) {
                if (oscs[o].active && oscs[o].env_state != ENV_IDLE) active_voices++;
            }
            int load_percent = (int)(audio_cpu_load * 100.0f + 0.5f);
            if (load_percent > 999) load_percent = 999;
            u32 status_color = load_percent >= 80 ? C2D_Color32(255, 100, 100, 255) : C2D_Color32(255, 255, 255, 255);
            draw_shared_string_f(8.0f, 203.0f, 0.27f, status_color,
                                 "MODE:%s VIEW:%s V:%d/%d DSP:%d%% PG:%d L+Y:HIDE",
                                 bottom_mode, get_view_mode_name(top_screen_mode),
                                 active_voices, MAX_OSC, load_percent, perf_guard_level());
        } else {
            draw_shared_string_f(8.0f, 203.0f, 0.29f, C2D_Color32(255, 255, 255, 255),
                                 "MODE:%s VIEW:%s METER:OFF L+Y:SHOW",
                                 bottom_mode, get_view_mode_name(top_screen_mode));
        }

        // 320pxを6等分し、すべて同じ幅で描画する。
        const float control_width = 320.0f / 6.0f;
        const char* control_label[6] = {"PREV", "PLAY", "STOP", "NEXT", "MODE", "VIEW"};
        for (int b = 0; b < 6; b++) {
            float bx = b * control_width;
            float bw = control_width;
            u32 border = C2D_Color32(245, 245, 245, 255);
            C2D_DrawRectSolid(bx + 1.0f, 214.0f, 0.0f, bw - 2.0f, 1.0f, border);
            C2D_DrawRectSolid(bx + 1.0f, 238.0f, 0.0f, bw - 2.0f, 1.0f, border);
            C2D_DrawRectSolid(bx + 1.0f, 214.0f, 0.0f, 1.0f, 25.0f, border);
            C2D_DrawRectSolid(bx + bw - 2.0f, 214.0f, 0.0f, 1.0f, 25.0f, border);
            draw_shared_string_raw(bx + 15.0f, 221.0f, 0.31f, C2D_Color32(0, 0, 0, 255), control_label[b]);
            draw_shared_string_raw(bx + 14.0f, 220.0f, 0.31f, C2D_Color32(255, 255, 255, 255), control_label[b]);
        }
    } else if (app_state == STATE_SETTINGS) {
        render_settings_screen();
    } else if (app_state == STATE_VERSION_INFO) {
        render_version_info_screen();
    } else if (app_state == STATE_THEMES) {
        render_themes_screen();
    } else if (app_state == STATE_SECRET) {
        render_secret_screen();
    } else if (app_state == STATE_OSTLINK) {
        render_ostlink_screen();
    } else if (app_state == STATE_LOADING) {
        render_loading_screen();
    }

}

// --- ファイル関連 ---
int compare_abc(const void* a, const void* b) {
    return strcasecmp(((const FileEntry*)a)->name, ((const FileEntry*)b)->name);
}

// --- 分割実行可能な挿入ソート（ソート中に進捗バーを出すため） ---
// file_listを並び替える。
int sort_step_i = 1; // 挿入ソートの外側インデックス

void sort_file_list_start() {
    sort_step_i = 1;
    loading_progress = 0.0f;
}

// max_steps回分の比較・移動を実行する。ソート完了したらtrueを返す。
bool sort_file_list_step(int max_steps) {
    if (file_count <= 1) return true;

    FileEntry tmp;
    int steps_done = 0;

    while (sort_step_i < file_count && steps_done < max_steps) {
        tmp = file_list[sort_step_i];
        int j = sort_step_i - 1;

        while (j >= 0) {
            int should_move = 0;
            FileEntry a = file_list[j];
            FileEntry b = tmp;

            // ".." は常に最上位
            if (strcmp(a.name, "..") == 0) {
                should_move = 0;
            } else if (strcmp(b.name, "..") == 0) {
                should_move = 1;
            } else if (a.is_dir && !b.is_dir) {
                should_move = 0; // ディレクトリaが上
            } else if (!a.is_dir && b.is_dir) {
                should_move = 1; // ディレクトリbを上に持ってくる
            } else {
                // 同種タイプ同士のソート
                if (current_sort_mode == SORT_ABC) {
                    should_move = strcasecmp(a.name, b.name) > 0;
                } else {
                    // 更新日時が新しい順（降順）
                    should_move = a.mtime < b.mtime;
                }
            }

            if (!should_move) break;

            file_list[j + 1] = file_list[j];
            j--;
            steps_done++;
            if (steps_done >= max_steps) break;
        }
        file_list[j + 1] = tmp;
        sort_step_i++;
        steps_done++;
    }

    loading_progress = (float)sort_step_i / (float)file_count;
    if (loading_progress > 1.0f) loading_progress = 1.0f;

    return sort_step_i >= file_count;
}

// 互換性のための一括版（即座にソートしたい場面用）
void sort_file_list() {
    sort_file_list_start();
    while (!sort_file_list_step(100000)) { }
}

void scan_midi_folder() {
    file_count = 0; selected_file = 0; scroll_offset = 0;
    search_query[0] = '\0'; 
    
    // ルートフォルダ(sdmc:/midi)以外なら親へ戻るための ".." を先頭に追加
    if (strcmp(current_dir_path, "sdmc:/midi") != 0 && strcmp(current_dir_path, "sdmc:/midi/") != 0) {
        strncpy(file_list[file_count].name, "..", MAX_FILENAME - 1);
        file_list[file_count].name[MAX_FILENAME - 1] = '\0';
        file_list[file_count].is_dir = true;
        file_list[file_count].mtime = 0;
        file_count++;
    }

    DIR *dir = opendir(current_dir_path);
    if (dir) {
        struct dirent *ent;
        struct stat st;
        char full_path[512];
        while ((ent = readdir(dir)) != NULL && file_count < MAX_FILES) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;

            size_t dir_len = strlen(current_dir_path);
            size_t name_len = strnlen(ent->d_name, MAX_FILENAME - 1);
            bool needs_slash = dir_len > 0 && current_dir_path[dir_len - 1] != '/';
            if (dir_len + (needs_slash ? 1u : 0u) + name_len + 1u > sizeof(full_path)) continue;
            memcpy(full_path, current_dir_path, dir_len);
            size_t path_pos = dir_len;
            if (needs_slash) full_path[path_pos++] = '/';
            memcpy(full_path + path_pos, ent->d_name, name_len);
            full_path[path_pos + name_len] = '\0';
            bool is_directory = false;
            time_t mtime = 0;
            if (stat(full_path, &st) == 0) {
                is_directory = S_ISDIR(st.st_mode);
                mtime = st.st_mtime;
            }

            if (is_directory || filename_ext_is(ent->d_name, ".mid") ||
                filename_ext_is(ent->d_name, ".midi") || filename_ext_is(ent->d_name, ".wav") ||
                filename_ext_is(ent->d_name, ".mp3")) {
                memcpy(file_list[file_count].name, ent->d_name, name_len);
                file_list[file_count].name[name_len] = '\0';
                file_list[file_count].is_dir = is_directory;
                file_list[file_count].mtime = mtime;
                file_count++;
            }
        }
        closedir(dir);
    }
    sort_file_list();
    filter_file_list(); 
}

void go_parent_dir() {
    if (strcmp(current_dir_path, "sdmc:/midi") == 0 || strcmp(current_dir_path, "sdmc:/midi/") == 0) {
        return;
    }
    int len = strlen(current_dir_path);
    if (current_dir_path[len - 1] == '/') {
        current_dir_path[len - 1] = '\0';
    }
    char *last_slash = strrchr(current_dir_path, '/');
    if (last_slash != NULL) {
        *last_slash = '\0';
    }
    scan_midi_folder();
    selected_file = 0;
    scroll_offset = 0;
    needs_draw = true;
}

// ソートをロード画面（進捗バー）付きで開始する
void start_sort_with_loading() {
    sort_file_list_start();
    loading_progress = 0.0f;
    loading_kind = LOADING_SORT;
    strncpy(loading_filename, current_sort_mode == SORT_ABC ? "ABC順" : "更新日時順", MAX_FILENAME - 1);
    loading_filename[MAX_FILENAME - 1] = '\0';
    app_state = STATE_LOADING;
}

// STATE_LOADING中に毎フレーム呼ぶ汎用ディスパッチ。完了したらtrueを��す。
bool update_loading_step() {
    if (loading_kind == LOADING_SORT) {
        // mtimeはキャッシュ済みなのでI/Oは発生しないが、バーが見えるよう
        // ファイル数に応じて控えめなステップ数にする
        int base_steps = 20;
        int scaled_steps = file_count / 10;
        const int SORT_STEPS_PER_FRAME = (scaled_steps > base_steps) ? scaled_steps : base_steps;
        bool done = sort_file_list_step(SORT_STEPS_PER_FRAME);
        if (done) {
            filter_file_list();
            loading_progress = 1.0f;
            app_state = STATE_BROWSER;
            return true;
        }
        return false;
    } else {
        return update_loading_step_midi();
    }
}

// --- メイン処理 ---
int main(int argc, char **argv) {
    (void)argc; (void)argv;

    for(int i = 0; i < LUT_SIZE; i++) {
        sine_lut[i] = sinf(2.0f * 3.14159265f * i / LUT_SIZE);
    }

    gfxInitDefault();
    gfxSet3D(true);
    
    // citro3d と citro2d の初期化
    C3D_Init(80000); // 新バージョンのC3D_DEFAULT_LIMIT未定義を回避
    C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
    C2D_Prepare();

    // 同梱フォント用の romfs。ROMFS 未有効なビルドでは失敗するだけで影響はない
    romfsInit();

    // レンダーターゲット生成
    top_target = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    top_right_target = C2D_CreateScreenTarget(GFX_TOP, GFX_RIGHT);
    btm_target = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);

    // 共有フォントのロード（失敗してもデフォルトフォントで続行）
    if (R_SUCCEEDED(fontEnsureMapped())) {
        system_font = C2D_FontLoadSystem(0);
    }
    // 起動直後の時点で中国語・韓国語の字形が出せるかを調べておく
    update_language_font_availability(system_font);
    // 立体視では上画面テキストを左右2回生成するため、下画面分も残る容量に増やす。
    g_text_buf = C2D_TextBufNew(65536);
    font_initialized = (g_text_buf != NULL);

    aptSetSleepAllowed(false);
    srand(time(NULL));

    for(int i=0; i<MAX_STARS; i++) {
        stars[i].x = (float)((rand() % 400) - 200);
        stars[i].y = (float)((rand() % 240) - 120);
        stars[i].z = (float)(rand() % 1000 + 1);
        int br = (rand() % 155) + 100;
        stars[i].color = C2D_Color32(br, (u8)(br * 0.95f), (u8)(br * 0.90f), 255);
    }

    ndspInit();
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, SAMPLE_RATE);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);

    s16* audioBuffer = (s16*)linearAlloc(BUF_SIZE * NUM_AUDIO_BUFS * 2 * sizeof(s16));
    s16* current_draw_buf = audioBuffer; 
    ndspWaveBuf waveBuf[NUM_AUDIO_BUFS];

    for(int i = 0; i < NUM_AUDIO_BUFS; i++) {
        memset(&waveBuf[i], 0, sizeof(ndspWaveBuf));
        waveBuf[i].data_vaddr = &audioBuffer[i * BUF_SIZE * 2];
        waveBuf[i].nsamples = BUF_SIZE;
        waveBuf[i].status = NDSP_WBUF_DONE;
    }

    reset_track_settings();
    scan_midi_folder();
    if (R_SUCCEEDED(ptmuInit())) {
        ptmu_available = true;
        ptmuExit();
    } else {
        ptmu_available = false;
    }
    detect_system_language();
    load_config();
    load_user_wave();
    apply_language_font();
    bg_top_sheet = C2D_SpriteSheetLoadFromMem(bg_top_t3x, bg_top_t3x_size);
    bg_bottom_sheet = C2D_SpriteSheetLoadFromMem(bg_bottom_t3x, bg_bottom_t3x_size);
    aero_top_sheet = C2D_SpriteSheetLoadFromMem(aero_top_t3x, aero_top_t3x_size);
    aero_bottom_sheet = C2D_SpriteSheetLoadFromMem(aero_bottom_t3x, aero_bottom_t3x_size);
    industrial_top_sheet = C2D_SpriteSheetLoadFromMem(industrial_top_t3x, industrial_top_t3x_size);
    industrial_bottom_sheet = C2D_SpriteSheetLoadFromMem(industrial_bottom_t3x, industrial_bottom_t3x_size);
    dmg_top_sheet = C2D_SpriteSheetLoadFromMem(dmg_top_t3x, dmg_top_t3x_size);
    dmg_bottom_sheet = C2D_SpriteSheetLoadFromMem(dmg_bottom_t3x, dmg_bottom_t3x_size);
    hakodate_day_sheet = C2D_SpriteSheetLoadFromMem(hakodate_day_t3x, hakodate_day_t3x_size);
    hakodate_sunset_sheet = C2D_SpriteSheetLoadFromMem(hakodate_sunset_t3x, hakodate_sunset_t3x_size);
    hakodate_night_sheet = C2D_SpriteSheetLoadFromMem(hakodate_night_t3x, hakodate_night_t3x_size);
    ostlink_logo_sheet = C2D_SpriteSheetLoadFromMem(ostlink_logo_t3x, ostlink_logo_t3x_size);
    clear_pianoroll();
    needs_draw = true; 

    while (aptMainLoop()) {
        hidScanInput();
        audition_tick();
        u32 kDown = hidKeysDown();
        u32 kHeld = hidKeysHeld();
        if (update_system_status()) needs_draw = true;
        service_completion_notification();
        touchPosition touch;
        hidTouchRead(&touch);
        
        if (kDown != 0) {
            if ((kDown & (kDown - 1)) == 0) {
                static u32 key_history[10] = {0};
                for (int i = 0; i < 9; i++) {
                    key_history[i] = key_history[i + 1];
                }
                key_history[9] = kDown;

                uint32_t h = 2166136261u;
                for (int i = 0; i < 10; i++) {
                    h ^= key_history[i];
                    h *= 16777619u;
                }

                if (h == 0x3b0e6b9d) {
                    memset(key_history, 0, sizeof(key_history));
                    app_state = STATE_SECRET;
                    secret_cursor = 0;
                    needs_draw = true;
                }
            }
        }

        if (kDown & KEY_START) {
            if (wav_exporting) finish_wav_export(true);
            break;
        }

        static int lock_timer = 0;
        if ((kHeld & KEY_L) && (kHeld & KEY_R)) {
            lock_timer++;
            if (lock_timer == 30) { 
                is_key_locked = !is_key_locked;
                needs_draw = true;
            }
        } else {
            lock_timer = 0;
        }

        if (is_key_locked) {
            kDown = 0;
            kHeld = 0;
            touch.px = 0;
            touch.py = 0;
        } else if ((kHeld & KEY_L) && (kHeld & KEY_R)) {
            kDown &= ~(KEY_L | KEY_R);
        }

        // 十字キー上下の長押しリピート。
        // 約0.3秒後から約0.07秒ごとに、通常の押下と同じKEY_DUP/DDOWNを発生させる。
        static int dpad_up_hold_frames = 0;
        static int dpad_down_hold_frames = 0;
        const int DPAD_REPEAT_DELAY = 18;
        const int DPAD_REPEAT_INTERVAL = 4;

        if (kHeld & KEY_DUP) {
            dpad_up_hold_frames++;
            if (dpad_up_hold_frames > DPAD_REPEAT_DELAY &&
                (dpad_up_hold_frames - DPAD_REPEAT_DELAY) % DPAD_REPEAT_INTERVAL == 0) {
                kDown |= KEY_DUP;
            }
        } else {
            dpad_up_hold_frames = 0;
        }

        if (kHeld & KEY_DDOWN) {
            dpad_down_hold_frames++;
            if (dpad_down_hold_frames > DPAD_REPEAT_DELAY &&
                (dpad_down_hold_frames - DPAD_REPEAT_DELAY) % DPAD_REPEAT_INTERVAL == 0) {
                kDown |= KEY_DDOWN;
            }
        } else {
            dpad_down_hold_frames = 0;
        }

        static int vol_timer = 0;
        if (kHeld & KEY_CPAD_UP) {
            if (vol_timer == 0 || (vol_timer > 20 && vol_timer % 5 == 0)) {
                global_master_volume += 5;
                if (global_master_volume > 100) global_master_volume = 100;
                needs_draw = true;
            }
            vol_timer++;
        } else if (kHeld & KEY_CPAD_DOWN) {
            if (vol_timer == 0 || (vol_timer > 20 && vol_timer % 5 == 0)) {
                global_master_volume -= 5;
                if (global_master_volume < 0) global_master_volume = 0;
                needs_draw = true;
            }
            vol_timer++;
        } else {
            if (vol_timer > 0) save_config(); 
            vol_timer = 0;
        }

        // サークルパッド左右で10秒クイックシーク。
        // 長押し時は約0.5秒後から約0.25秒ごとに繰り返す。
        static int quick_seek_hold_frames = 0;
        static int quick_seek_last_dir = 0;
        int quick_seek_dir = 0;
        if ((kHeld & KEY_CPAD_LEFT) && !(kHeld & KEY_CPAD_RIGHT)) quick_seek_dir = -1;
        if ((kHeld & KEY_CPAD_RIGHT) && !(kHeld & KEY_CPAD_LEFT)) quick_seek_dir = 1;

        if (app_state == STATE_PLAYING && !wav_exporting && quick_seek_dir != 0) {
            if (quick_seek_dir != quick_seek_last_dir) quick_seek_hold_frames = 0;
            if (quick_seek_hold_frames == 0 ||
                (quick_seek_hold_frames > 30 && quick_seek_hold_frames % 15 == 0)) {
                seek_current_audio(current_time_sec + quick_seek_dir * 10.0);
                needs_draw = true;
            }
            quick_seek_hold_frames++;
            quick_seek_last_dir = quick_seek_dir;
        } else {
            quick_seek_hold_frames = 0;
            quick_seek_last_dir = 0;
        }

        int prev_state = app_state;

        if (app_state == STATE_BROWSER) {
            // URL取得の完了を受け取る (成功時は一覧を更新して保存ファイルを選ぶ)
            {
                int fetch_result = urlfetch_take_result();
                if (fetch_result == 1) {
                    char saved[256];
                    snprintf(saved, sizeof(saved), "%s", urlfetch_saved_name);
                    scan_midi_folder();
                    for (int i = 0; i < filtered_file_count; i++) {
                        if (!filtered_file_list[i].is_dir &&
                            strcmp(filtered_file_list[i].name, saved) == 0) {
                            selected_file = i;
                            if (selected_file < scroll_offset ||
                                selected_file >= scroll_offset + 10) {
                                scroll_offset = selected_file;
                            }
                            break;
                        }
                    }
                    needs_draw = true;
                } else if (fetch_result != 0) {
                    needs_draw = true;
                }
            }
            if (urlfetch_busy) {
                // 取得中は B のキャンセルだけ受け付ける
                if (kDown & KEY_B) urlfetch_request_cancel();
                needs_draw = true;
            } else {
            // 取得結果の表示は、次のキー操作で消す
            if (urlfetch_status[0] && kDown) {
                urlfetch_status[0] = '\0';
                urlfetch_status_kind = 0;
            }
            if (kDown & KEY_DDOWN) {
                selected_file++; 
                if (selected_file >= filtered_file_count) selected_file = filtered_file_count - 1;
                if (selected_file >= scroll_offset + 10) scroll_offset++; 
                needs_draw = true;
            }
            if (kDown & KEY_DUP) {
                selected_file--; 
                if (selected_file < 0) selected_file = 0;
                if (selected_file < scroll_offset) scroll_offset--; 
                needs_draw = true;
            }
            if ((kDown & KEY_A) && filtered_file_count > 0) {
                if (filtered_file_list[selected_file].is_dir) {
                    if (strcmp(filtered_file_list[selected_file].name, "..") == 0) {
                        go_parent_dir();
                    } else {
                        snprintf(current_dir_path + strlen(current_dir_path), 
                                 sizeof(current_dir_path) - strlen(current_dir_path), 
                                 "/%s", filtered_file_list[selected_file].name);
                        scan_midi_folder();
                        selected_file = 0;
                        scroll_offset = 0;
                        needs_draw = true;
                    }
                } else {
                    load_audio_file(filtered_file_list[selected_file].name);
                    selected_channel = 0;
                    selected_track = 0;
                    track_scroll_offset = 0;
                }
            }
            if (kDown & KEY_B) { go_parent_dir(); }
            if (kDown & KEY_Y) {
                if (strlen(search_query) > 0) {
                    search_query[0] = '\0';
                    filter_file_list();
                    selected_file = 0;
                    scroll_offset = 0;
                    needs_draw = true;
                } else {
                    current_sort_mode = (current_sort_mode + 1) % 2;
                    start_sort_with_loading();
                    needs_draw = true;
                }
            }
            
            if ((kHeld & KEY_R) && (kDown & KEY_X) && filtered_file_count > 0 &&
                !filtered_file_list[selected_file].is_dir &&
                (filename_ext_is(filtered_file_list[selected_file].name, ".mid") ||
                 filename_ext_is(filtered_file_list[selected_file].name, ".midi"))) {
                if (start_wav_export(filtered_file_list[selected_file].name)) {
                    selected_channel = 0;
                    selected_track = 0;
                    track_scroll_offset = 0;
                    needs_draw = true;
                }
            } else if (kDown & KEY_X) {
                open_search_keyboard();
            }

            if (kDown & KEY_L) {
                open_url_fetch_keyboard();
            }

            if (kDown & KEY_SELECT) {
                app_state = STATE_VERSION_INFO;
                needs_draw = true;
            }

            if (kDown & KEY_TOUCH) {
                if (touch.py < 24 && touch.px >= 160 && touch.px < 210) {
                    app_state = STATE_VERSION_INFO;
                    needs_draw = true;
                } else if (touch.py < 24 && touch.px >= 210 && touch.px < 260) {
                    app_state = STATE_THEMES;
                    theme_cursor = global_current_theme;
                    needs_draw = true;
                } else if (touch.py < 24 && touch.px >= 260) {
                    settings_return_state = STATE_BROWSER;
                    app_state = STATE_SETTINGS;
                    settings_cursor = 0;
                    settings_scroll_offset = 0;
                    needs_draw = true;
                } else if (touch.py >= 200) {
                    if (touch.px < 160) {
                        open_search_keyboard();
                    } else {
                        search_query[0] = '\0';
                        filter_file_list();
                        selected_file = 0;
                        scroll_offset = 0;
                        needs_draw = true;
                    }
                }
            }
            } // urlfetch 実行中でない場合の通常入力はここまで
        } else if (app_state == STATE_PLAYING) {
            bool settings_changed = false; 
            if (picker_open) {
                if (wave_edit_open) {
                    if (kDown & KEY_DLEFT)  wave_edit_cursor = (wave_edit_cursor + USER_WAVE_STEPS - 1) % USER_WAVE_STEPS;
                    if (kDown & KEY_DRIGHT) wave_edit_cursor = (wave_edit_cursor + 1) % USER_WAVE_STEPS;
                    if (kDown & KEY_DUP)   { if (user_wave[wave_edit_cursor] < 7)  user_wave[wave_edit_cursor]++; }
                    if (kDown & KEY_DDOWN) { if (user_wave[wave_edit_cursor] > -8) user_wave[wave_edit_cursor]--; }
                    if (kDown & KEY_X) { memset(user_wave, 0, sizeof(user_wave)); }
                    if (kDown & KEY_Y) audition_play(selected_track);
                    if (kHeld & KEY_TOUCH) {
                        if (touch.px >= 26 && touch.px < 290 && touch.py >= 44 && touch.py < 176) {
                            int col = (touch.px - 30) / 8;
                            if (col < 0) col = 0;
                            if (col > 31) col = 31;
                            int lv = (int)((112.0f - touch.py) / 6.5f + (touch.py <= 112 ? 0.5f : -0.5f));
                            if (lv > 7) lv = 7;
                            if (lv < -8) lv = -8;
                            user_wave[col] = (int8_t)lv;
                            wave_edit_cursor = col;
                        }
                    }
                    if (kDown & KEY_A) { save_user_wave(); wave_edit_open = false; }
                    if (kDown & KEY_B) { memcpy(user_wave, user_wave_backup, sizeof(user_wave)); wave_edit_open = false; }
                    needs_draw = true;
                } else {
                bool moved = false;
                int gcnt = genre_count[picker_genre];
                if (kDown & KEY_DLEFT)  { picker_cursor = (picker_cursor + gcnt - 1) % gcnt; moved = true; }
                if (kDown & KEY_DRIGHT) { picker_cursor = (picker_cursor + 1) % gcnt; moved = true; }
                if (kDown & KEY_DUP)    { picker_cursor = (picker_cursor + gcnt - 2) % gcnt; moved = true; }
                if (kDown & KEY_DDOWN)  { picker_cursor = (picker_cursor + 2) % gcnt; moved = true; }
                if (kDown & KEY_L) { picker_genre = (picker_genre + GENRE_COUNT - 1) % GENRE_COUNT; if (picker_cursor >= genre_count[picker_genre]) picker_cursor = genre_count[picker_genre] - 1; moved = true; }
                if (kDown & KEY_R) { picker_genre = (picker_genre + 1) % GENRE_COUNT; if (picker_cursor >= genre_count[picker_genre]) picker_cursor = genre_count[picker_genre] - 1; moved = true; }
                if (moved && picker_order[picker_global_index()] != track_override[selected_track]) {
                    track_override[selected_track] = picker_order[picker_global_index()];
                    update_active_oscs(selected_track);
                }
                if (kDown & KEY_A) {
                    picker_open = false;
                    save_midi_settings(filtered_file_list[selected_file].name);
                }
                if (kDown & KEY_B) {
                    track_override[selected_track] = picker_original;
                    update_active_oscs(selected_track);
                    picker_open = false;
                }
                if (kDown & KEY_Y) audition_play(selected_track);
                if ((kDown & KEY_X) && picker_order[picker_global_index()] == WAVE_USER) {
                    memcpy(user_wave_backup, user_wave, sizeof(user_wave));
                    wave_edit_open = true;
                    wave_edit_cursor = 0;
                }
                needs_draw = true;
                }
            } else {

            if (wav_exporting) {
                if (kDown & KEY_B) {
                    finish_wav_export(true);
                    stop_midi();
                    app_state = STATE_BROWSER;
                    needs_draw = true;
                }
                // 書き出し中はシークや曲変更でWAVが壊れないよう、キャンセル以外を無効化。
                kDown = 0;
                kHeld = 0;
                touch.px = 0;
                touch.py = 0;
            } else if (kDown & KEY_B) {
                if (g_follow_dl) { ostlink_cancel(); g_follow_dl = false; }
                stop_midi();
                app_state = ostlink_playing ? STATE_OSTLINK : STATE_BROWSER;
            }
            if (kDown & KEY_SELECT && !(kHeld & KEY_L)) {
                settings_return_state = STATE_PLAYING;
                app_state = STATE_SETTINGS;
                settings_cursor = 0;
                settings_scroll_offset = 0;
                needs_draw = true;
            }
            
            // --- キーボードのタッチ演奏処理 (kHeldで毎フレーム監視) ---
            if (show_keyboard) {
                if ((kHeld & KEY_TOUCH) && touch.py < 195) {
                    int note = get_touch_note(touch.px, touch.py);
                    if (note != kbd_last_note) {
                        if (kbd_last_note != -1) {
                            note_off(-1, selected_channel, kbd_last_note);
                        }
                        if (note != -1) {
                            note_on(-1, selected_channel, note, 100);
                        }
                        kbd_last_note = note;
                        needs_draw = true;
                    }
                } else {
                    if (kbd_last_note != -1) {
                        note_off(-1, selected_channel, kbd_last_note);
                        kbd_last_note = -1;
                        needs_draw = true;
                    }
                }
            }

            if (kDown & KEY_TOUCH) {
                if (!wav_playback && touch.py < 30 && touch.px >= 270) {
                    show_keyboard = !show_keyboard;
                    if (kbd_last_note != -1) {
                        note_off(-1, selected_channel, kbd_last_note);
                        kbd_last_note = -1;
                    }
                    needs_draw = true;
                } else if (touch.py >= 195 && touch.py <= 212) {
                    if (touch.py <= 204 && touch.px >= 100) {
                        if (touch.px < 210) {
                            cycle_top_screen_mode();
                            needs_draw = true;
                        } else {
                            global_delay_enabled = !global_delay_enabled;
                            if (!global_delay_enabled) {
                                memset(delay_buf_L, 0, sizeof(delay_buf_L));
                                memset(delay_buf_R, 0, sizeof(delay_buf_R));
                                delay_ptr = 0;
                            }
                            save_config();
                            needs_draw = true;
                        }
                    } else if (touch.py > 204 && touch.px >= 40 && touch.px <= 280) {
                        double target = total_time_sec * ((touch.px - 40.0) / 240.0);
                        if (target < 0) target = 0;
                        if (target > total_time_sec) target = total_time_sec;
                        seek_current_audio(target);
                        needs_draw = true;
                    }
                } else if (touch.py > 212) {
                    // 描画と同じ6等分式でタッチ対象を決定する。
                    int control_button = (touch.px * 6) / 320;
                    if (control_button < 0) control_button = 0;
                    if (control_button > 5) control_button = 5;
                    if (control_button == 0) { // PREV
                        if (!ostlink_playing) {  // リンク再生中はローカル一覧へ飛ばない
                            selected_file--; if(selected_file < 0) selected_file = filtered_file_count - 1;
                            paused = false;
                            load_audio_file(filtered_file_list[selected_file].name); needs_draw = true;
                        }
                    } else if (control_button == 1) { // PLAY / PAUSE
                        paused = !paused;
                        needs_draw = true;
                    } else if (control_button == 2) { // STOP
                        if (g_follow_dl) { ostlink_cancel(); g_follow_dl = false; }
                        stop_midi(); paused = false; app_state = ostlink_playing ? STATE_OSTLINK : STATE_BROWSER;
                    } else if (control_button == 3) { // NEXT
                        if (!ostlink_playing) {  // リンク再生中はローカル一覧へ飛ばない
                            selected_file++; if(selected_file >= filtered_file_count) selected_file = 0;
                            paused = false;
                            load_audio_file(filtered_file_list[selected_file].name); needs_draw = true;
                        }
                    } else if (control_button == 4) { // MODE (NORMAL / REPEAT / RANDOM)
                        current_play_mode = (current_play_mode + 1) % 3; needs_draw = true;
                    } else { // VIEW (OSC / METER / STARS / PIANO / CUBE / SPECT / INFO)
                        cycle_top_screen_mode(); needs_draw = true;
                    }
                }
            }
            
            if (kHeld & KEY_L) {
                if (kDown & KEY_SELECT) { track_solo[selected_track] = !track_solo[selected_track]; needs_draw = true; settings_changed = true; }
                if (kDown & KEY_A && !wav_playback && num_tracks > 0) {
                    picker_open = true;
                    picker_original = track_override[selected_track];
                    picker_cursor = 0;
                    picker_genre = 0;
                    picker_set_from_wave(picker_original);
                    needs_draw = true;
                }
                if (kDown & KEY_Y) {
                    global_show_performance_meter = !global_show_performance_meter;
                    save_config();
                    needs_draw = true;
                }
                if (kDown & KEY_DLEFT) {
                    track_pan[selected_track] -= 4;
                    if (track_pan[selected_track] < 0) track_pan[selected_track] = 0;
                    needs_draw = true; settings_changed = true;
                }
                if (kDown & KEY_DRIGHT) {
                    track_pan[selected_track] += 4;
                    if (track_pan[selected_track] > 127) track_pan[selected_track] = 127;
                    needs_draw = true; settings_changed = true;
                }
            } else if (kHeld & KEY_R) {
                if (kDown & KEY_DLEFT) {
                    track_volume[selected_track] -= 4;
                    if (track_volume[selected_track] < 0) track_volume[selected_track] = 0;
                    needs_draw = true; settings_changed = true;
                }
                if (kDown & KEY_DRIGHT) {
                    track_volume[selected_track] += 4;
                    if (track_volume[selected_track] > 127) track_volume[selected_track] = 127;
                    needs_draw = true; settings_changed = true;
                }
            } else {
                if (kDown & KEY_L) { global_tempo_scale -= 0.1f; if (global_tempo_scale < 0.1f) global_tempo_scale = 0.1f; needs_draw = true; settings_changed = true; }
                if (kDown & KEY_R) { global_tempo_scale += 0.1f; if (global_tempo_scale > 3.0f) global_tempo_scale = 3.0f; needs_draw = true; settings_changed = true; }
                if (kDown & KEY_Y) { global_transpose--; update_all_oscs_freq(); needs_draw = true; settings_changed = true; }
                if (kDown & KEY_X) { global_transpose++; update_all_oscs_freq(); needs_draw = true; settings_changed = true; }
                
                if (kDown & KEY_A) { track_mute[selected_track] = !track_mute[selected_track]; needs_draw = true; settings_changed = true; }
                
                if (kDown & KEY_DLEFT) {
                    step_track_override(selected_track, -1);
                    update_active_oscs(selected_track); needs_draw = true; settings_changed = true;
                }
                if (kDown & KEY_DRIGHT) {
                    step_track_override(selected_track, 1);
                    update_active_oscs(selected_track); needs_draw = true; settings_changed = true;
                }
            }
            
            if (kDown & KEY_DUP) {
                selected_track--;
                if (selected_track < 0) selected_track = num_tracks > 0 ? num_tracks - 1 : 0;
                if (selected_track < track_scroll_offset) track_scroll_offset = selected_track;
                if (selected_track >= track_scroll_offset + 16) track_scroll_offset = selected_track - 15;
                if (num_tracks > 0 && track_last_channel[selected_track] >= 0) selected_channel = track_last_channel[selected_track];
                needs_draw = true;
            }
            if (kDown & KEY_DDOWN) {
                selected_track++;
                if (selected_track >= num_tracks) selected_track = 0;
                if (selected_track < track_scroll_offset) track_scroll_offset = selected_track;
                if (selected_track >= track_scroll_offset + 16) track_scroll_offset = selected_track - 15;
                if (num_tracks > 0 && track_last_channel[selected_track] >= 0) selected_channel = track_last_channel[selected_track];
                needs_draw = true;
            }

            if (settings_changed) {
                save_midi_settings(filtered_file_list[selected_file].name);
            }
            }


        } else if (app_state == STATE_SETTINGS) {
            ui_warn_beep_tick();
            if (gm128_gate_frames != 0) {
                // [v2.3.2] GM128 warning gate captures all settings input:
                // B cancels anytime; A applies only after the 3 s countdown.
                needs_draw = true;
                if (kDown & KEY_B) {
                    ui_warn_beep_stop();
                    gm128_gate_frames = 0;
                } else if (gm128_gate_frames > 0) {
                    gm128_gate_frames--;
                    if (gm128_gate_frames == 120 || gm128_gate_frames == 60) ui_warn_beep(81);
                    if (gm128_gate_frames == 0) { gm128_gate_frames = -1; ui_warn_beep(88); }
                } else if (kDown & KEY_A) {
                    global_auto_style = 4;
                    ui_warn_beep_stop();
                    gm128_gate_frames = 0;
                }
                kDown = 0;
            }
            if (kDown & KEY_B) {
                save_config();
                app_state = settings_return_state;
                needs_draw = true;
            }
            const int settings_visible_items = 8;
            if (kDown & KEY_DUP) {
                settings_cursor--;
                if (settings_cursor < 0) settings_cursor = SETTINGS_ITEM_COUNT - 1;
                if (settings_cursor < settings_scroll_offset) settings_scroll_offset = settings_cursor;
                if (settings_cursor >= settings_scroll_offset + settings_visible_items) settings_scroll_offset = settings_cursor - settings_visible_items + 1;
                needs_draw = true;
            }
            if (kDown & KEY_DDOWN) {
                settings_cursor++;
                if (settings_cursor >= SETTINGS_ITEM_COUNT) settings_cursor = 0;
                if (settings_cursor < settings_scroll_offset) settings_scroll_offset = settings_cursor;
                if (settings_cursor >= settings_scroll_offset + settings_visible_items) settings_scroll_offset = settings_cursor - settings_visible_items + 1;
                needs_draw = true;
            }
            int dir = 0;
            if (kDown & KEY_DLEFT)  dir = -1;
            if (kDown & KEY_DRIGHT) dir =  1;
            if (dir != 0) {
                needs_draw = true;
                switch (settings_cursor) {
                    case 0: // Language
                        global_language += dir;
                        if (global_language < LANGUAGE_AUTO) global_language = LANGUAGE_LAST;
                        if (global_language > LANGUAGE_LAST) global_language = LANGUAGE_AUTO;
                        apply_language_font();
                        break;
                    case 1: // Master Volume
                        global_master_volume += dir * 5;
                        if (global_master_volume < 0) global_master_volume = 0;
                        if (global_master_volume > 100) global_master_volume = 100;
                        break;
                    case 2: // Delay ON/OFF
                        global_delay_enabled = !global_delay_enabled;
                        if (!global_delay_enabled) {
                            memset(delay_buf_L, 0, sizeof(delay_buf_L));
                            memset(delay_buf_R, 0, sizeof(delay_buf_R));
                            delay_ptr = 0;
                        }
                        break;
                    case 3: // Delay Feedback
                        global_delay_feedback += dir * 0.05f;
                        if (global_delay_feedback < 0.0f) global_delay_feedback = 0.0f;
                        if (global_delay_feedback > 0.95f) global_delay_feedback = 0.95f;
                        break;
                    case 4: // Delay Mix
                        global_delay_mix += dir * 0.05f;
                        if (global_delay_mix < 0.0f) global_delay_mix = 0.0f;
                        if (global_delay_mix > 1.0f) global_delay_mix = 1.0f;
                        break;
                    case 5: // Reverb ON/OFF
                        global_reverb_enabled = !global_reverb_enabled;
                        break;
                    case 6: // Reverb Mix
                        global_reverb_mix += dir * 0.05f;
                        if (global_reverb_mix < 0.0f) global_reverb_mix = 0.0f;
                        if (global_reverb_mix > 1.0f) global_reverb_mix = 1.0f;
                        break;
                    case 7: // Drum Kit
                        global_drum_kit += dir;
                        if (global_drum_kit < DRUM_KIT_STANDARD) global_drum_kit = DRUM_KIT_COUNT - 1;
                        if (global_drum_kit >= DRUM_KIT_COUNT) global_drum_kit = DRUM_KIT_STANDARD;
                        break;
                    case 8: // Sleep Mode
                        global_sleep_mode = (global_sleep_mode == SLEEP_ALLOW) ? SLEEP_DENY_PLAY : SLEEP_ALLOW;
                        aptSetSleepAllowed(global_sleep_mode == SLEEP_ALLOW);
                        break;
                    case 9: // Performance Meter
                        global_show_performance_meter = !global_show_performance_meter;
                        break;
                    case 10: { // AUTO Style
                        int next_style = global_auto_style + dir;
                        if (next_style < 0) next_style = 4;
                        if (next_style > 4) next_style = 0;
                        if (next_style == 4 && global_auto_style != 4) {
                            // [v2.3.2] GM128 is heavy: warn first (sound +
                            // 3-count) before the style actually switches.
                            gm128_gate_frames = 180;
                            ui_warn_beep(81);
                        } else {
                            global_auto_style = next_style;
                        }
                        break;
                    }
                    case 11: // Perf Guard
                        global_perf_guard += dir;
                        if (global_perf_guard < 0) global_perf_guard = 2;
                        if (global_perf_guard > 2) global_perf_guard = 0;
                        break;
                }
            }
        } else if (app_state == STATE_VERSION_INFO) {
            static UpdaterState last_ust = UPDATER_IDLE;
            if (updaterIsBusy() || updaterGetState() != last_ust) {
                last_ust = updaterGetState();
                needs_draw = true;
            }
            if (kDown & KEY_A) {
                if (!updaterIsBusy()) {
                    if (updaterGetState() == UPDATER_AVAILABLE) updaterStartApply();
                    else updaterStartCheck();
                }
                needs_draw = true;
            }
            if (kDown & KEY_X) {
                if (!updaterIsBusy()) {
                    app_state = STATE_OSTLINK;
                    if (ostlink_configured()) ostlink_start_fetch();
                }
                needs_draw = true;
            }
            if (kDown & (KEY_B | KEY_SELECT)) {
                if (updaterIsBusy()) updaterRequestCancel();
                else if (updaterGetState() == UPDATER_AVAILABLE) updaterReset();
                else app_state = STATE_BROWSER;
                needs_draw = true;
            }
        } else if (app_state == STATE_OSTLINK) {
            int ost_res = ostlink_take_result();
            // ストリーミング再生: 128KB溜まったらDL完了を待たずに再生を始める (MP3/WAVのみ)
            if (!g_stream_attempted && ostlink_busy && ostlink_job == 2 && ostlink_part_path[0] &&
                ostlink_progress_bytes >= 128 * 1024) {
                const char* pp = ostlink_part_path;
                size_t pl = strlen(pp);
                bool streamable = (pl > 4 && strcmp(pp + pl - 4, ".mp3") == 0) ||
                                  (pl > 4 && strcmp(pp + pl - 4, ".wav") == 0);
                if (streamable) {
                    g_stream_attempted = true;
                    char part_path[512];
                    snprintf(part_path, sizeof(part_path), "%s", pp);
                    char saved_dir2[512];
                    snprintf(saved_dir2, sizeof(saved_dir2), "%s", current_dir_path);
                    char* slash2 = strrchr(part_path, '/');
                    if (slash2) {
                        *slash2 = 0;
                        snprintf(current_dir_path, sizeof(current_dir_path), "%s", part_path);
                        bool ok = load_audio_file(slash2 + 1);
                        snprintf(current_dir_path, sizeof(current_dir_path), "%s", saved_dir2);
                        if (ok) {
                            g_follow_dl = true;
                            g_streamed_dl = true;
                        }
                    }
                    needs_draw = true;
                }
            }
            if (ost_res == 2 && g_streamed_dl) {
                // 追尾再生済みのDL完了: 再生し直さず、追尾だけ解除する
                g_streamed_dl = false;
                g_follow_dl = false;
                needs_draw = true;
            } else if (ost_res == 2) {
                // DL完了 → そのまま再生する
                char dl_path[512];
                snprintf(dl_path, sizeof(dl_path), "%s", ostlink_dl_path);
                char saved_dir[512];
                snprintf(saved_dir, sizeof(saved_dir), "%s", current_dir_path);
                char* slash = strrchr(dl_path, '/');
                if (slash) {
                    *slash = 0;
                    snprintf(current_dir_path, sizeof(current_dir_path), "%s", dl_path);
                    bool ok = load_audio_file(slash + 1);
                    snprintf(current_dir_path, sizeof(current_dir_path), "%s", saved_dir);
                    if (!ok) {
                        ostlink_report_error(6001);
                        app_state = STATE_OSTLINK;
                    }
                }
                needs_draw = true;
            } else if (ost_res == 1) {
                if (ostlink_cursor >= ostlink_item_count)
                    ostlink_cursor = ostlink_item_count > 0 ? ostlink_item_count - 1 : 0;
                if (ostlink_cursor < ostlink_scroll) ostlink_scroll = ostlink_cursor;
                needs_draw = true;
            }
            if (ostlink_busy) {
                if (kDown & KEY_B) {
                    ostlink_cancel();
                    needs_draw = true;
                }
            } else {
                if (kDown & KEY_B) {
                    app_state = STATE_BROWSER;
                    needs_draw = true;
                }
                if (kDown & KEY_X) {
                    open_ostlink_url_keyboard();
                    needs_draw = true;
                }
                if (kDown & KEY_Y) {
                    ostlink_start_fetch();
                    needs_draw = true;
                }
                if (kDown & KEY_DUP) {
                    if (ostlink_cursor > 0) ostlink_cursor--;
                    if (ostlink_cursor < ostlink_scroll) ostlink_scroll = ostlink_cursor;
                    needs_draw = true;
                }
                if (kDown & KEY_DDOWN) {
                    if (ostlink_cursor + 1 < ostlink_item_count) ostlink_cursor++;
                    if (ostlink_cursor >= ostlink_scroll + 9) ostlink_scroll = ostlink_cursor - 8;
                    needs_draw = true;
                }
                if (kDown & KEY_A && ostlink_item_count > 0) {
                    ostlink_start_download(ostlink_cursor);
                    g_stream_attempted = false;
                    g_streamed_dl = false;
                    g_follow_dl = false;
                    needs_draw = true;
                }
            }
        } else if (app_state == STATE_THEMES) {
            if (kDown & KEY_B) {
                app_state = STATE_BROWSER;
                needs_draw = true;
            }
            if (kDown & KEY_DUP) {
                theme_cursor--;
                if (theme_cursor < 0) theme_cursor = THEME_COUNT - 1;
                if (theme_cursor < theme_scroll_offset) {
                    theme_scroll_offset = theme_cursor;
                } else if (theme_cursor >= theme_scroll_offset + 10) {
                    theme_scroll_offset = theme_cursor - 9;
                }
                needs_draw = true;
            }
            if (kDown & KEY_DDOWN) {
                theme_cursor++;
                if (theme_cursor >= THEME_COUNT) theme_cursor = 0;
                if (theme_cursor < theme_scroll_offset) {
                    theme_scroll_offset = theme_cursor;
                } else if (theme_cursor >= theme_scroll_offset + 10) {
                    theme_scroll_offset = theme_cursor - 9;
                }
                needs_draw = true;
            }
            if (kDown & KEY_A) {
                bool unlocked = (global_unlocked_themes & (1 << theme_cursor)) != 0;
                if (unlocked) {
                    global_current_theme = theme_cursor;
                    save_config();
                    needs_draw = true;
                } else {
                    int cost = themes[theme_cursor].cost;
                    u16 coins = get_current_play_coins();
                    if (coins >= cost) {
                        consume_play_coins(cost);
                        global_unlocked_themes |= (1 << theme_cursor);
                        global_current_theme = theme_cursor;
                        save_config();
                        needs_draw = true;
                    }
                }
            }
        } else if (app_state == STATE_LOADING) {
            // ロード中はボタン操作を受け付けず、毎フレーム計算を少しずつ進める
            update_loading_step();
            needs_draw = true;
        } else if (app_state == STATE_SECRET) {
            if (kDown & KEY_B) {
                app_state = STATE_BROWSER;
                needs_draw = true;
            }
            if (kDown & KEY_DUP) {
                secret_cursor--;
                if (secret_cursor < 0) secret_cursor = 3;
                needs_draw = true;
            }
            if (kDown & KEY_DDOWN) {
                secret_cursor++;
                if (secret_cursor > 3) secret_cursor = 0;
                needs_draw = true;
            }
            
            int dir = 0;
            if (kDown & KEY_DLEFT)  dir = -1;
            if (kDown & KEY_DRIGHT) dir = 1;
            
            if (kDown & KEY_A) {
                if (secret_cursor == 0) {
                    if (!ptmu_available) {
                        virtual_play_coins = 9999;
                        save_config();
                    } else {
                        if (R_SUCCEEDED(ptmuInit())) {
                            my_ptmuSetPlayCoins(300);
                            ptmuExit();
                        }
                    }
                    needs_draw = true;
                } else if (secret_cursor == 1) {
                    global_infinite_coins = !global_infinite_coins;
                    save_config();
                    needs_draw = true;
                } else if (secret_cursor == 2) {
                    global_unlocked_themes = 0xFFFFFFFF;
                    save_config();
                    needs_draw = true;
                } else if (secret_cursor == 3) {
                    app_state = STATE_BROWSER;
                    needs_draw = true;
                }
            }
            
            if (dir != 0) {
                if (secret_cursor == 0) {
                    add_play_coins(dir * 10);
                    needs_draw = true;
                } else if (secret_cursor == 1) {
                    global_infinite_coins = !global_infinite_coins;
                    save_config();
                    needs_draw = true;
                } else if (secret_cursor == 2) {
                    if (global_unlocked_themes == 0xFFFFFFFF) {
                        global_unlocked_themes = 1;
                    } else {
                        global_unlocked_themes = 0xFFFFFFFF;
                    }
                    save_config();
                    needs_draw = true;
                }
            }
        }

        if (app_state != prev_state) { 
            needs_draw = true; 
        }

        if (wav_exporting) {
            // NDSPの実時間待ちをせず、1フレーム最大24ms／4チャンクまでオフライン生成する。
            u64 batch_start_ms = osGetTime();
            int chunks = 0;
            do {
                u64 audio_start_ms = osGetTime();
                fill_audio_buffer(wav_export_render_buffer, BUF_SIZE);
                u64 audio_elapsed_ms = osGetTime() - audio_start_ms;
                float buffer_duration_ms = (BUF_SIZE * 1000.0f) / SAMPLE_RATE;
                float instant_load = audio_elapsed_ms / buffer_duration_ms;
                audio_cpu_load = audio_cpu_load * 0.80f + instant_load * 0.20f;

                bool finish_export_after_buffer = wav_export_reached_end;
                size_t wav_bytes = BUF_SIZE * 2 * sizeof(s16);
                size_t written = fwrite(wav_export_render_buffer, 1, wav_bytes, wav_export_file);
                wav_export_data_bytes += written;
                current_draw_buf = wav_export_render_buffer;
                chunks++;

                if (written != wav_bytes) {
                    finish_wav_export(true);
                    stop_midi();
                    app_state = STATE_BROWSER;
                    needs_draw = true;
                    break;
                }
                if (finish_export_after_buffer) {
                    finish_wav_export(false);
                    stop_midi();
                    app_state = STATE_BROWSER;
                    needs_draw = true;
                    break;
                }
            } while (wav_exporting && chunks < WAV_EXPORT_MAX_CHUNKS &&
                     osGetTime() - batch_start_ms < WAV_EXPORT_FRAME_BUDGET_MS);
        } else {
            for (int i = 0; i < NUM_AUDIO_BUFS; i++) {
                if (waveBuf[i].status == NDSP_WBUF_DONE) {
                    u64 audio_start_ms = osGetTime();
                    fill_audio_buffer((s16*)waveBuf[i].data_vaddr, BUF_SIZE);
                    u64 audio_elapsed_ms = osGetTime() - audio_start_ms;
                    float buffer_duration_ms = (BUF_SIZE * 1000.0f) / SAMPLE_RATE;
                    float instant_load = audio_elapsed_ms / buffer_duration_ms;
                    // 数値がちらつかないよう緩やかに追従させる。
                    audio_cpu_load = audio_cpu_load * 0.80f + instant_load * 0.20f;
                    DSP_FlushDataCache(waveBuf[i].data_vaddr, BUF_SIZE * 2 * sizeof(s16));
                    ndspChnWaveBufAdd(0, &waveBuf[i]);
                    current_draw_buf = (s16*)waveBuf[i].data_vaddr;
                    if (wav_playback_finished || mp3_playback_finished) {
                        request_completion_notification();
                        g_follow_dl = false;
                        stop_midi();
                        app_state = ostlink_playing ? STATE_OSTLINK : STATE_BROWSER;
                        needs_draw = true;
                    }
                }
            }
        }

        // 立体視はSTARS/CUBEだけで有効化し、ほかの表示モードではO3DSの描画負荷を増やさない。
        bool stereo_visual_mode = !wav_exporting && (top_screen_mode == 2 || top_screen_mode == 4);
        gfxSet3D(stereo_visual_mode);

        // --- GPU描画フレーム ---
        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);

        if (font_initialized) {
            C2D_TextBufClear(g_text_buf);
        }

        // 描画用の色を設定
        UITheme theme = themes[global_current_theme];
        if (global_current_theme == THEME_GAMING) {
            col_bg = C2D_Color32(theme.bg_r, theme.bg_g, theme.bg_b, 255);
            col_text_nrm = C2D_Color32(theme.nrm_r, theme.nrm_g, theme.nrm_b, 255);
            col_text_sel = get_gaming_color(0.0f);
            col_text_val = get_gaming_color(0.33f);
            col_accent = get_gaming_color(0.66f);
        } else {
            col_bg = C2D_Color32(theme.bg_r, theme.bg_g, theme.bg_b, 255);
            col_text_nrm = C2D_Color32(theme.nrm_r, theme.nrm_g, theme.nrm_b, 255);
            col_text_sel = C2D_Color32(theme.sel_r, theme.sel_g, theme.sel_b, 255);
            col_text_val = C2D_Color32(theme.val_r, theme.val_g, theme.val_b, 255);
            col_accent = C2D_Color32(theme.acc_r, theme.acc_g, theme.acc_b, 255);
        }

        // 上画面描画
        perf_guard_update(app_state == STATE_PLAYING && !wav_exporting && !paused);
        float slider_3d = stereo_visual_mode ? osGet3DSliderState() : 0.0f;
        int pg_lvl = perf_guard_level();
        bool pg_skip_top = (app_state == STATE_PLAYING && !wav_exporting && pg_lvl > 0 && (perf_frame_counter % (unsigned)(pg_lvl + 1)) != 0);
        if (!pg_skip_top) {
        C2D_SceneBegin(top_target);
        C2D_Prepare();
        C2D_TargetClear(top_target, col_bg);
        draw_top_theme_background();
        if (wav_exporting) {
            draw_shared_string_raw(8.0f, 6.0f, 0.50f, C2D_Color32(255, 220, 80, 255), "FAST WAV EXPORT");
            draw_shared_string_raw(8.0f, 28.0f, 0.34f, C2D_Color32(255, 255, 255, 255),
                                   "Offline rendering - audio playback disabled");
        } else if (current_draw_buf != NULL) {
            render_top_screen(current_draw_buf, BUF_SIZE, slider_3d, true);
        }

        // 3Dスライダーが上がっている時だけ右目を描画し、O3DSの負荷を抑える。
        if (top_right_target && slider_3d > 0.01f) {
            C2D_SceneBegin(top_right_target);
            C2D_Prepare();
            C2D_TargetClear(top_right_target, col_bg);
            draw_top_theme_background();
            if (current_draw_buf != NULL) {
                render_top_screen(current_draw_buf, BUF_SIZE, -slider_3d, false);
            }
        }
        } // [v2.1.0 perfguard] スキップ時は上画面の前フレーム表示を保持する

        // 下画面描画
        C2D_SceneBegin(btm_target);
        C2D_Prepare();
        C2D_TargetClear(btm_target, col_bg);
        if (global_current_theme == THEME_CLASSIC_NIGHT && bg_bottom_sheet) {
            C2D_Image img = C2D_SpriteSheetGetImage(bg_bottom_sheet, bg_bottom_idx);
            C2D_DrawImageAt(img, 0.0f, 0.0f, 0.0f, NULL, 1.0f, 1.0f);
        } else if (global_current_theme == THEME_AERO_GLASS && aero_bottom_sheet) {
            C2D_Image img = C2D_SpriteSheetGetImage(aero_bottom_sheet, aero_bottom_idx);
            C2D_DrawImageAt(img, 0.0f, 0.0f, 0.0f, NULL, 1.0f, 1.0f);
        } else if (global_current_theme == THEME_INDUSTRIAL_SYNTH && industrial_bottom_sheet) {
            C2D_Image img = C2D_SpriteSheetGetImage(industrial_bottom_sheet, industrial_bottom_idx);
            C2D_DrawImageAt(img, 0.0f, 0.0f, 0.0f, NULL, 1.0f, 1.0f);
        } else if (global_current_theme == THEME_DMG_LCD && dmg_bottom_sheet) {
            C2D_Image img = C2D_SpriteSheetGetImage(dmg_bottom_sheet, dmg_bottom_idx);
            C2D_DrawImageAt(img, 0.0f, 0.0f, 0.0f, NULL, 1.0f, 1.0f);
        }
        render_bottom_screen();

        C3D_FrameEnd(0);
    }

    if (wav_exporting) finish_wav_export(true);
    if (completion_led_active) set_completion_led_pattern(false);
    stop_midi();
    ndspExit();
    linearFree(audioBuffer);
    
    // リソース解放
    if (bg_top_sheet) C2D_SpriteSheetFree(bg_top_sheet);
    if (bg_bottom_sheet) C2D_SpriteSheetFree(bg_bottom_sheet);
    if (aero_top_sheet) C2D_SpriteSheetFree(aero_top_sheet);
    if (aero_bottom_sheet) C2D_SpriteSheetFree(aero_bottom_sheet);
    if (industrial_top_sheet) C2D_SpriteSheetFree(industrial_top_sheet);
    if (industrial_bottom_sheet) C2D_SpriteSheetFree(industrial_bottom_sheet);
    if (dmg_top_sheet) C2D_SpriteSheetFree(dmg_top_sheet);
    if (dmg_bottom_sheet) C2D_SpriteSheetFree(dmg_bottom_sheet);
    if (hakodate_day_sheet) C2D_SpriteSheetFree(hakodate_day_sheet);
    if (hakodate_sunset_sheet) C2D_SpriteSheetFree(hakodate_sunset_sheet);
    if (hakodate_night_sheet) C2D_SpriteSheetFree(hakodate_night_sheet);
    if (ostlink_logo_sheet) C2D_SpriteSheetFree(ostlink_logo_sheet);
    
    if (font_initialized) {
        C2D_TextBufDelete(g_text_buf);
    }
    C2D_Fini();
    C3D_Fini();
    gfxExit();
    return 0;
}
