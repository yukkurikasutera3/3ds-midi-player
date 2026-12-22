@echo off
setlocal
cd /d "%~dp0"
title 3DS MIDI Player Release Builder

rem Add manually installed CIA tools to both Windows and MSYS2 PATH.
set "CIA_TOOL_DIR=C:\devkitPro\msys2\usr\local\bin"
if defined DEVKITPRO set "CIA_TOOL_DIR=%DEVKITPRO%\msys2\usr\local\bin"
if exist "%CIA_TOOL_DIR%\makerom.exe" set "PATH=%CIA_TOOL_DIR%;%PATH%"
if exist "%CIA_TOOL_DIR%\bannertool.exe" set "PATH=%CIA_TOOL_DIR%;%PATH%"

echo ========================================
echo   3DS MIDI Player - Dual Release Build
echo ========================================
echo   Builds 3DSX + CIA + checksums
echo.

where make >nul 2>nul
if not errorlevel 1 goto build_cmd

set "DKP_BASH="
if defined DEVKITPRO if exist "%DEVKITPRO%\msys2\usr\bin\bash.exe" set "DKP_BASH=%DEVKITPRO%\msys2\usr\bin\bash.exe"
if not defined DKP_BASH if exist "C:\devkitPro\msys2\usr\bin\bash.exe" set "DKP_BASH=C:\devkitPro\msys2\usr\bin\bash.exe"
if not defined DKP_BASH goto no_tools

set "PROJECT_DIR=%CD%"
if /I "%~1"=="clean" (
    "%DKP_BASH%" -lc "export PATH=/usr/local/bin:$PATH; cd \"$(cygpath -u '%PROJECT_DIR%')\" && make clean && make -j4 release"
) else (
    "%DKP_BASH%" -lc "export PATH=/usr/local/bin:$PATH; cd \"$(cygpath -u '%PROJECT_DIR%')\" && make -j4 release"
)
if errorlevel 1 goto failed
goto success

:build_cmd
if /I "%~1"=="clean" (
    make clean
    if errorlevel 1 goto failed
)
make -j4 release
if errorlevel 1 goto failed
goto success

:no_tools
echo ERROR: devkitPro make could not be found.
goto end

:failed
echo.
echo RELEASE BUILD FAILED.
echo makerom and bannertool must be available in PATH.
goto end

:success
echo.
echo RELEASE BUILD SUCCESS.
echo Output folder: %CD%\release
if exist release\midiplayer.3dsx echo  - midiplayer.3dsx
if exist release\midiplayer.cia echo  - midiplayer.cia
if exist release\midiplayer.smdh echo  - midiplayer.smdh
if exist release\SHA256SUMS.txt echo  - SHA256SUMS.txt

:end
pause
endlocal
