#pragma once
#include <stdbool.h>

#define APP_VERSION "2.4.0"
#define APP_VERSION_CODE 20400
#define APP_UPDATE_CHANNEL "STABLE"
#define APP_UPDATE_REPOSITORY "yukkurikasutera3/3ds-midi-player"
#define APP_UPDATE_MANIFEST_URL "https://raw.githubusercontent.com/yukkurikasutera3/3ds-midi-player/update-channel/version.json"
#define APP_UPDATE_CIA_PATH "sdmc:/cias/midiplayer_update.cia"
#define APP_UPDATE_PART_PATH "sdmc:/cias/midiplayer_update.cia.part"

typedef enum {
    UPDATER_IDLE,
    UPDATER_CHECKING,
    UPDATER_AVAILABLE,
    UPDATER_DOWNLOADING,
    UPDATER_INSTALLING,
    UPDATER_CURRENT,
    UPDATER_DOWNLOADED,
    UPDATER_CANCELLED,
    UPDATER_ERROR
} UpdaterState;

// 非同期API: 確認と適用を分離し、確認後にユーザーの了承を挟む。
// 処理はワーカースレッドで走るので、呼び出し側は描画と入力を継続できる。
void updaterStartCheck(void);
void updaterStartApply(void);
void updaterRequestCancel(void);
void updaterReset(void);
bool updaterIsBusy(void);
UpdaterState updaterGetState(void);
const char* updaterGetMessage(void);
const char* updaterGetRemoteVersion(void);
int updaterGetProgressPercent(void);
