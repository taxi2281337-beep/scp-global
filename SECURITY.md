# Security Policy

## Secret Management
This repository contains **no production credentials, Firebase URLs, API keys, or signing keystores**.
All environment-specific values are injected at build time via environment variables or GitHub Actions Secrets:

| Secret Name | Used By | Purpose |
| :--- | :--- | :--- |
| `FIREBASE_HOST` | Android, Desktop, Addon, Web/iOS | Firebase Realtime Database hostname |
| `FIREBASE_ROOT` | Android, Desktop, Addon, Web/iOS | Root database path (default `/scp_global`) |
| `FIREBASE_WEB_API_KEY` | Android, Desktop, Web/iOS | Firebase Identity Toolkit API key (restrict to Identity Toolkit + Token Service APIs in Google Cloud Console) |
| `FIREBASE_AUTH_SECRET` | Roblox Server Addon | Server-side database credential for protected paths (`/server`, `/players`, `/verify_codes`) |
| `ANDROID_KEYSTORE_B64` | Android CI | Base64-encoded `.jks` signing keystore |
| `ANDROID_KEY_ALIAS` | Android CI | Keystore alias |
| `ANDROID_KEYSTORE_PASS` | Android CI | Keystore password |
| `ANDROID_KEY_PASS` | Android CI | Key password |

## Database Security
Deploy `firebase/firebase.rules.json` to your Firebase Realtime Database before exposing client builds.
Client apps authenticate anonymously via Firebase Auth and automatically refresh their ID tokens before the 1-hour TTL expires.
