#pragma once
#include <stdbool.h>

// URLを指定してMIDIファイルを取得し、指定フォルダへ保存する機能。
// ファイルブラウザから開くソフトウェアキーボードでURLを入力し、
// 取得は裏スレッドで実行する (updater / ostlink と同じ方式)。
// 短縮URL (is.gd 等) のリダイレクトは curl 側で追う。

// 取得中は true。進捗は -1 (不明) か 0-100 (%)。
extern volatile bool urlfetch_busy;
extern volatile int urlfetch_progress;
// 状態表示用メッセージ (ブラウザ下部のステータス行に出す)。
extern char urlfetch_status[192];
// ステータスの種別: 0=なし 1=実行中 2=成功 3=失敗 4=キャンセル
extern int urlfetch_status_kind;
// 最後に保存したファイル名 (名前だけ。フォルダは含まない)。
extern char urlfetch_saved_name[256];
// 最後の取得のエラーコード。0=エラーなし。それ以外は urlfetch.c 冒頭の表を参照。
extern int urlfetch_last_error;

// 取得を開始する。url は前後の空白・引用符を落として解釈し、
// スキームが無ければ https:// を補う。dest_dir は保存先フォルダ。
void urlfetch_start(const char* url, const char* dest_dir);
// 実行中の取得にキャンセルを要求する (Bボタンから呼ぶ)。
void urlfetch_request_cancel(void);
// 結果を1回だけ返す: 0=結果なし/実行中, 1=成功, 2=失敗, 3=キャンセル。
int urlfetch_take_result(void);
