# SCP Global — Cross-Platform RP Chat Overlay

Cross-platform in-game RP chat system for Roblox SCP:RP custom servers (Area-124), featuring real-time 3D bubbles, radio channels, proximity filtering, and 4-digit in-game account verification.

## Architecture

```text
+-------------------+        HTTPS REST        +---------------------------+
| Roblox Server     | <----------------------> | Firebase Realtime DB      |
| Luau Bridge 6.7   |   /server, /players,     | (firebase/firebase.rules) |
| (3D Frame Bubbles)|   /messages, /verify_*   +-------------+-------------+
+-------------------+                                        |
                                     +-----------------------+-----------------------+
                                     |                       |                       |
                                     v                       v                       v
                          +--------------------+  +--------------------+  +--------------------+
                          | Android Overlay    |  | Windows Overlay    |  | Web / iOS PWA      |
                          | (Pure SDK / Java)  |  | (Win32 / C++20)    |  | (Safari + PiP)     |
                          +--------------------+  +--------------------+  +--------------------+
```

## Repository Layout

* `android/` — Floating Android overlay app (`data/`, `domain/`, `ui/` layers, automatic Firebase token refresh, proximity filter, zero Gradle overhead).
* `roblox-addon/` — Readable Luau bridge source (`src/bridge.lua`) with 3-tier adaptive head tracking, batched Firebase auto-cleanup, and a Python build script (`scripts/build_addon.py`) that outputs a compact `<35 KB` file for SCP:RP Server Addons.
* `web-ios/` — Installable iOS/iPadOS Progressive Web App with Picture-in-Picture live chat feed and externalized `config.js`.
* `desktop/` — Integration scaffold, `CMakeLists.example.txt`, and RAII/TokenManager C++ headers for the Windows overlay client.
* `firebase/` — Hardened Realtime Database security rules (`firebase.rules.json`).
* `.github/workflows/release.yml` — Automated CI/CD pipeline that builds signed `.apk`, Windows `.exe` (when `desktop/CMakeLists.txt` is present), `SCP_Global_Bridge_Slim.lua`, and `SCPGlobal-iOS-PWA.zip`, attaching them to GitHub Releases.

## Quick Setup (GitHub Releases for `.exe` and `.apk`)

1. Create a **new public repository** on GitHub and push this clean repository (never flip a private repo that has old secrets in Git history).
2. In **Settings → Secrets and variables → Actions**, add the secrets listed in `SECURITY.md`.
3. In **Settings → Actions → General → Workflow permissions**, enable **Read and write permissions**.
4. Deploy `firebase/firebase.rules.json` in your Firebase Console → Realtime Database → Rules.
5. Push a version tag (`git tag v5.5.0 && git push origin v5.5.0`) or create a release on GitHub.
   GitHub Actions will automatically build and attach downloadable artifacts to `releases/latest`.

## Local Builds

### Roblox Luau Addon
```bash
FIREBASE_HOST="your-project.europe-west1.firebasedatabase.app" \
FIREBASE_ROOT="/scp_global" \
FIREBASE_AUTH_SECRET="optional_secret" \
python3 roblox-addon/scripts/build_addon.py
```
Output: `roblox-addon/dist/SCP_Global_Bridge_Slim.lua`.

### Android APK (Linux / macOS)
```bash
cd android
export FIREBASE_HOST="your-project.europe-west1.firebasedatabase.app"
export FIREBASE_WEB_API_KEY="YOUR_KEY"
export ALLOW_DEV_KEYSTORE=1
./build_apk.sh
```
Output: `android/build/SCPGlobal-Android.apk`. On Windows (without WSL), use `android/build_apk.bat`.

### Web / iOS PWA
Copy `web-ios/config.example.js` to `web-ios/config.js`, fill in your Firebase values, and deploy `web-ios/` to any HTTPS static host (Cloudflare Pages, Firebase Hosting, Netlify).
