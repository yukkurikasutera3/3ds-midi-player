@echo off
rem ============================================================
rem  make_cjk_font.bat
rem  簡体中文 / 韓国語をどの本体でも表示するための
rem  同梱フォント romfs\cjk.bcfnt を作るスクリプト。
rem
rem  必要なもの:
rem    - devkitPro の mkbcfnt.exe (C:\devkitPro\tools\bin など)
rem    - CJK 対応 TTF/OTF (例: NotoSansCJKsc-Regular.otf)
rem
rem  使い方:
rem    tools\make_cjk_font.bat "C:\fonts\NotoSansCJKsc-Regular.otf"
rem ============================================================
setlocal EnableExtensions

set "FONT_SRC=%~1"
if "%FONT_SRC%"=="" (
    echo ERROR: フォントファイルを引数で渡してください。
    echo   例: tools\make_cjk_font.bat "C:\fonts\NotoSansCJKsc-Regular.otf"
    pause
    exit /b 1
)
if not exist "%FONT_SRC%" (
    echo ERROR: フォントが見つかりません: %FONT_SRC%
    pause
    exit /b 1
)

cd /d "%~dp0.."

set "MKBCFNT=mkbcfnt"
where mkbcfnt >nul 2>&1
if errorlevel 1 (
    if exist "C:\devkitPro\tools\bin\mkbcfnt.exe" (
        set "MKBCFNT=C:\devkitPro\tools\bin\mkbcfnt.exe"
    ) else (
        echo ERROR: mkbcfnt が見つかりません。devkitPro の 3dstools を入れてください。
        pause
        exit /b 1
    )
)

if not exist romfs mkdir romfs

echo [1/2] フォントを変換中 ...
echo   src    : %FONT_SRC%
echo   charset: tools\cjk_charset.txt
"%MKBCFNT%" -o romfs\cjk.bcfnt -c tools\cjk_charset.txt "%FONT_SRC%"
if errorlevel 1 (
    echo.
    echo ERROR: mkbcfnt が失敗しました。
    echo   -c オプション非対応の古い mkbcfnt の場合は、下記で全文字変換を試してください（サイズ大）。
    echo   mkbcfnt -o romfs\cjk.bcfnt "%FONT_SRC%"
    pause
    exit /b 1
)

echo [2/2] 完了
for %%F in (romfs\cjk.bcfnt) do echo   romfs\cjk.bcfnt  %%~zF bytes
echo.
echo このあと Makefile の ROMFS 行のコメントを外してビルドしてください。
echo   #ROMFS      := romfs   →   ROMFS       := romfs
echo 詳しくは START_HERE.txt の「中国語・韓国語のフォント」を見てください。
echo.
pause
