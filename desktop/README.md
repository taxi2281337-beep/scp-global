# SCP Global — Desktop Client (Windows C++)

Drop your local C++ overlay sources (`src/`, `resources/`) into this folder before committing to your public repository:

1. Remove `src/security/Guard.hpp` and replace every `OBF_STR("...")` / `OBF_WSTR(L"...")` with plain string literals.
2. In `Config.hpp`, replace hardcoded host/root/API key strings with the compile-time macros `SCP_FIREBASE_HOST`, `SCP_FIREBASE_ROOT`, `SCP_FIREBASE_API_KEY` (with optional override from `config.json` next to the `.exe`).
3. Rename `CMakeLists.example.txt` to `CMakeLists.txt` (once `desktop/CMakeLists.txt` exists, `.github/workflows/release.yml` will automatically compile and attach `SCPGlobal-Windows.zip` to every GitHub Release).
4. Use `src/core/ScopedHInternet.hpp` and `src/core/TokenManager.hpp` included here to replace raw WinHTTP handles and add 1-hour Firebase token auto-refresh.
