@echo off
setlocal
set "DKP_BASH=C:\devkitPro\msys2\usr\bin\bash.exe"
if not exist "%DKP_BASH%" (
  echo ERROR: devkitPro bash was not found: %DKP_BASH%
  pause
  exit /b 1
)
echo Installing 3DS libcurl + mbedTLS dependencies...
"%DKP_BASH%" -lc "pacman -S --needed 3ds-curl 3ds-mbedtls 3ds-zlib"
if errorlevel 1 (
  echo INSTALL FAILED.
  pause
  exit /b 1
)
echo Dependencies installed successfully.
pause
endlocal
