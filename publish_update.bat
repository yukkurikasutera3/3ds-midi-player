@echo off
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0"

set "REPO=yukkurikasutera3/3ds-midi-player"
set "CIA_NAME=midiplayer.cia"
set "STAGE_DIR=release_upload"

echo ========================================
echo   3DS MIDI Player - GitHub Publisher
echo ========================================
echo.

where gh.exe >nul 2>&1
if errorlevel 1 (
    echo ERROR: GitHub CLI ^(gh.exe^) was not found.
    echo Install once with: winget install --id GitHub.cli
    pause
    exit /b 1
)
where powershell.exe >nul 2>&1
if errorlevel 1 (
    echo ERROR: PowerShell was not found.
    pause
    exit /b 1
)
gh auth status --hostname github.com >nul 2>&1
if errorlevel 1 (
    echo ERROR: GitHub CLI is not logged in. Run: gh auth login
    pause
    exit /b 1
)

set /p "VERSION=Version to publish ^(example 1.0.1^): "
if not defined VERSION (
    echo ERROR: Version is empty.
    pause
    exit /b 1
)
set "PUBLISH_VERSION=%VERSION%"
set "VERSION_CODE="
rem The CIA title version is packed as major<<10 | minor<<4 | micro, so the
rem 3DS limits are major 0-63, minor 0-63, micro 0-15. Keep the version inside
rem those limits or FBI will show a wrong version.
for /f "usebackq delims=" %%I in (`powershell -NoProfile -Command "$p=$env:PUBLISH_VERSION.Split('.'); if($p.Count -ne 3){exit 1}; $lim=@(63,63,15); $n=@(); for($i=0;$i -lt 3;$i++){$v=0; if(-not [int]::TryParse($p[$i],[ref]$v)){exit 1}; if($v -lt 0 -or $v -gt $lim[$i]){exit 1}; $n += $v}; [int]($n[0]*10000+$n[1]*100+$n[2])"`) do set "VERSION_CODE=%%I"
if not defined VERSION_CODE (
    echo ERROR: Use a version like 1.1.2.
    echo   3DS title version limits: major 0-63, minor 0-63, micro 0-15.
    pause
    exit /b 1
)
set "TAG=v%VERSION%"

gh release view "%TAG%" --repo "%REPO%" >nul 2>&1
if not errorlevel 1 (
    echo ERROR: Release %TAG% already exists. Use a new version number.
    pause
    exit /b 1
)

set "PUBLISH_VERSION_CODE=%VERSION_CODE%"
echo [1/7] Updating the version inside the app...
powershell -NoProfile -Command "$ErrorActionPreference='Stop'; $p='source/updater.h'; $s=[IO.File]::ReadAllText($p); $q=[char]34; $s=[regex]::Replace($s,'(?m)^#define APP_VERSION\s+.*$','#define APP_VERSION '+$q+$env:PUBLISH_VERSION+$q); $s=[regex]::Replace($s,'(?m)^#define APP_VERSION_CODE\s+.*$','#define APP_VERSION_CODE '+$env:PUBLISH_VERSION_CODE); $u=New-Object System.Text.UTF8Encoding($false); [IO.File]::WriteAllText($p,$s,$u)"
if errorlevel 1 (
    echo ERROR: Could not update source/updater.h.
    pause
    exit /b 1
)

set "BUILD_BAT="
if exist "build_cia_windows_path_fixed.bat" set "BUILD_BAT=build_cia_windows_path_fixed.bat"
if not defined BUILD_BAT if exist "build_cia_absolute_tools.bat" set "BUILD_BAT=build_cia_absolute_tools.bat"
if not defined BUILD_BAT if exist "build_cia.bat" set "BUILD_BAT=build_cia.bat"
if defined BUILD_BAT (
    echo [2/7] Building CIA with !BUILD_BAT! ...
    call "!BUILD_BAT!"
    if errorlevel 1 (
        echo ERROR: CIA build failed. Nothing was uploaded.
        pause
        exit /b 1
    )
) else (
    echo [2/7] No CIA build BAT found. Using the existing CIA.
)

if not exist "%CIA_NAME%" (
    echo ERROR: %CIA_NAME% was not found in %CD%
    pause
    exit /b 1
)

if exist "%STAGE_DIR%" rmdir /s /q "%STAGE_DIR%"
mkdir "%STAGE_DIR%" >nul
copy /y "%CIA_NAME%" "%STAGE_DIR%\%CIA_NAME%" >nul
if errorlevel 1 (
    echo ERROR: Could not copy the CIA.
    pause
    exit /b 1
)

set "PUBLISH_DIR=%CD%\%STAGE_DIR%"
set "PUBLISH_REPO=%REPO%"
set "PUBLISH_CIA=%CIA_NAME%"

echo [3/7] Publishing the O3DS-compatible update channel...
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0publish_update_channel.ps1" -Repo "%REPO%" -Version "%VERSION%" -VersionCode "%VERSION_CODE%" -CiaPath "%CD%\%STAGE_DIR%\%CIA_NAME%" -ManifestPath "%CD%\%STAGE_DIR%\version.json"
if errorlevel 1 (
    echo.
    echo ERROR: The update channel upload failed. Nothing was released.
    pause
    exit /b 1
)

echo [4/7] Creating GitHub Release %TAG% ...
gh release create "%TAG%" "%STAGE_DIR%\%CIA_NAME%" "%STAGE_DIR%\version.json" --repo "%REPO%" --title "%TAG%" --notes "3DS MIDI Player %TAG%" --latest
if errorlevel 1 (
    echo.
    echo ERROR: GitHub Release creation failed.
    echo The O3DS update channel was uploaded, but the Release was not created.
    pause
    exit /b 1
)

echo [5/7] Checking the raw manifest...
powershell -NoProfile -Command "$ErrorActionPreference='Stop'; $u='https://raw.githubusercontent.com/%REPO%/update-channel/version.json'; $r=Invoke-WebRequest -UseBasicParsing -Uri $u; if($r.StatusCode -ne 200){throw ('HTTP '+$r.StatusCode)}; $null=$r.Content|ConvertFrom-Json; Write-Host ('  '+$u)"
if errorlevel 1 (
    echo WARNING: Release exists, but the raw manifest check failed.
)

echo [6/7] Files prepared in %STAGE_DIR%.
echo [7/7] Done.
echo.
echo Release:
echo   https://github.com/%REPO%/releases/tag/%TAG%
echo O3DS manifest:
echo   https://raw.githubusercontent.com/%REPO%/update-channel/version.json
echo O3DS CIA:
echo   https://raw.githubusercontent.com/%REPO%/update-channel/%CIA_NAME%
echo.
pause
exit /b 0
