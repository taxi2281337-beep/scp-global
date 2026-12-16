@echo off
setlocal enabledelayedexpansion
chcp 65001 >nul

where javac >nul 2>&1 || (echo [ERROR] javac not found in PATH & exit /b 1)

if "%FIREBASE_HOST%"=="" (echo [ERROR] Set FIREBASE_HOST env var & exit /b 1)
if "%FIREBASE_WEB_API_KEY%"=="" (echo [ERROR] Set FIREBASE_WEB_API_KEY env var & exit /b 1)
if "%FIREBASE_ROOT%"=="" set "FIREBASE_ROOT=/scp_global"
if "%VERSION_NAME%"=="" set "VERSION_NAME=5.5.0"
if "%VERSION_CODE%"=="" set "VERSION_CODE=55"

set "SDK_DIR="
if defined ANDROID_HOME if exist "%ANDROID_HOME%\platforms" set "SDK_DIR=%ANDROID_HOME%"
if not defined SDK_DIR if exist "C:\Android\Sdk\platforms" set "SDK_DIR=C:\Android\Sdk"
if not defined SDK_DIR if exist "%LOCALAPPDATA%\Android\Sdk\platforms" set "SDK_DIR=%LOCALAPPDATA%\Android\Sdk"
if not defined SDK_DIR (echo [ERROR] Android SDK not found & exit /b 1)

for /f "delims=" %%D in ('dir /b /ad /on "%SDK_DIR%\build-tools"') do set "BUILD_TOOLS=%SDK_DIR%\build-tools\%%D"
for /f "delims=" %%D in ('dir /b /ad /on "%SDK_DIR%\platforms\android-*"') do set "PLATFORM_DIR=%SDK_DIR%\platforms\%%D"
set "ANDROID_JAR=%PLATFORM_DIR%\android.jar"

cd /d "%~dp0"
if exist build rmdir /s /q build
mkdir build\res_flat build\gen\com\scpglobal\overlay build\classes build\dex

(
  echo package com.scpglobal.overlay;
  echo public final class BuildConfig {
  echo     private BuildConfig^(^) {}
  echo     public static final String FIREBASE_HOST = "%FIREBASE_HOST%";
  echo     public static final String FIREBASE_ROOT = "%FIREBASE_ROOT%";
  echo     public static final String WEB_API_KEY   = "%FIREBASE_WEB_API_KEY%";
  echo     public static final String VERSION_NAME  = "%VERSION_NAME%";
  echo }
) > build\gen\com\scpglobal\overlay\BuildConfig.java

"%BUILD_TOOLS%\aapt2.exe" compile --dir app\src\main\res -o build\res_flat\res.zip || exit /b 1
"%BUILD_TOOLS%\aapt2.exe" link -I "%ANDROID_JAR%" --manifest app\src\main\AndroidManifest.xml --min-sdk-version 24 --target-sdk-version 34 --version-code %VERSION_CODE% --version-name "%VERSION_NAME%" --java build\gen --auto-add-overlay -o build\app-unaligned.apk build\res_flat\res.zip || exit /b 1

powershell -NoProfile -Command "$q=[char]34; $f=(Get-ChildItem -Recurse -Filter *.java app\src\main\java,build\gen).FullName | ForEach-Object { $q+($_ -replace '\\','/')+$q }; [IO.File]::WriteAllLines((Join-Path (Get-Location) 'build\sources.txt'), $f)" || exit /b 1
javac -source 1.8 -target 1.8 -encoding UTF-8 -bootclasspath "%ANDROID_JAR%" -d build\classes @build\sources.txt || exit /b 1

set "CLASS_LIST="
for /r build\classes %%F in (*.class) do set "CLASS_LIST=!CLASS_LIST! "%%F""
call "%BUILD_TOOLS%\d8.bat" --min-api 24 --lib "%ANDROID_JAR%" --output build\dex !CLASS_LIST! || exit /b 1

powershell -NoProfile -Command "Add-Type -AssemblyName System.IO.Compression.FileSystem; $z=[System.IO.Compression.ZipFile]::Open((Resolve-Path 'build\app-unaligned.apk').Path,'Update'); $e=$z.GetEntry('classes.dex'); if($e){$e.Delete()}; [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($z,(Resolve-Path 'build\dex\classes.dex').Path,'classes.dex',[System.IO.Compression.CompressionLevel]::Optimal)|Out-Null; $z.Dispose()" || exit /b 1

"%BUILD_TOOLS%\zipalign.exe" -f -p 4 build\app-unaligned.apk build\app-aligned.apk || exit /b 1

if not exist "%ANDROID_KEYSTORE_PATH%" (
  if "%ALLOW_DEV_KEYSTORE%"=="1" (
    set "ANDROID_KEYSTORE_PATH=build\dev-debug.jks"
    set "ANDROID_KEY_ALIAS=devkey"
    set "ANDROID_KEYSTORE_PASS=devpass123"
    set "ANDROID_KEY_PASS=devpass123"
    keytool -genkeypair -noprompt -keystore build\dev-debug.jks -alias devkey -keyalg RSA -keysize 2048 -validity 365 -storepass devpass123 -keypass devpass123 -dname "CN=SCPGlobalDev, O=Dev, C=US" || exit /b 1
  ) else (
    echo [ERROR] Set ANDROID_KEYSTORE_PATH or ALLOW_DEV_KEYSTORE=1
    exit /b 1
  )
)

call "%BUILD_TOOLS%\apksigner.bat" sign --ks "%ANDROID_KEYSTORE_PATH%" --ks-key-alias "%ANDROID_KEY_ALIAS%" --ks-pass "pass:%ANDROID_KEYSTORE_PASS%" --key-pass "pass:%ANDROID_KEY_PASS%" --out build\SCPGlobal-Android.apk build\app-aligned.apk || exit /b 1
call "%BUILD_TOOLS%\apksigner.bat" verify build\SCPGlobal-Android.apk || exit /b 1

echo [SUCCESS] Ready: %~dp0build\SCPGlobal-Android.apk
