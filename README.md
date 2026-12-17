# SCP Global

Клиентский оверлей чата для RP-сервера Area-124 в Roblox (Windows, Android и веб-клиент для iOS). Работает через Firebase Realtime Database, поддерживает рацию, фильтр дистанции и привязку аккаунта по 4-значному коду в игре.

Серверный Luau-аддон для Roblox в репозиторий не входит.

## Скачать готовые сборки

Готовые `SCPGlobal-Windows.zip` и `SCPGlobal-Android.apk` публикуются в разделе **Releases**.

## Структура

* `desktop/` — Windows-оверлей на C++20 (Direct2D/DirectComposition, WinHTTP, DXGI + OCR, Discord RPC).
* `android/` — плавающий оверлей поверх Roblox на Android (чистый Android SDK, сборка через `build_apk.sh` / `build_apk.bat`).
* `web-ios/` — веб-клиент (PWA) для Safari на iOS/iPadOS с выводом ленты в PiP.
* `firebase/firebase.rules.json` — правила доступа к Realtime Database.

## Конфигурация

В коде нет зашитых ключей. Параметры Firebase передаются при сборке через переменные окружения (или GitHub Secrets), либо задаются локально:

* **Windows:** положить `config.json` рядом с `scp_global_overlay.exe` (пример в `desktop/config.example.json`) или передать `-DSCP_FIREBASE_HOST`, `-DSCP_FIREBASE_ROOT`, `-DSCP_FIREBASE_API_KEY` в CMake.
* **Android:** задать `FIREBASE_HOST`, `FIREBASE_WEB_API_KEY` и параметры keystore перед запуском `build_apk.sh` / `build_apk.bat` (для локального теста можно выставить `ALLOW_DEV_KEYSTORE=1`).
* **Web / iOS:** скопировать `web-ios/config.example.js` в `web-ios/config.js` и заполнить свои поля.

## Локальная сборка

Windows (Visual Studio 2022 + CMake):
```powershell
cd desktop
.\build_windows.bat
```

Android (Linux / macOS, требуется установленный Android SDK и JDK 17):
```bash
cd android
export FIREBASE_HOST="your-project.europe-west1.firebasedatabase.app"
export FIREBASE_WEB_API_KEY="your-key"
export ALLOW_DEV_KEYSTORE=1
./build_apk.sh
```

## Сборка релизов через GitHub Actions

В **Settings → Secrets and variables → Actions** добавь:
`FIREBASE_HOST`, `FIREBASE_ROOT`, `FIREBASE_WEB_API_KEY`, и опционально `DISCORD_APP_ID`, `OWNER_USER_ID`, `ANDROID_KEYSTORE_B64`, `ANDROID_KEY_ALIAS`, `ANDROID_KEYSTORE_PASS`, `ANDROID_KEY_PASS`.

В **Settings → Actions → General → Workflow permissions** включи **Read and write permissions**.
После пуша тега вида `v5.5.0` workflow `.github/workflows/release.yml` соберёт `.exe`, `.apk` и архив `web-ios` и прикрепит их к релизу.
