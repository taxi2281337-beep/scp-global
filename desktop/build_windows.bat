@echo off
cd /d "%~dp0"

if "%FIREBASE_ROOT%"=="" set "FIREBASE_ROOT=/scp_global"

cmake -B build -G "Visual Studio 17 2022" -A x64 ^
  -DSCP_FIREBASE_HOST="%FIREBASE_HOST%" ^
  -DSCP_FIREBASE_ROOT="%FIREBASE_ROOT%" ^
  -DSCP_FIREBASE_API_KEY="%FIREBASE_WEB_API_KEY%" ^
  -DSCP_DISCORD_APP_ID="%DISCORD_APP_ID%" ^
  -DSCP_OWNER_USER_ID="%OWNER_USER_ID%"
if errorlevel 1 exit /b 1

cmake --build build --config Release
if errorlevel 1 exit /b 1

echo Built: build\Release\scp_global_overlay.exe
