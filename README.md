# 3DS MIDI Player

A MIDI/WAV player and lightweight synthesizer for Nintendo 3DS homebrew.

**Languages:** [日本語](#日本語) · [English](#english) · [简体中文](#简体中文) · [한국어](#한국어)

[Latest Release](https://github.com/yukkurikasutera3/3ds-midi-player/releases/latest) · [All Releases](https://github.com/yukkurikasutera3/3ds-midi-player/releases) · [Report an issue](https://github.com/yukkurikasutera3/3ds-midi-player/issues)

> [!IMPORTANT]
> This is an unofficial homebrew project and is not affiliated with or endorsed by Nintendo. A homebrew-capable Nintendo 3DS is required. The project is still experimental; keep backups of important SD card data.

---

## 日本語

### 概要

**3DS MIDI Player**は、Nintendo 3DS向けのMIDI/WAVプレイヤー兼軽量シンセサイザーです。Old 3DSでも動作することを重視しつつ、立体視、タッチ操作、テーマ、可視化など3DSらしい機能を搭載しています。

### 主な機能

- MIDI再生と、PCM 16-bit WAV（mono/stereo・8～48 kHz）の再生
- 最大64 MIDIトラックの読み込み・編集
- トラックごとの音色、音量、パン、MUTE、SOLO
- テンポ変更、トランスポーズ、マスターボリューム
- 通常、ループ、シャッフル再生
- ディレイ、リバーブ、複数のドラムキット
- OSC、METER、STARS、PIANO、CUBE、SPECT、INFOの表示モード
- Old 3DSを考慮したStereo 3D表示
- MIDIから22.05 kHz / 16-bit / stereo WAVへの書き出し
- ファイル検索・並べ替え・フォルダ移動
- URLを指定してMIDIファイルを現在のフォルダへ直接ダウンロード（リダイレクト追従、短縮URL可）
- 時計、バッテリー、DSP負荷、発音数の表示
- 複数テーマ（Default、Gaming RGB、Classic Night、Aero Glass、Industrial Synth、DMG LCD、Hakodate Chrono）
- **UIの4言語対応（日本語 / English / 简体中文 / 한국어）と本体言語の自動判定**
- GitHub Releasesを利用した更新確認とCIAダウンロード

### 表示言語

設定画面の一番上にある「言語」で、表示言語を切り替えられます。

| 設定値 | 動作 |
| --- | --- |
| 自動 | 本体の言語設定から日本語・English・简体中文・한국어を判定し、該当しない場合は英語 |
| 日本語 / English / 简体中文 / 한국어 | 指定した言語で固定 |

- 選択した言語は`sdmc:/3ds/MIDIPlayer/config.bin`に保存され、次回起動時も維持されます。
- 旧バージョンの設定ファイルからでもそのまま起動でき、言語情報がない場合は「自動」になります。
- 简体中文と한국어の字形は本体の共有フォントのうち中国語・韓国語アーカイブに含まれるため、選択時に該当フォントへ自動で切り替えます。本体に該当フォントがない場合は日本語・英語向けフォントで表示を継続します。
- 更新画面の一部メッセージは現在も英語表示です。

### インストール

#### CIA版（推奨）

1. Releasesから最新の`midiplayer.cia`を取得します。
2. SDカードの`sdmc:/cias/`へコピーします。
3. FBIでCIAをインストールします。
4. MIDI/WAVファイルを`sdmc:/midi/`へ配置します。

#### 3DSX版

1. `midiplayer.3dsx`と必要なファイルを`sdmc:/3ds/MIDIPlayer/`へ配置します。
2. Homebrew Launcherから起動します。
3. MIDI/WAVファイルを`sdmc:/midi/`へ配置します。

### 基本操作

- ファイル画面：`A`で開く/再生、`B`で戻る、`X`で検索、`Y`で解除/並べ替え、`L`でURLから取得
- MIDI選択中：`R + X`でWAV書き出し
- ファイル画面：`SELECT`または`[INFO]`でバージョン/更新画面
- 更新画面：`A`で更新確認・ダウンロード、`B`で戻る
- 再生画面：下画面のPREV / PLAY / STOP / NEXT / MODE / VIEWをタッチ
- 再生中：`SELECT`で設定画面
- 設定画面：`↑↓`で選択、`←→`で変更、`B`で閉じる（言語は`←→`で循環）

### オンライン更新

更新画面で`A`を押すと、更新チャンネルの`version.json`を確認します。新しいバージョンがある場合、CIAはまず次へ保存されます。

```text
sdmc:/cias/midiplayer_update.cia.part
```

サイズとSHA-256の一致を確認した後、次へ変更されます。

```text
sdmc:/cias/midiplayer_update.cia
```

ダウンロード後はFBIでCIAをインストールしてください。通信はlibcurlで行い、Bボタンでダウンロードを中止できます。更新時は信頼できるネットワークを使用してください。

### ビルド

必要なもの：devkitPro / devkitARM、libctru、citro2d、citro3d。CIA生成には`makerom`と`bannertool`も必要です。更新機能にはlibcurlとmbedTLSが必要で、`install_network_deps.bat`で導入できます。

```text
install_network_deps.bat  更新機能に必要なライブラリを導入
build.bat                 3DSXをビルド
build_cia.bat             CIAをビルド
publish_update.bat        CIAをビルドして更新チャンネルとGitHub Releaseへ公開
```

`publish_update.bat`は入力したバージョンから`source/updater.h`の`APP_VERSION`と`APP_VERSION_CODE`を自動で更新します。

---

## English

### Overview

**3DS MIDI Player** is a MIDI/WAV player and lightweight synthesizer for Nintendo 3DS homebrew. It is designed with Old 3DS performance in mind while using 3DS features such as stereoscopic visuals, touch controls, themes, and visualizers.

### Features

- MIDI playback and 16-bit PCM WAV playback (mono/stereo, 8–48 kHz)
- Up to 64 editable MIDI tracks
- Per-track waveform, volume, pan, mute, and solo controls
- Tempo, transpose, and master-volume controls
- Normal, loop, and shuffle playback
- Delay, reverb, and multiple drum kits
- OSC, METER, STARS, PIANO, CUBE, SPECT, and INFO views
- Stereo 3D visual modes designed with Old 3DS performance in mind
- MIDI export to 22.05 kHz, 16-bit stereo WAV
- File search, sorting, and folder navigation
- Fetch MIDI files directly from a URL into the current folder (redirects followed, so short URLs work)
- Clock, battery, active-voice, and DSP-load displays
- Multiple themes, including Hakodate Chrono with time-based backgrounds
- **Four UI languages (日本語 / English / 简体中文 / 한국어) with system-language auto-detection**
- Update checking and CIA downloading over the update channel

### UI languages

The first item in Settings is **Language**.

| Value | Behavior |
| --- | --- |
| Auto | Detects Japanese, English, Simplified Chinese, or Korean from the console language, falling back to English |
| 日本語 / English / 简体中文 / 한국어 | Forces that language |

- The choice is stored in `sdmc:/3ds/MIDIPlayer/config.bin` and restored on the next launch.
- Config files from older versions still load; when no language value is present, Auto is used.
- Simplified Chinese and Korean glyphs live in the console's Chinese and Korean shared-font archives, so the app swaps the system font automatically when one of those languages is active. If the archive is unavailable, it keeps the Japanese/English font.
- Some updater messages are still English-only.

### Installation

#### CIA version (recommended)

1. Download `midiplayer.cia` from the latest Release.
2. Copy it to `sdmc:/cias/`.
3. Install it with FBI.
4. Put MIDI/WAV files in `sdmc:/midi/`.

#### 3DSX version

1. Copy `midiplayer.3dsx` and its required files to `sdmc:/3ds/MIDIPlayer/`.
2. Launch it from the Homebrew Launcher.
3. Put MIDI/WAV files in `sdmc:/midi/`.

### Basic controls

- File browser: `A` open/play, `B` parent folder, `X` search, `Y` clear/sort, `L` fetch from URL
- Selected MIDI: `R + X` export to WAV
- File browser: press `SELECT` or tap `[INFO]` for version/update information
- Update screen: `A` check/download, `B` back
- Player: use the lower-screen PREV / PLAY / STOP / NEXT / MODE / VIEW controls
- While playing: `SELECT` opens Settings
- Settings: `UP/DOWN` select, `LEFT/RIGHT` change, `B` close

### Online updates

The updater reads `version.json` from the update channel. A new CIA is first written to:

```text
sdmc:/cias/midiplayer_update.cia.part
```

After the file size and SHA-256 are checked, it is renamed to:

```text
sdmc:/cias/midiplayer_update.cia
```

Install the downloaded CIA with FBI. Downloads run through libcurl and can be cancelled with `B`. Use a trusted network when checking for updates.

### Building

Requirements: devkitPro/devkitARM, libctru, citro2d, and citro3d. CIA packaging also requires `makerom` and `bannertool`. The updater needs libcurl and mbedTLS, which `install_network_deps.bat` installs.

```text
install_network_deps.bat  Install networking libraries
build.bat                 Build the 3DSX
build_cia.bat             Build the CIA
publish_update.bat        Build and publish to the update channel and a GitHub Release
```

`publish_update.bat` rewrites `APP_VERSION` and `APP_VERSION_CODE` in `source/updater.h` from the version you enter.

---

## 简体中文

### 简介

**3DS MIDI Player** 是面向 Nintendo 3DS 自制软件环境的 MIDI/WAV 播放器和轻量级合成器。项目兼顾 Old 3DS 的性能，并支持立体显示、触摸操作、主题和多种可视化模式。

### 主要功能

- 播放MIDI以及16-bit PCM WAV（单声道/立体声，8～48 kHz）
- 最多64条可编辑MIDI轨道
- 每轨音色、音量、声像、静音和独奏
- 速度、移调、总音量、循环与随机播放
- 延迟、混响和多种鼓组
- 多种可视化模式与Stereo 3D显示
- 将MIDI导出为22.05 kHz / 16-bit / stereo WAV
- 文件搜索、排序、时钟、电池和DSP负载显示
- 多种主题与在线更新
- **界面支持四种语言（日本語 / English / 简体中文 / 한국어），并可自动识别主机语言**

### 界面语言

设置界面的第一项为「语言」。

| 设置值 | 行为 |
| --- | --- |
| 自动 | 根据主机语言识别日语、英语、简体中文或韩语，其他情况使用英语 |
| 日本語 / English / 简体中文 / 한국어 | 固定为所选语言 |

- 所选语言保存在`sdmc:/3ds/MIDIPlayer/config.bin`，重启后仍然保留。
- 旧版本的设置文件也可直接使用，没有语言信息时按「自动」处理。
- 简体中文与韩语字形位于主机共享字体的中文、韩文档案中，因此选择这些语言时会自动切换系统字体；若主机没有相应字体，则继续使用日语／英语字体。
- 更新界面的部分提示目前仍为英文。

### 安装

**CIA（推荐）：** 从Releases下载`midiplayer.cia`，复制到`sdmc:/cias/`，使用FBI安装。将MIDI/WAV文件放入`sdmc:/midi/`。

**3DSX：** 将程序放入`sdmc:/3ds/MIDIPlayer/`，从Homebrew Launcher启动。

### 在线更新

在文件浏览器按`SELECT`或触摸`[INFO]`，然后按`A`检查更新。下载通过libcurl进行，可用`B`取消。文件经过大小和SHA-256检查后保存为：

```text
sdmc:/cias/midiplayer_update.cia
```

随后使用FBI安装。请在可信网络中更新。

### 编译

需要devkitPro/devkitARM、libctru、citro2d和citro3d。CIA还需要`makerom`和`bannertool`，更新功能需要libcurl与mbedTLS（可用`install_network_deps.bat`安装）。`publish_update.bat`会自动更新`source/updater.h`中的版本号。

---

## 한국어

### 소개

**3DS MIDI Player**는 Nintendo 3DS 홈브류용 MIDI/WAV 플레이어이자 경량 신시사이저입니다. Old 3DS 성능을 고려하면서 입체 화면, 터치 조작, 테마와 여러 시각화 모드를 지원합니다.

### 주요 기능

- MIDI 및 16-bit PCM WAV 재생(mono/stereo, 8~48 kHz)
- 최대 64개의 편집 가능한 MIDI 트랙
- 트랙별 음색, 볼륨, 팬, 음소거 및 솔로
- 템포, 트랜스포즈, 마스터 볼륨, 반복 및 셔플 재생
- 딜레이, 리버브와 여러 드럼 키트
- 다양한 시각화 모드와 Stereo 3D 표시
- MIDI를 22.05 kHz / 16-bit / stereo WAV로 내보내기
- 파일 검색/정렬, 시계, 배터리 및 DSP 부하 표시
- 여러 테마와 온라인 업데이트
- **4개 UI 언어(日本語 / English / 简体中文 / 한국어)와 본체 언어 자동 감지**

### UI 언어

설정 화면의 첫 번째 항목이 「언어」입니다.

| 설정값 | 동작 |
| --- | --- |
| 자동 | 본체 언어에서 일본어, 영어, 중국어 간체, 한국어를 감지하고 그 외에는 영어 |
| 日本語 / English / 简体中文 / 한국어 | 선택한 언어로 고정 |

- 선택한 언어는`sdmc:/3ds/MIDIPlayer/config.bin`에 저장되어 다시 실행해도 유지됩니다.
- 이전 버전의 설정 파일도 그대로 사용할 수 있으며, 언어 값이 없으면 「자동」이 됩니다.
- 중국어 간체와 한국어 글자는 본체 공유 글꼴의 중국어·한국어 아카이브에 있으므로, 해당 언어를 선택하면 시스템 글꼴을 자동으로 교체합니다. 글꼴이 없으면 일본어·영어 글꼴로 계속 표시합니다.
- 업데이트 화면의 일부 메시지는 아직 영어로 표시됩니다.

### 설치

**CIA(권장):** Releases에서`midiplayer.cia`를 내려받아`sdmc:/cias/`에 복사한 뒤 FBI로 설치합니다. MIDI/WAV 파일은`sdmc:/midi/`에 넣습니다.

**3DSX:** 프로그램을`sdmc:/3ds/MIDIPlayer/`에 복사하고 Homebrew Launcher에서 실행합니다.

### 온라인 업데이트

파일 브라우저에서`SELECT`또는`[INFO]`를 누른 후`A`로 업데이트를 확인합니다. 다운로드는 libcurl로 이루어지며`B`로 취소할 수 있습니다. 크기와 SHA-256을 확인한 CIA는 다음 위치에 저장됩니다.

```text
sdmc:/cias/midiplayer_update.cia
```

그 후 FBI로 설치합니다. 신뢰할 수 있는 네트워크에서 업데이트하세요.

### 빌드

devkitPro/devkitARM, libctru, citro2d, citro3d가 필요합니다. CIA 생성에는`makerom`과`bannertool`, 업데이트 기능에는 libcurl과 mbedTLS(`install_network_deps.bat`)가 필요합니다.`publish_update.bat`이`source/updater.h`의 버전 번호를 자동으로 갱신합니다.

---

## Project status / プロジェクト状況

This project is under active development. Bug reports should include the console model (Old/New 3DS), app version, build type (CIA/3DSX), and the complete error code.

開発中のプロジェクトです。不具合報告には、本体モデル（Old/New 3DS）、アプリのバージョン、CIA/3DSXの別、エラーコード全文を含めてください。

## License

A license has not been selected yet. Licensing information will be added before a stable public release.
