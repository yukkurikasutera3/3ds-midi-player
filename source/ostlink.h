#pragma once
#include <stdbool.h>
#include <stddef.h>

// OST Player 連携（LAN内HTTP API: /list.json /np.json /file）
#define OSTLINK_MAX_ITEMS 200

typedef struct {
    char title[128];
    char artist[96];
    char kind[12];
} OstLinkItem;

extern OstLinkItem ostlink_items[OSTLINK_MAX_ITEMS];
extern int ostlink_item_count;
extern int ostlink_now_index;
extern char ostlink_np_title[128];
extern char ostlink_np_artist[96];
extern bool ostlink_np_playing;
extern char ostlink_status[160];

bool ostlink_configured(void);
// OST Playerのステータス欄に出るURL（http://IP:8765/vita?t=TOKEN）を丸ごと受け取り、
// base と token に分解して sdmc:/3ds/MIDIPlayer/ostlink.txt へ保存する
bool ostlink_set_config_from_url(const char* url);

// 通信は裏スレッドで実行し、メインループ（描画）は止めない
extern volatile int ostlink_last_error;  // 0=エラーなし, それ以外は E-xxxx の番号
// エラー表示（「エラーが発生しました。 E-xxxx」）にしてコードを記録する
void ostlink_report_error(int code);
extern volatile int ostlink_progress;  // -1: 不定（スピナー表示）, 0..100: DL進捗
extern volatile long long ostlink_progress_bytes;  // DL済みバイト数
extern volatile int ostlink_job;       // 0=なし 1=fetch 2=download（表示用）
extern volatile bool ostlink_busy;
extern char ostlink_dl_path[512];      // DL成功時の保存先フルパス
extern char ostlink_part_path[512];    // DL中の .part フルパス（ストリーミング再生用）
extern int ostlink_job_index;          // 実行中ジョブの対象インデックス（-1=なし）
void ostlink_start_fetch(void);        // /list.json + /np.json を取得
void ostlink_start_download(int index);
void ostlink_cancel(void);
// 完了したジョブの結果を1回だけ返す: 0=なし 1=一覧取得OK 2=DL完了 3=失敗/キャンセル
int ostlink_take_result(void);
