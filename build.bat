@echo off
setlocal
cd /d "%~dp0"
title 3DS MIDI Player Builder

echo ========================================
echo   3DS MIDI Player - Incremental Build
echo ========================================
echo.

where make >nul 2>nul
if not errorlevel 1 goto build_cmd

set "DKP_BASH="
if defined DEVKITPRO if exist "%DEVKITPRO%\msys2\usr\bin\bash.exe" set "DKP_BASH=%DEVKITPRO%\msys2\usr\bin\bash.exe"
if not defined DKP_BASH if exist "C:\devkitPro\msys2\usr\bin\bash.exe" set "DKP_BASH=C:\devkitPro\msys2\usr\bin\bash.exe"
if not defined DKP_BASH goto no_tools

set "PROJECT_DIR=%CD%"
if /I "%~1"=="clean" (
    "%DKP_BASH%" -lc "cd \"$(cygpath -u '%PROJECT_DIR%')\" && make clean && make -j4"
) else (
    "%DKP_BASH%" -lc "cd \"$(cygpath -u '%PROJECT_DIR%')\" && make -j4"
)
if errorlevel 1 goto failed
goto success

:build_cmd
if /I "%~1"=="clean" (
    make clean
    if errorlevel 1 goto failed
)
make -j4
if errorlevel 1 goto failed
goto success

:no_tools
echo ERROR: make/devkitPro could not be found.
echo Install devkitPro with the 3DS development packages first.
goto end

:failed
echo.
echo BUILD FAILED.
goto end

:success
echo.
echo BUILD SUCCESS: midiplayer.3dsx
if exist midiplayer.3dsx echo Output: %CD%\midiplayer.3dsx

echo.
echo Normal build: double-click build.bat
echo Clean build : build.bat clean

:end
pause
endlocal
