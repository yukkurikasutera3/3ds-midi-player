@echo off
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0"
title 3DS MIDI Player CIA Builder - Windows Path Fixed

echo ========================================
echo   3DS MIDI Player - CIA Build
echo   Fixed root: C:\devkitPro
echo ========================================
echo.

rem Do not use DEVKITPRO here: it may contain the MSYS path /opt/devkitpro.
set "DKP_BASH=C:\devkitPro\msys2\usr\bin\bash.exe"
set "MAKEROM_WIN=C:\devkitPro\msys2\usr\local\bin\makerom.exe"
set "BANNERTOOL_WIN=C:\devkitPro\msys2\usr\local\bin\bannertool.exe"

if not exist "%DKP_BASH%" (
    echo ERROR: bash.exe was not found:
    echo   %DKP_BASH%
    goto end
)
if not exist "%MAKEROM_WIN%" (
    echo ERROR: makerom.exe was not found:
    echo   %MAKEROM_WIN%
    goto end
)
if not exist "%BANNERTOOL_WIN%" (
    echo ERROR: bannertool.exe was not found:
    echo   %BANNERTOOL_WIN%
    goto end
)
if not exist "Makefile" (
    echo ERROR: Put this BAT in the 3ds\application folder.
    goto end
)
if not exist "cia\template.rsf" (
    echo ERROR: cia\template.rsf was not found.
    goto end
)
if not exist "cia\banner.png" (
    echo ERROR: cia\banner.png was not found.
    goto end
)
if not exist "cia\banner.wav" (
    echo ERROR: cia\banner.wav was not found.
    goto end
)
if not exist "source\updater.h" (
    echo ERROR: source\updater.h was not found.
    goto end
)

rem ----------------------------------------------------------------------
rem Title version for the CIA (TMD).
rem FBI shows this value. The 3DS packs it as major^<^<10 ^| minor^<^<4 ^| micro,
rem so 1.0.0 is 1024 and 1.1.2 is 1042. Without -major/-minor/-micro,
rem makerom writes 0 and FBI shows 0.0.0.
rem The numbers are read from APP_VERSION in source\updater.h so that
rem publish_update.bat keeps them in sync automatically.
rem ----------------------------------------------------------------------
set "VER_MAJOR="
set "VER_MINOR="
set "VER_MICRO="
for /f "usebackq tokens=1-3" %%A in (`powershell -NoProfile -Command "$s=[IO.File]::ReadAllText('source/updater.h'); if($s -notmatch '(?m)^#define\s+APP_VERSION\s+\x22(\d+)\.(\d+)\.(\d+)\x22'){exit 1}; $ma=[int]$matches[1]; $mi=[int]$matches[2]; $mc=[int]$matches[3]; if($ma -gt 63 -or $mi -gt 63 -or $mc -gt 15){exit 1}; '{0} {1} {2}' -f $ma,$mi,$mc"`) do (
    set "VER_MAJOR=%%A"
    set "VER_MINOR=%%B"
    set "VER_MICRO=%%C"
)
if not defined VER_MICRO (
    echo ERROR: Could not read APP_VERSION from source\updater.h.
    echo   Expected a line like: #define APP_VERSION "1.1.2"
    echo   Limits: major 0-63, minor 0-63, micro 0-15.
    goto end
)
set /a "TITLE_VERSION=VER_MAJOR*1024+VER_MINOR*16+VER_MICRO"

set "PROJECT_DIR=%CD%"
echo Tools found:
echo   %DKP_BASH%
echo   %MAKEROM_WIN%
echo   %BANNERTOOL_WIN%
echo App version: !VER_MAJOR!.!VER_MINOR!.!VER_MICRO!  (title version !TITLE_VERSION!)
echo.

if /I "%~1"=="clean" goto clean_build

"%DKP_BASH%" -lc "cd \"$(cygpath -u '%PROJECT_DIR%')\" && make -j4 && mkdir -p build && /usr/local/bin/bannertool.exe makebanner -i cia/banner.png -a cia/banner.wav -o build/midiplayer.bnr && /usr/local/bin/makerom.exe -f cia -o midiplayer.cia -rsf cia/template.rsf -target t -exefslogo -elf midiplayer.elf -icon midiplayer.smdh -banner build/midiplayer.bnr -major !VER_MAJOR! -minor !VER_MINOR! -micro !VER_MICRO!"
if errorlevel 1 goto failed
goto success

:clean_build
"%DKP_BASH%" -lc "cd \"$(cygpath -u '%PROJECT_DIR%')\" && make clean && make -j4 && mkdir -p build && /usr/local/bin/bannertool.exe makebanner -i cia/banner.png -a cia/banner.wav -o build/midiplayer.bnr && /usr/local/bin/makerom.exe -f cia -o midiplayer.cia -rsf cia/template.rsf -target t -exefslogo -elf midiplayer.elf -icon midiplayer.smdh -banner build/midiplayer.bnr -major !VER_MAJOR! -minor !VER_MINOR! -micro !VER_MICRO!"
if errorlevel 1 goto failed
goto success

:success
echo.
echo CIA BUILD SUCCESS.
echo Title version written to the CIA: !VER_MAJOR!.!VER_MINOR!.!VER_MICRO! (!TITLE_VERSION!)
if exist midiplayer.cia echo Output: %CD%\midiplayer.cia
goto end

:failed
echo.
echo CIA BUILD FAILED. Check the first error above this line.

:end
pause
endlocal
