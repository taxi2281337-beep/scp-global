#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <mmsystem.h>
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <chrono>
#include <random>
#include <algorithm>
#include <cwctype>
#include <cctype>
#include <ctime>
#include <cstdio>

#include "core/Config.hpp"
#include "core/FirebaseTransport.hpp"
#include "core/DiscordRpcClient.hpp"
#include "tracking/PlayerTracker.hpp"
#include "tracking/ScreenOcrTracker.hpp"
#include "tracking/RobloxAccountDetector.hpp"
#include "rp/ProximityManager.hpp"
#include "render/BubbleAnimator.hpp"
#include "render/BubbleRenderer.hpp"
#include "window/RobloxTracker.hpp"
#include "window/OverlayWindow.hpp"

static std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(len, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], len, nullptr, nullptr);
    return s;
}

static std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(len, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], len);
    return w;
}

static std::string generateBioCode() {
    auto seed = (unsigned int)std::chrono::system_clock::now().time_since_epoch().count();
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> dist(1000, 9999);
    return "SCPG-" + std::to_string(dist(rng));
}

static void copyToClipboard(HWND hwnd, const std::string& text) {
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, text.size() + 1);
    if (hMem) {
        memcpy(GlobalLock(hMem), text.c_str(), text.size() + 1);
        GlobalUnlock(hMem);
        SetClipboardData(CF_TEXT, hMem);
    }
    CloseClipboard();
}

static std::wstring readClipboardUnicode(HWND hwnd) {
    std::wstring result;
    if (!OpenClipboard(hwnd)) return result;
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData) {
        const wchar_t* pText = static_cast<const wchar_t*>(GlobalLock(hData));
        if (pText) {
            result = pText;
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
    // Убираем \r, оставляем \n и печатные символы
    std::wstring clean;
    clean.reserve(result.size());
    for (wchar_t c : result) {
        if (c == L'\r') continue;
        if (c == L'\n' || c >= 32) clean.push_back(c);
    }
    return clean;
}

static constexpr UINT WM_TRAYICON = WM_APP + 1;
static constexpr UINT ID_TRAY_BIO = 1001;
static constexpr UINT ID_TRAY_RESET = 1002;
static constexpr UINT ID_TRAY_EXIT = 1003;
static constexpr UINT ID_TRAY_DISCORD_RPC = 1004;
static constexpr UINT ID_TRAY_FORCE_RADIO = 1005;
static std::string g_discordAppId;
static std::string g_ownerUserId;

struct AppContext {
    AppConfig cfg;
    std::unique_ptr<FirebaseTransport> transport;
    PlayerTracker players;
    BubbleAnimator animator;
    BubbleRenderer renderer;
    OverlayWindow window;

    std::mutex uiMutex;
    OverlayHudState hud;
    std::chrono::steady_clock::time_point lastChatActivity = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point lastCaretAction = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point lastSendTime = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    NOTIFYICONDATAW trayNid{};
    bool trayAdded = false;
    std::string lastDetectedRobloxId;
    ScreenOcrTracker* ocrPtr = nullptr;
    std::unordered_map<std::string, ModeratorRecord> moderators;
    std::chrono::steady_clock::time_point toastUntil = std::chrono::steady_clock::now();
    bool manual3dOverride = false;
    bool prevHoldingRadio = false;
    std::atomic<bool> serverHasInvApi{false};
    std::atomic<bool> robloxRunning{false};
    int64_t sessionStartUnix = 0;
    DiscordRpcClient* discordRpc = nullptr;
    std::atomic<bool> running{true};
    std::atomic<bool> forceRedraw{true};
    HWND robloxHwnd = nullptr;
    std::string activeDragPanel;
    float dragLastX = 0.0f;
    float dragLastY = 0.0f;
};

static AppContext* g_app = nullptr;

static void copyUnicodeToClipboard(HWND hwnd, const std::wstring& text) {
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hMem) {
        memcpy(GlobalLock(hMem), text.c_str(), bytes);
        GlobalUnlock(hMem);
        SetClipboardData(CF_UNICODETEXT, hMem);
    }
    CloseClipboard();
}

static void showToast(const std::string& msg, int durationMs = 3800) {
    if (!g_app) return;
    std::lock_guard<std::mutex> lock(g_app->uiMutex);
    g_app->hud.toastMsg = msg;
    g_app->hud.toastAlpha = 1.0f;
    g_app->toastUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(durationMs);
    g_app->forceRedraw.store(true, std::memory_order_relaxed);
}

static void refreshModFlagsLocked() {
    if (!g_app) return;
    const std::string& uid = g_app->cfg.userId;
    bool owner = (!uid.empty() && uid == g_ownerUserId);
    bool mod = owner || (!uid.empty() && g_app->moderators.find(uid) != g_app->moderators.end());
    g_app->hud.isOwner = owner;
    g_app->hud.isModerator = mod;
    if (!mod) {
        g_app->hud.modLogsOpen = false;
    }
}

static void triggerRefreshModLogs(bool notifyToast) {
    std::thread([notifyToast]() {
        if (!g_app || !g_app->transport) return;
        bool ok = false;
        auto logs = g_app->transport->fetchChatLogs(ok);
        if (ok) {
            g_app->animator.mergeLogHistory(logs);
            if (notifyToast) {
                showToast("Логи обновил (" + std::to_string(logs.size()) + " за 30 мин)", 2600);
            }
        } else if (notifyToast) {
            showToast("Не получилось подгрузить логи с сервера", 3000);
        }
    }).detach();
}

static std::string toLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = (char)std::tolower((unsigned char)c);
    return out;
}

static bool tryHandleModCommand(const std::string& rawText, const std::string& localUid, bool isOwner) {
    // Обрезаем пробелы по краям
    size_t a = rawText.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return false;
    size_t b = rawText.find_last_not_of(" \t\r\n");
    std::string trimmed = rawText.substr(a, b - a + 1);

    // Поддерживаем форматы: "mod nick", "/mod nick", ":mod nick", "unmod nick", "mods"
    std::string body = trimmed;
    if (!body.empty() && (body[0] == '/' || body[0] == ':' || body[0] == '!')) {
        body = body.substr(1);
    }

    size_t sp = body.find(' ');
    std::string cmd = toLowerAscii((sp == std::string::npos) ? body : body.substr(0, sp));
    std::string arg;
    if (sp != std::string::npos) {
        size_t a2 = body.find_first_not_of(" \t", sp);
        if (a2 != std::string::npos) {
            size_t b2 = body.find_last_not_of(" \t");
            arg = body.substr(a2, b2 - a2 + 1);
        }
    }

    if (cmd != "mod" && cmd != "unmod" && cmd != "mods") {
        return false;
    }

    if (cmd == "mods") {
        std::string listStr;
        {
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            for (const auto& kv : g_app->moderators) {
                if (!listStr.empty()) listStr += ", ";
                listStr += kv.second.username.empty() ? kv.first : kv.second.username;
            }
        }
        showToast(listStr.empty() ? "Модераторов пока нет" : ("Модераторы: " + listStr), 4500);
        return true;
    }

    if (!isOwner && localUid != g_ownerUserId) {
        showToast("Это может делать только владелец", 3500);
        return true;
    }

    if (arg.empty()) {
        showToast("Пиши так: " + cmd + " <ник>", 3200);
        return true;
    }

    bool grant = (cmd == "mod");
    showToast((grant ? "Выдаю модерку " : "Снимаю модерку с ") + arg + "...", 2000);

    std::thread([arg, grant]() {
        if (!g_app || !g_app->transport) return;

        // 1. Сначала ищем среди игроков на сервере (точное или префиксное совпадение)
        std::string targetUid, targetName;
        std::string lowerArg = toLowerAscii(arg);
        auto allPlayers = g_app->players.getAllPlayers();
        for (const auto& kv : allPlayers) {
            std::string lu = toLowerAscii(kv.second.username);
            if (lu == lowerArg || (!lowerArg.empty() && lu.rfind(lowerArg, 0) == 0)) {
                targetUid = kv.second.userId;
                targetName = kv.second.username;
                if (lu == lowerArg) break;
            }
        }

        // 2. Если игрок не на сервере прямо сейчас — ищем через Roblox Users API
        if (targetUid.empty()) {
            std::string canonical, err;
            if (!FirebaseTransport::resolveRobloxUserId(arg, targetUid, canonical, err)) {
                showToast("Ошибка: " + err, 4000);
                return;
            }
            targetName = canonical.empty() ? arg : canonical;
        }

        std::string fbErr;
        if (g_app->transport->setModerator(targetUid, targetName, grant, fbErr)) {
            {
                std::lock_guard<std::mutex> lock(g_app->uiMutex);
                if (grant) {
                    g_app->moderators[targetUid] = {targetUid, targetName, "mod"};
                } else {
                    g_app->moderators.erase(targetUid);
                }
                refreshModFlagsLocked();
            }
            showToast(
                (grant ? "Модерка выдана: " : "Модерка снята: ") + targetName,
                4200
            );
        } else {
            showToast("Сервер не принял запрос (" + fbErr + ")", 4000);
        }
    }).detach();

    return true;
}

static void closeModalsAndReturnFocus() {
    {
        std::lock_guard<std::mutex> lock(g_app->uiMutex);
        g_app->hud.inputOpen = false;
        g_app->hud.bioModalOpen = false;
        g_app->hud.modLogsOpen = false;
    }
    g_app->window.setClickThrough(true);
    if (g_app->robloxHwnd) SetForegroundWindow(g_app->robloxHwnd);
}

static void sendCurrentMessage() {
    std::string textUtf8, uid, myName, myTeam;
    bool isVerified = false;
    bool cooldownHit = false;
    auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(g_app->uiMutex);
        textUtf8 = wideToUtf8(g_app->hud.inputText);
        uid = g_app->cfg.userId;
        isVerified = g_app->cfg.bioVerified;
        if (!textUtf8.empty() && !uid.empty() && isVerified) {
            auto diffMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - g_app->lastSendTime).count();
            if (diffMs < 700) {
                cooldownHit = true;
            } else {
                g_app->lastSendTime = now;
            }
        }
        if (!cooldownHit) {
            g_app->hud.inputText.clear();
            g_app->hud.inputCaret = 0;
            g_app->hud.inputOpen = false;
            g_app->hud.modLogScrollOffset = 0;
            g_app->lastChatActivity = now;
        }
    }

    if (cooldownHit) return;

    if (textUtf8.empty()) {
        g_app->window.setClickThrough(true);
        if (g_app->robloxHwnd) SetForegroundWindow(g_app->robloxHwnd);
        return;
    }
    if (uid.empty() || !isVerified) {
        {
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            g_app->hud.bioModalOpen = true;
            g_app->hud.bioStatusMsg = "Сначала привяжи свой аккаунт Roblox через Bio.";
        }
        g_app->window.setClickThrough(false);
        g_app->window.focusWindow();
        return;
    }

    g_app->window.setClickThrough(true);
    if (g_app->robloxHwnd) SetForegroundWindow(g_app->robloxHwnd);

    // Перехват команд модерации (mod <ник> / unmod <ник> / mods) — не отправляются в пузырь чата!
    bool isOwnerNow = false;
    {
        std::lock_guard<std::mutex> lock(g_app->uiMutex);
        isOwnerNow = g_app->hud.isOwner;
    }
    if (tryHandleModCommand(textUtf8, uid, isOwnerNow)) {
        return;
    }

    bool sendAsRadio = false;
    bool canRadio = false;
    {
        std::lock_guard<std::mutex> lock(g_app->uiMutex);
        canRadio = g_app->hud.hasRadio || g_app->hud.forceRadioOverlay;
        sendAsRadio = canRadio && g_app->hud.radioInputMode;
    }

    // Поддержка быстрого префикса /r <текст> для отправки в рацию, если рация есть
    if (canRadio && textUtf8.size() > 3 &&
        (textUtf8.rfind("/r ", 0) == 0 || textUtf8.rfind("/R ", 0) == 0)) {
        sendAsRadio = true;
        textUtf8 = textUtf8.substr(3);
        size_t ns = textUtf8.find_first_not_of(" \t");
        if (ns == std::string::npos) return;
        textUtf8 = textUtf8.substr(ns);
    }

    std::string sendMode = sendAsRadio ? "radio" : "normal";

    PlayerRecord me;
    if (g_app->players.getPlayer(uid, me)) {
        myName = me.username.empty() ? uid : me.username;
        myTeam = me.team;
    } else {
        myName = g_app->cfg.verifiedUsername.empty() ? uid : g_app->cfg.verifiedUsername;
    }

    std::thread([textUtf8, sendMode, uid, myName, myTeam]() {
        if (!g_app || !g_app->transport) return;
        std::string err, msgId;
        bool ok = g_app->transport->sendDirectMessage(uid, myName, myTeam, textUtf8, sendMode, sendMode == "radio" ? "SITE" : "", err, &msgId);
        if (ok) {
            g_app->transport->markSeen(msgId);
            InboxMessage localMsg;
            localMsg.id = msgId;
            localMsg.senderId = uid;
            localMsg.senderName = myName;
            localMsg.senderTeam = myTeam;
            localMsg.text = textUtf8;
            localMsg.mode = sendMode;
            localMsg.channel = (sendMode == "radio") ? "SITE" : "";
            localMsg.distanceKnown = false;
            localMsg.distance = 0.0;
            g_app->animator.pushMessage(localMsg, 1.02f, 1.0f);
            if (sendMode == "radio") {
                std::lock_guard<std::mutex> lock(g_app->uiMutex);
                g_app->hud.radioScrollOffset = 0;
            }
            if (g_app->ocrPtr) {
                g_app->ocrPtr->setTrackedNames(g_app->animator.getActiveSenderNames());
                g_app->ocrPtr->wakeUp();
            }
        }
        {
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            g_app->hud.lastSendError = ok ? "" : err;
        }
        if (!ok) {
            showToast("Не отправилось: " + err, 3600);
        }
    }).detach();
}

static void triggerBioVerification() {
    std::string nickOrId, code;
    {
        std::lock_guard<std::mutex> lock(g_app->uiMutex);
        nickOrId = g_app->hud.bioUsernameInput;
        code = g_app->hud.verifyCodeInput;
        g_app->hud.bioStatusMsg = "Проверяю код...";
    }

    std::thread([nickOrId, code]() {
        auto res = g_app->transport->verifyInGameCode(nickOrId, code);
        bool verified = false;
        {
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            if (!res.userId.empty()) {
                g_app->hud.userId = res.userId;
            }
            if (res.verified) {
                g_app->cfg.userId = res.userId;
                g_app->cfg.verifiedUsername = res.username;
                g_app->cfg.bioVerified = true;
                g_app->cfg.upsertSavedAccount(res.userId, res.username);
                g_app->cfg.save();

                g_app->hud.userId = res.userId;
                g_app->hud.bioVerified = true;
                g_app->hud.verifiedUsername = res.username;
                g_app->hud.bioUsernameInput = res.username;
                g_app->hud.savedAccounts = g_app->cfg.savedAccounts;
                g_app->hud.bioStatusMsg = "Готово! Привязан " + res.username;
                g_app->hud.bioModalOpen = false;
                refreshModFlagsLocked();
                verified = true;
            } else {
                g_app->hud.bioStatusMsg = "Ошибка: " + res.error;
            }
        }
        if (verified) {
            g_app->window.setClickThrough(true);
            if (g_app->robloxHwnd) SetForegroundWindow(g_app->robloxHwnd);
        }
    }).detach();
}

static void handleButtonClick(const std::string& id) {
    if (id.empty()) return;

    if (id == "focus_chat_input") {
        {
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            g_app->hud.inputOpen = true;
            g_app->lastChatActivity = std::chrono::steady_clock::now();
        }
        g_app->window.setClickThrough(false);
        g_app->window.focusWindow();
        return;
    }
    if (id == "open_bio") {
        PlayerRecord me;
        std::string curUid;
        {
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            curUid = g_app->cfg.userId;
        }
        bool foundMe = !curUid.empty() && g_app->players.getPlayer(curUid, me);
        {
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            g_app->hud.inputOpen = false;
            g_app->hud.bioModalOpen = true;
            g_app->hud.bioStatusMsg.clear();
            if (g_app->hud.bioUsernameInput.empty() && foundMe && !me.username.empty()) {
                g_app->hud.bioUsernameInput = me.username;
            }
        }
        g_app->window.setClickThrough(false);
        g_app->window.focusWindow();
        return;
    }
    if (id == "focus_bio_nick") {
        std::lock_guard<std::mutex> lock(g_app->uiMutex);
        g_app->hud.bioFocusField = 0;
        return;
    }
    if (id == "focus_bio_code") {
        std::lock_guard<std::mutex> lock(g_app->uiMutex);
        g_app->hud.bioFocusField = 1;
        return;
    }
    if (id == "request_verify_code") {
        std::string nick;
        {
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            nick = g_app->hud.bioUsernameInput;
            g_app->hud.bioStatusMsg = "Отправляю код на экран в игре...";
            g_app->hud.bioFocusField = 1;
            g_app->hud.verifyCodeInput.clear();
        }
        std::thread([nick]() {
            std::string uid, uname, err;
            bool ok = g_app->transport->requestInGameVerifyCode(nick, uid, uname, err);
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            if (ok) {
                g_app->hud.userId = uid;
                if (!uname.empty()) g_app->hud.bioUsernameInput = uname;
                g_app->hud.bioStatusMsg = "Код отправлен! Посмотри плашку вверху экрана игры.";
            } else {
                g_app->hud.bioStatusMsg = "Ошибка: " + err;
            }
            g_app->forceRedraw.store(true, std::memory_order_relaxed);
        }).detach();
        return;
    }
    if (id == "verify_bio") {
        triggerBioVerification();
        return;
    }
    if (id.rfind("pick_acc_", 0) == 0) {
        std::string uid = id.substr(9);
        bool switched = false;
        {
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            if (const auto* acc = g_app->cfg.findSavedAccount(uid)) {
                g_app->cfg.userId = acc->userId;
                g_app->cfg.verifiedUsername = acc->username;
                g_app->cfg.bioVerified = true;
                g_app->cfg.save();

                g_app->hud.userId = acc->userId;
                g_app->hud.verifiedUsername = acc->username;
                g_app->hud.bioVerified = true;
                g_app->hud.bioUsernameInput = acc->username;
                g_app->hud.bioStatusMsg = "Переключил на " + acc->username;
                g_app->hud.bioModalOpen = false;
                refreshModFlagsLocked();
                switched = true;
            }
        }
        if (switched) {
            g_app->window.setClickThrough(true);
            if (g_app->robloxHwnd) SetForegroundWindow(g_app->robloxHwnd);
        }
        return;
    }
    if (id.rfind("del_acc_", 0) == 0) {
        std::string uid = id.substr(8);
        std::lock_guard<std::mutex> lock(g_app->uiMutex);
        g_app->cfg.removeSavedAccount(uid);
        g_app->cfg.save();
        g_app->hud.userId = g_app->cfg.userId;
        g_app->hud.verifiedUsername = g_app->cfg.verifiedUsername;
        g_app->hud.bioVerified = g_app->cfg.bioVerified;
        g_app->hud.savedAccounts = g_app->cfg.savedAccounts;
        refreshModFlagsLocked();
        g_app->hud.bioStatusMsg = "Аккаунт убран из списка.";
        return;
    }
    if (id == "toggle_radio_collapse") {
        std::lock_guard<std::mutex> lock(g_app->uiMutex);
        g_app->hud.radioCollapsed = !g_app->hud.radioCollapsed;
        g_app->cfg.radioCollapsed = g_app->hud.radioCollapsed;
        g_app->cfg.save();
        return;
    }
    if (id == "toggle_radio_input") {
        std::lock_guard<std::mutex> lock(g_app->uiMutex);
        if (g_app->hud.hasRadio || g_app->hud.forceRadioOverlay) {
            g_app->hud.radioInputMode = !g_app->hud.radioInputMode;
            g_app->lastChatActivity = std::chrono::steady_clock::now();
        }
        return;
    }
    if (id == "toggle_3d_mode") {
        bool nowNative = false;
        bool srvSupported = false;
        {
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            srvSupported = g_app->hud.serverSupportsNative3d;
            if (!srvSupported && !g_app->hud.native3dMode) {
                nowNative = false;
            } else {
                g_app->manual3dOverride = true;
                g_app->hud.native3dMode = !g_app->hud.native3dMode;
                nowNative = g_app->hud.native3dMode;
            }
        }
        if (!srvSupported && !nowNative) {
            showToast("Серверный 3D-аддон сейчас не отвечает, оставил режим 60FPS", 3400);
            return;
        }
        if (g_app->ocrPtr) {
            g_app->ocrPtr->setEnabled(!nowNative);
        }
        showToast(nowNative ? "Режим 3D: из игры" : "Режим 3D: оверлей 60FPS", 2400);
        return;
    }
    if (id == "toggle_mod_logs") {
        bool opened = false;
        {
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            if (g_app->hud.isModerator || g_app->hud.isOwner) {
                g_app->hud.modLogsOpen = !g_app->hud.modLogsOpen;
                g_app->hud.modLogScrollOffset = 0;
                opened = g_app->hud.modLogsOpen;
            }
        }
        if (opened) {
            triggerRefreshModLogs(false);
        }
        return;
    }
    if (id == "refresh_mod_logs") {
        triggerRefreshModLogs(true);
        return;
    }
    if (id == "copy_mod_logs") {
        auto history = g_app->animator.getRecentLog(200);
        std::wstring out;
        for (const auto& m : history) {
            wchar_t tbuf[32] = L"[--:--:--] ";
            if (m.serverTime > 0) {
                time_t t = (time_t)m.serverTime;
                struct tm tmBuf{};
                if (localtime_s(&tmBuf, &t) == 0) {
                    swprintf_s(tbuf, L"[%02d:%02d:%02d] ", tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
                }
            }
            out += tbuf;
            out += (m.mode == "radio" ? L"[RADIO] " : L"") + utf8ToWide(m.senderName) + L" (" + utf8ToWide(m.senderId) + L"): " + utf8ToWide(m.text) + L"\r\n";
        }
        if (!out.empty()) {
            copyUnicodeToClipboard(g_app->window.hwnd(), out);
            showToast("Скопировал " + std::to_string(history.size()) + " строк в буфер", 2400);
        } else {
            showToast("В логах пока пусто", 2200);
        }
        return;
    }
    if (id == "close_mod_logs") {
        {
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            g_app->hud.modLogsOpen = false;
        }
        if (g_app->robloxHwnd) SetForegroundWindow(g_app->robloxHwnd);
        return;
    }
    if (id == "close_bio") {
        closeModalsAndReturnFocus();
        return;
    }
}

static LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!g_app) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_CHAR || msg == WM_KEYDOWN || msg == WM_MOUSEMOVE ||
        msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_MOUSEWHEEL) {
        g_app->forceRedraw.store(true, std::memory_order_relaxed);
    }

    switch (msg) {
        case WM_TRAYICON: {
            if (lParam == WM_RBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
                HMENU hMenu = CreatePopupMenu();
                if (hMenu) {
                    bool rpcOn = true;
                    {
                        std::lock_guard<std::mutex> lock(g_app->uiMutex);
                        rpcOn = g_app->cfg.discordRpcEnabled;
                    }
                    AppendMenuW(hMenu, MF_STRING, ID_TRAY_BIO, L"Аккаунты и Bio (F4)");
                    bool forceRad = false;
                    {
                        std::lock_guard<std::mutex> lock(g_app->uiMutex);
                        forceRad = g_app->hud.forceRadioOverlay;
                    }
                    AppendMenuW(hMenu, MF_STRING | (rpcOn ? MF_CHECKED : MF_UNCHECKED), ID_TRAY_DISCORD_RPC, L"Статус в Discord (Area 124)");
                    AppendMenuW(hMenu, MF_STRING | (forceRad ? MF_CHECKED : MF_UNCHECKED), ID_TRAY_FORCE_RADIO, L"Всегда показывать оверлей рации (F8)");
                    AppendMenuW(hMenu, MF_STRING, ID_TRAY_RESET, L"Сбросить позиции окон");
                    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(hMenu, MF_STRING, ID_TRAY_EXIT, L"Выход");
                    POINT pt{};
                    GetCursorPos(&pt);
                    SetForegroundWindow(hwnd);
                    TrackPopupMenu(hMenu, TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd, nullptr);
                    DestroyMenu(hMenu);
                }
            }
            return 0;
        }
        case WM_COMMAND: {
            UINT cmd = LOWORD(wParam);
            if (cmd == ID_TRAY_BIO) {
                {
                    std::lock_guard<std::mutex> lock(g_app->uiMutex);
                    g_app->hud.inputOpen = false;
                    g_app->hud.bioModalOpen = true;
                    g_app->hud.bioStatusMsg.clear();
                }
                g_app->window.setClickThrough(false);
                g_app->window.focusWindow();
                return 0;
            }
            if (cmd == ID_TRAY_RESET) {
                std::lock_guard<std::mutex> lock(g_app->uiMutex);
                g_app->cfg.chatOffsetX = g_app->cfg.chatOffsetY = 0.0f;
                g_app->cfg.pillOffsetX = g_app->cfg.pillOffsetY = 0.0f;
                g_app->cfg.bioOffsetX = g_app->cfg.bioOffsetY = 0.0f;
                g_app->cfg.modLogOffsetX = g_app->cfg.modLogOffsetY = 0.0f;
                g_app->cfg.radioOffsetX = g_app->cfg.radioOffsetY = 0.0f;
                g_app->cfg.radioCollapsed = false;
                g_app->hud.chatOffsetX = g_app->hud.chatOffsetY = 0.0f;
                g_app->hud.pillOffsetX = g_app->hud.pillOffsetY = 0.0f;
                g_app->hud.bioOffsetX = g_app->hud.bioOffsetY = 0.0f;
                g_app->hud.modLogOffsetX = g_app->hud.modLogOffsetY = 0.0f;
                g_app->hud.radioOffsetX = g_app->hud.radioOffsetY = 0.0f;
                g_app->hud.radioCollapsed = false;
                g_app->cfg.save();
                return 0;
            }
            if (cmd == ID_TRAY_FORCE_RADIO) {
                bool nowF = false;
                {
                    std::lock_guard<std::mutex> lock(g_app->uiMutex);
                    g_app->hud.forceRadioOverlay = !g_app->hud.forceRadioOverlay;
                    nowF = g_app->hud.forceRadioOverlay;
                }
                showToast(nowF ? "Рация: всегда на экране (F8)" : "Рация: показывается сама, когда есть в руках", 2600);
                return 0;
            }
            if (cmd == ID_TRAY_DISCORD_RPC) {
                bool nowOn = false;
                {
                    std::lock_guard<std::mutex> lock(g_app->uiMutex);
                    g_app->cfg.discordRpcEnabled = !g_app->cfg.discordRpcEnabled;
                    nowOn = g_app->cfg.discordRpcEnabled;
                    g_app->cfg.save();
                }
                if (g_app->discordRpc) {
                    g_app->discordRpc->setEnabled(nowOn);
                }
                showToast(nowOn ? "Статус в Discord включён" : "Статус в Discord выключен", 2400);
                return 0;
            }
            if (cmd == ID_TRAY_EXIT) {
                g_app->running = false;
                PostQuitMessage(0);
                return 0;
            }
            break;
        }
        case WM_SYSCOMMAND: {
            if ((wParam & 0xFFF0) == SC_KEYMENU) return 0;
            break;
        }
        case WM_ACTIVATE: {
            // Если пользователь кликнул снаружи чата в Roblox/другое окно — сразу закрываем ввод и отдаём управление игре
            if (LOWORD(wParam) == WA_INACTIVE) {
                bool shouldRelease = false;
                {
                    std::lock_guard<std::mutex> lock(g_app->uiMutex);
                    if (g_app->hud.inputOpen && !g_app->hud.bioModalOpen) {
                        g_app->hud.inputOpen = false;
                        shouldRelease = true;
                    }
                }
                if (shouldRelease) {
                    g_app->window.setClickThrough(true);
                }
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            bool overRadio = g_app->renderer.isPointInRadioPanel((float)pt.x, (float)pt.y);
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            if (overRadio && (g_app->hud.hasRadio || g_app->hud.forceRadioOverlay) && !g_app->hud.radioCollapsed) {
                if (delta > 0) g_app->hud.radioScrollOffset += 2;
                else g_app->hud.radioScrollOffset = std::max(0, g_app->hud.radioScrollOffset - 2);
            } else if (g_app->hud.modLogsOpen && (g_app->hud.isModerator || g_app->hud.isOwner)) {
                if (delta > 0) g_app->hud.modLogScrollOffset += 3;
                else g_app->hud.modLogScrollOffset = std::max(0, g_app->hud.modLogScrollOffset - 3);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            float mx = (float)GET_X_LPARAM(lParam);
            float my = (float)GET_Y_LPARAM(lParam);
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            g_app->hud.mouseX = mx;
            g_app->hud.mouseY = my;
            if (!g_app->activeDragPanel.empty()) {
                float dx = mx - g_app->dragLastX;
                float dy = my - g_app->dragLastY;
                g_app->dragLastX = mx;
                g_app->dragLastY = my;
                const auto& p = g_app->activeDragPanel;
                if (p == "chat") { g_app->hud.chatOffsetX += dx; g_app->hud.chatOffsetY += dy; }
                else if (p == "pill") { g_app->hud.pillOffsetX += dx; g_app->hud.pillOffsetY += dy; }
                else if (p == "bio") { g_app->hud.bioOffsetX += dx; g_app->hud.bioOffsetY += dy; }
                else if (p == "modlog") { g_app->hud.modLogOffsetX += dx; g_app->hud.modLogOffsetY += dy; }
                else if (p == "radio") { g_app->hud.radioOffsetX += dx; g_app->hud.radioOffsetY += dy; }
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            g_app->window.focusWindow();
            float mx = (float)GET_X_LPARAM(lParam);
            float my = (float)GET_Y_LPARAM(lParam);
            std::string btnId = g_app->renderer.hitTest(mx, my);
            if (!btnId.empty()) {
                if (btnId == "focus_chat_input") {
                    std::wstring curText;
                    float curScale = 1.0f;
                    bool wasOpen = false;
                    {
                        std::lock_guard<std::mutex> lock(g_app->uiMutex);
                        wasOpen = g_app->hud.inputOpen;
                        curText = g_app->hud.inputText;
                        curScale = g_app->hud.uiScale;
                    }
                    size_t clickedCaret = wasOpen
                        ? g_app->renderer.hitTestInputCaret(curText, mx, my, curScale)
                        : curText.size();
                    {
                        std::lock_guard<std::mutex> lock(g_app->uiMutex);
                        g_app->hud.inputOpen = true;
                        g_app->hud.inputCaret = std::min(clickedCaret, g_app->hud.inputText.size());
                        g_app->lastChatActivity = std::chrono::steady_clock::now();
                        g_app->lastCaretAction = g_app->lastChatActivity;
                    }
                    g_app->window.setClickThrough(false);
                    g_app->window.focusWindow();
                } else {
                    handleButtonClick(btnId);
                }
            } else {
                std::string panelId = g_app->renderer.hitTestDragPanel(mx, my);
                if (!panelId.empty()) {
                    std::lock_guard<std::mutex> lock(g_app->uiMutex);
                    g_app->activeDragPanel = panelId;
                    g_app->hud.draggingPanel = panelId;
                    g_app->dragLastX = mx;
                    g_app->dragLastY = my;
                    SetCapture(hwnd);
                }
            }
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED: {
            bool needSave = false;
            {
                std::lock_guard<std::mutex> lock(g_app->uiMutex);
                if (!g_app->activeDragPanel.empty()) {
                    g_app->activeDragPanel.clear();
                    g_app->hud.draggingPanel.clear();
                    g_app->cfg.chatOffsetX = g_app->hud.chatOffsetX;
                    g_app->cfg.chatOffsetY = g_app->hud.chatOffsetY;
                    g_app->cfg.pillOffsetX = g_app->hud.pillOffsetX;
                    g_app->cfg.pillOffsetY = g_app->hud.pillOffsetY;
                    g_app->cfg.bioOffsetX = g_app->hud.bioOffsetX;
                    g_app->cfg.bioOffsetY = g_app->hud.bioOffsetY;
                    g_app->cfg.modLogOffsetX = g_app->hud.modLogOffsetX;
                    g_app->cfg.modLogOffsetY = g_app->hud.modLogOffsetY;
                    g_app->cfg.radioOffsetX = g_app->hud.radioOffsetX;
                    g_app->cfg.radioOffsetY = g_app->hud.radioOffsetY;
                    needSave = true;
                }
            }
            if (msg == WM_LBUTTONUP && GetCapture() == hwnd) ReleaseCapture();
            if (needSave) g_app->cfg.save();
            return 0;
        }
        case WM_CHAR: {
            wchar_t ch = (wchar_t)wParam;
            std::lock_guard<std::mutex> lock(g_app->uiMutex);
            if (g_app->hud.bioModalOpen) {
                if (g_app->hud.bioFocusField == 1) {
                    if (ch == VK_BACK) {
                        if (!g_app->hud.verifyCodeInput.empty()) g_app->hud.verifyCodeInput.pop_back();
                        g_app->lastCaretAction = std::chrono::steady_clock::now();
                    } else if (ch >= L'0' && ch <= L'9' && g_app->hud.verifyCodeInput.size() < 4) {
                        g_app->hud.verifyCodeInput.push_back((char)ch);
                        g_app->lastCaretAction = std::chrono::steady_clock::now();
                    }
                } else {
                    if (ch == VK_BACK) {
                        if (!g_app->hud.bioUsernameInput.empty()) g_app->hud.bioUsernameInput.pop_back();
                        g_app->lastCaretAction = std::chrono::steady_clock::now();
                    } else if (((ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || ch == L'_' || ch == L'@')
                               && g_app->hud.bioUsernameInput.size() < 24) {
                        g_app->hud.bioUsernameInput.push_back((char)ch);
                        g_app->lastCaretAction = std::chrono::steady_clock::now();
                    }
                }
                return 0;
            }
            if (g_app->hud.inputOpen) {
                g_app->hud.inputCaret = std::min(g_app->hud.inputCaret, g_app->hud.inputText.size());
                if (ch == VK_BACK) {
                    if (g_app->hud.inputCaret > 0) {
                        g_app->hud.inputText.erase(g_app->hud.inputCaret - 1, 1);
                        --g_app->hud.inputCaret;
                    }
                    g_app->lastCaretAction = std::chrono::steady_clock::now();
                    g_app->lastChatActivity = g_app->lastCaretAction;
                } else if (ch >= 32 && g_app->hud.inputText.size() < 260) {
                    g_app->hud.inputText.insert(g_app->hud.inputCaret, 1, ch);
                    ++g_app->hud.inputCaret;
                    g_app->lastCaretAction = std::chrono::steady_clock::now();
                    g_app->lastChatActivity = g_app->lastCaretAction;
                }
                return 0;
            }
            break;
        }
        case WM_KEYDOWN: {
            bool bioOpen = false, inpOpen = false;
            {
                std::lock_guard<std::mutex> lock(g_app->uiMutex);
                bioOpen = g_app->hud.bioModalOpen;
                inpOpen = g_app->hud.inputOpen;
            }
            if (wParam == VK_ESCAPE) {
                closeModalsAndReturnFocus();
                return 0;
            }
            if (bioOpen) {
                if (wParam == VK_TAB) {
                    std::lock_guard<std::mutex> lock(g_app->uiMutex);
                    g_app->hud.bioFocusField = (g_app->hud.bioFocusField == 0) ? 1 : 0;
                    g_app->lastCaretAction = std::chrono::steady_clock::now();
                    return 0;
                }
                if (wParam == VK_RETURN) {
                    triggerBioVerification();
                    return 0;
                }
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (ctrl && wParam == 'V') {
                    std::wstring pasted = readClipboardUnicode(hwnd);
                    std::lock_guard<std::mutex> lock(g_app->uiMutex);
                    if (g_app->hud.bioFocusField == 1) {
                        for (wchar_t ch : pasted) {
                            if (g_app->hud.verifyCodeInput.size() >= 4) break;
                            if (ch >= L'0' && ch <= L'9') {
                                g_app->hud.verifyCodeInput.push_back((char)ch);
                            }
                        }
                    } else {
                        for (wchar_t ch : pasted) {
                            if (g_app->hud.bioUsernameInput.size() >= 24) break;
                            if ((ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || ch == L'_') {
                                g_app->hud.bioUsernameInput.push_back((char)ch);
                            }
                        }
                    }
                    g_app->lastCaretAction = std::chrono::steady_clock::now();
                    return 0;
                }
            }
            if (inpOpen) {
                bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

                if (wParam == VK_RETURN) {
                    if (shift) {
                        std::lock_guard<std::mutex> lock(g_app->uiMutex);
                        g_app->hud.inputCaret = std::min(g_app->hud.inputCaret, g_app->hud.inputText.size());
                        if (g_app->hud.inputText.size() < 260) {
                            g_app->hud.inputText.insert(g_app->hud.inputCaret, 1, L'\n');
                            ++g_app->hud.inputCaret;
                        }
                        g_app->lastCaretAction = std::chrono::steady_clock::now();
                        g_app->lastChatActivity = g_app->lastCaretAction;
                    } else {
                        sendCurrentMessage();
                    }
                    return 0;
                }
                if (wParam == VK_TAB) {
                    std::lock_guard<std::mutex> lock(g_app->uiMutex);
                    if (g_app->hud.hasRadio || g_app->hud.forceRadioOverlay) {
                        g_app->hud.radioInputMode = !g_app->hud.radioInputMode;
                        g_app->lastCaretAction = std::chrono::steady_clock::now();
                    }
                    return 0;
                }
                if (wParam == VK_LEFT) {
                    std::lock_guard<std::mutex> lock(g_app->uiMutex);
                    size_t& c = g_app->hud.inputCaret;
                    const auto& t = g_app->hud.inputText;
                    c = std::min(c, t.size());
                    if (c > 0) {
                        if (ctrl) {
                            while (c > 0 && iswspace(t[c - 1])) --c;
                            while (c > 0 && !iswspace(t[c - 1])) --c;
                        } else {
                            --c;
                        }
                    }
                    g_app->lastCaretAction = std::chrono::steady_clock::now();
                    return 0;
                }
                if (wParam == VK_RIGHT) {
                    std::lock_guard<std::mutex> lock(g_app->uiMutex);
                    size_t& c = g_app->hud.inputCaret;
                    const auto& t = g_app->hud.inputText;
                    c = std::min(c, t.size());
                    if (c < t.size()) {
                        if (ctrl) {
                            while (c < t.size() && !iswspace(t[c])) ++c;
                            while (c < t.size() && iswspace(t[c])) ++c;
                        } else {
                            ++c;
                        }
                    }
                    g_app->lastCaretAction = std::chrono::steady_clock::now();
                    return 0;
                }
                if (wParam == VK_UP || wParam == VK_DOWN) {
                    std::wstring txt;
                    size_t c = 0;
                    float sc = 1.0f;
                    {
                        std::lock_guard<std::mutex> lock(g_app->uiMutex);
                        txt = g_app->hud.inputText;
                        c = std::min(g_app->hud.inputCaret, txt.size());
                        sc = g_app->hud.uiScale;
                    }
                    size_t nextC = g_app->renderer.moveCaretVertical(txt, c, (wParam == VK_UP) ? -1 : 1, sc);
                    {
                        std::lock_guard<std::mutex> lock(g_app->uiMutex);
                        g_app->hud.inputCaret = std::min(nextC, g_app->hud.inputText.size());
                        g_app->lastCaretAction = std::chrono::steady_clock::now();
                    }
                    return 0;
                }
                if (wParam == VK_HOME || wParam == VK_END) {
                    std::wstring txt;
                    size_t c = 0;
                    float sc = 1.0f;
                    {
                        std::lock_guard<std::mutex> lock(g_app->uiMutex);
                        txt = g_app->hud.inputText;
                        c = std::min(g_app->hud.inputCaret, txt.size());
                        sc = g_app->hud.uiScale;
                    }
                    size_t nextC = ctrl
                        ? ((wParam == VK_HOME) ? 0 : txt.size())
                        : g_app->renderer.moveCaretLineBoundary(txt, c, wParam == VK_END, sc);
                    {
                        std::lock_guard<std::mutex> lock(g_app->uiMutex);
                        g_app->hud.inputCaret = std::min(nextC, g_app->hud.inputText.size());
                        g_app->lastCaretAction = std::chrono::steady_clock::now();
                    }
                    return 0;
                }
                if (wParam == VK_DELETE) {
                    std::lock_guard<std::mutex> lock(g_app->uiMutex);
                    size_t& c = g_app->hud.inputCaret;
                    c = std::min(c, g_app->hud.inputText.size());
                    if (c < g_app->hud.inputText.size()) {
                        g_app->hud.inputText.erase(c, 1);
                    }
                    g_app->lastCaretAction = std::chrono::steady_clock::now();
                    g_app->lastChatActivity = g_app->lastCaretAction;
                    return 0;
                }
                if (ctrl && wParam == 'V') {
                    std::wstring pasted = readClipboardUnicode(hwnd);
                    if (!pasted.empty()) {
                        std::lock_guard<std::mutex> lock(g_app->uiMutex);
                        size_t& c = g_app->hud.inputCaret;
                        c = std::min(c, g_app->hud.inputText.size());
                        size_t avail = (g_app->hud.inputText.size() < 260) ? (260 - g_app->hud.inputText.size()) : 0;
                        if (avail > 0) {
                            if (pasted.size() > avail) pasted.resize(avail);
                            g_app->hud.inputText.insert(c, pasted);
                            c += pasted.size();
                        }
                        g_app->lastCaretAction = std::chrono::steady_clock::now();
                        g_app->lastChatActivity = g_app->lastCaretAction;
                    }
                    return 0;
                }
            }
            break;
        }
        case WM_DESTROY:
            g_app->running = false;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int) {
    timeBeginPeriod(1);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Автоматически закрываем старую копию оверлея, чтобы окна никогда не дублировались
    const wchar_t* oldClasses[] = { L"SCPGlobalOverlayWindow44", L"SCPGlobalOverlayWindow42" };
    for (const wchar_t* cls : oldClasses) {
        for (int tries = 0; tries < 5; ++tries) {
            HWND prev = FindWindowW(cls, nullptr);
            if (!prev) break;
            PostMessageW(prev, WM_CLOSE, 0, 0);
            Sleep(80);
        }
    }
    HANDLE hSingleInstance = CreateMutexW(nullptr, TRUE, L"Local\\SCPGlobalOverlay44SingleInstance");
    if (hSingleInstance && GetLastError() == ERROR_ALREADY_EXISTS) {
        Sleep(250);
    }

    AppContext app;
    g_app = &app;
    app.cfg = AppConfig::load();
    g_discordAppId = app.cfg.discordAppId;
    g_ownerUserId = app.cfg.ownerUserId;

    app.hud.uiScale = app.cfg.uiScale;
    app.hud.opacity = app.cfg.opacity;
    app.hud.showChatBox = app.cfg.showChatBox;
    app.hud.bioVerified = app.cfg.bioVerified;
    app.hud.verifiedUsername = app.cfg.verifiedUsername;
    app.hud.userId = app.cfg.userId;
    app.hud.bioUsernameInput = app.cfg.verifiedUsername;
    if (app.cfg.savedBioCode.empty()) {
        app.cfg.savedBioCode = generateBioCode();
        app.cfg.save();
    }
    app.hud.bioCode = app.cfg.savedBioCode;
    app.hud.savedAccounts = app.cfg.savedAccounts;
    app.hud.chatOffsetX = app.cfg.chatOffsetX;
    app.hud.chatOffsetY = app.cfg.chatOffsetY;
    app.hud.pillOffsetX = app.cfg.pillOffsetX;
    app.hud.pillOffsetY = app.cfg.pillOffsetY;
    app.hud.bioOffsetX = app.cfg.bioOffsetX;
    app.hud.bioOffsetY = app.cfg.bioOffsetY;
    app.hud.modLogOffsetX = app.cfg.modLogOffsetX;
    app.hud.modLogOffsetY = app.cfg.modLogOffsetY;
    app.hud.radioOffsetX = app.cfg.radioOffsetX;
    app.hud.radioOffsetY = app.cfg.radioOffsetY;
    app.hud.radioCollapsed = app.cfg.radioCollapsed;
    refreshModFlagsLocked();

    // При первом запуске (профиль ещё не сохранён в реестре Windows) сразу открываем привязку по нику
    if (app.cfg.userId.empty() || !app.cfg.bioVerified) {
        app.hud.bioModalOpen = true;
    }

    app.transport = std::make_unique<FirebaseTransport>(
        utf8ToWide(app.cfg.host), app.cfg.rootPath, app.cfg.authToken
    );
    if (!app.cfg.refreshToken.empty()) {
        app.transport->setRefreshToken(app.cfg.refreshToken);
    }
    if (app.transport->authenticateAnonymous(app.cfg.webApiKey)) {
        std::string refTok = app.transport->getRefreshToken();
        if (!refTok.empty() && refTok != app.cfg.refreshToken) {
            app.cfg.refreshToken = refTok;
            app.cfg.save();
        }
        if (app.cfg.bioVerified && !app.cfg.userId.empty()) {
            app.transport->bindVerifiedAccount(app.cfg.userId, app.cfg.verifiedUsername);
        }
    }

    if (!app.window.create(hInst, OverlayWndProc, &app)) return 1;
    if (!app.renderer.initialize(app.window.hwnd(), app.window.width(), app.window.height())) return 2;

    if (app.hud.bioModalOpen) {
        app.window.setClickThrough(false);
        app.window.focusWindow();
    }

    HICON hCustomIcon = LoadIconW(hInst, MAKEINTRESOURCEW(101));
    app.trayNid.cbSize = sizeof(NOTIFYICONDATAW);
    app.trayNid.hWnd = app.window.hwnd();
    app.trayNid.uID = 1;
    app.trayNid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    app.trayNid.uCallbackMessage = WM_TRAYICON;
    app.trayNid.hIcon = hCustomIcon ? hCustomIcon : LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    wcscpy_s(app.trayNid.szTip, L"Area 124 — SCP Global 5.5");
    if (Shell_NotifyIconW(NIM_ADD, &app.trayNid)) {
        app.trayAdded = true;
    }

    app.sessionStartUnix = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    DiscordRpcClient discordRpc(g_discordAppId);
    app.discordRpc = &discordRpc;
    discordRpc.setEnabled(app.cfg.discordRpcEnabled);
    {
        DiscordPresenceState initPres;
        initPres.details = "SCP: Roleplay";
        initPres.state = "Запуск Area 124...";
        initPres.largeImageKey = "logo";
        initPres.largeImageText = "Area 124";
        initPres.startTimestamp = app.sessionStartUnix;
        discordRpc.updatePresence(initPres);
    }
    discordRpc.start();

    RobloxTracker robloxTracker;
    ScreenOcrTracker ocr(app.cfg.ocrIntervalMs);
    app.ocrPtr = &ocr;
    ocr.start();

    // Поток сети: /players, /server, /messages + автоочистка + автоопределение аккаунта Roblox
    std::thread netThread([&]() {
        bool firstPoll = true;
        int tick = 0;
        while (app.running) {
            // Опрос игроков каждые ~1.3с для быстрого отклика рации (взял/убрал Radio)
            if (tick % 2 == 0) {
                bool okPl = false;
                auto pl = app.transport->fetchPlayers(okPl);
                if (okPl) {
                    app.players.updateSnapshot(pl);
                    std::string localUidNow;
                    {
                        std::lock_guard<std::mutex> lock(app.uiMutex);
                        localUidNow = app.cfg.userId;
                    }
                    PlayerRecord me;
                    bool foundMe = !localUidNow.empty() && app.players.getPlayer(localUidNow, me) && me.online;
                    {
                        std::lock_guard<std::mutex> lock(app.uiMutex);
                        bool nextHolding = foundMe && me.holdingRadio;
                        bool nextHasRadio = false;
                        if (nextHolding) {
                            nextHasRadio = true;
                        } else if (app.serverHasInvApi.load()) {
                            nextHasRadio = foundMe && me.hasRadio;
                        } else if (ocr.isHotbarRadioKnown()) {
                            // Если у серверного аддона нет API рюкзака — ориентируемся на реальный слот [Radio] в хотбаре
                            nextHasRadio = ocr.isRadioInHotbar();
                        } else {
                            nextHasRadio = foundMe && me.hasRadio;
                        }
                        app.hud.hasRadio = nextHasRadio;
                        app.hud.holdingRadio = nextHolding;
                        if (!nextHasRadio && !app.hud.forceRadioOverlay) {
                            app.hud.radioInputMode = false;
                        } else if (nextHolding != app.prevHoldingRadio) {
                            // Взял Radio в руки -> автоматически переключаем наш чат в режим РАЦИЯ; убрал -> обратно в ЧАТ
                            app.hud.radioInputMode = nextHolding;
                        }
                        app.prevHoldingRadio = nextHolding;
                    }
                }
            }

            if (tick % 4 == 0) {

                bool okMods = false;
                auto modsMap = app.transport->fetchModerators(okMods);

                std::string raw;
                bool online = app.transport->checkServerOnline(raw);
                unsigned long httpSt = app.transport->getLastHttpStatus();
                unsigned long winErr = app.transport->getLastWinError();
                {
                    std::lock_guard<std::mutex> lock(app.uiMutex);
                    if (okMods) {
                        app.moderators = std::move(modsMap);
                        refreshModFlagsLocked();
                    }
                    bool hasNativeFlag = (raw.find("\"native3d\":true") != std::string::npos);
                    bool isFreshAddon = false;
                    {
                        size_t luPos = raw.find("\"lastUpdate\":");
                        if (luPos != std::string::npos) {
                            try {
                                long long lu = std::stoll(raw.substr(luPos + 13));
                                long long nowSec = std::chrono::duration_cast<std::chrono::seconds>(
                                    std::chrono::system_clock::now().time_since_epoch()).count();
                                isFreshAddon = (lu > 1700000000LL && std::abs(nowSec - lu) <= 25LL);
                            } catch (...) {}
                        }
                    }
                    bool srvNative3d = hasNativeFlag && isFreshAddon && (raw.find("\"version\":\"5.") != std::string::npos);
                    bool srvInvApi = (raw.find("\"hasInvApi\":true") != std::string::npos);
                    app.serverHasInvApi.store(srvInvApi);
                    ocr.setHotbarCheckEnabled(!srvInvApi);
                    app.hud.serverSupportsNative3d = srvNative3d;
                    if (!srvNative3d && app.hud.native3dMode) {
                        app.hud.native3dMode = false;
                        app.manual3dOverride = false;
                        ocr.setEnabled(true);
                    } else if (!app.manual3dOverride && app.hud.native3dMode != srvNative3d) {
                        app.hud.native3dMode = srvNative3d;
                        ocr.setEnabled(!srvNative3d);
                    }
                    app.hud.serverOnline = online;
                    app.hud.lastHttpStatus = httpSt;
                    app.hud.lastWinError = winErr;
                }

                // Обновляем Discord Rich Presence живой командой и онлайном сервера
                if (app.discordRpc) {
                    std::string curUid, curName;
                    {
                        std::lock_guard<std::mutex> lock(app.uiMutex);
                        curUid = app.cfg.userId;
                        curName = app.cfg.verifiedUsername;
                    }

                    DiscordPresenceState pres;
                    pres.largeImageKey = "logo";
                    pres.largeImageText = "Area 124";
                    pres.startTimestamp = app.sessionStartUnix;

                    if (app.robloxRunning.load()) {
                        int onlinePlayers = (int)app.players.getOnlineIds().size();
                        PlayerRecord me;
                        if (!curUid.empty() && app.players.getPlayer(curUid, me) &&
                            !me.team.empty() && me.team != "Unknown") {
                            pres.details = "Команда: " + me.team;
                        } else if (!curName.empty()) {
                            pres.details = "Игрок: " + curName;
                        } else {
                            pres.details = "SCP: Roleplay";
                        }

                        if (onlinePlayers > 0) {
                            pres.state = "Онлайн на сервере: " + std::to_string(onlinePlayers);
                        } else {
                            pres.state = "В игре • Area 124";
                        }
                    } else {
                        pres.details = "Ожидание запуска Roblox";
                        pres.state = "Area 124 • 3D Chat";
                    }
                    app.discordRpc->updatePresence(pres);
                }
            }

            // Автоопределение активного аккаунта Roblox (без чтения памяти — из LocalStorage / logs)
            if (tick % 5 == 0) {
                auto det = RobloxAccountDetector::detectActiveAccount();
                if (det.found && !det.userId.empty()) {
                    std::string resolvedName = det.username;
                    if (resolvedName.empty()) {
                        PlayerRecord pr;
                        if (app.players.getPlayer(det.userId, pr) && !pr.username.empty()) {
                            resolvedName = pr.username;
                        }
                    }

                    std::lock_guard<std::mutex> lock(app.uiMutex);
                    bool newlyDetected = (det.userId != app.lastDetectedRobloxId);
                    if (newlyDetected) {
                        app.lastDetectedRobloxId = det.userId;
                        if (const auto* saved = app.cfg.findSavedAccount(det.userId)) {
                            if (app.cfg.userId != saved->userId || !app.cfg.bioVerified) {
                                app.cfg.userId = saved->userId;
                                app.cfg.verifiedUsername = saved->username;
                                app.cfg.bioVerified = true;
                                app.cfg.save();

                                app.hud.userId = saved->userId;
                                app.hud.verifiedUsername = saved->username;
                                app.hud.bioVerified = true;
                                app.hud.bioUsernameInput = saved->username;
                                app.hud.bioModalOpen = false;
                                refreshModFlagsLocked();
                            }
                        } else {
                            // Новый непривязанный аккаунт в Roblox — сбрасываем сессию и выбрасываем на привязку Bio
                            app.cfg.userId.clear();
                            app.cfg.verifiedUsername.clear();
                            app.cfg.bioVerified = false;
                            app.cfg.save();

                            app.hud.userId = det.userId;
                            app.hud.verifiedUsername.clear();
                            app.hud.bioVerified = false;
                            app.hud.inputOpen = false;
                            app.hud.bioModalOpen = true;
                            app.hud.bioUsernameInput = resolvedName.empty() ? det.userId : resolvedName;
                            refreshModFlagsLocked();
                            app.hud.bioStatusMsg = "Вижу новый аккаунт (" + app.hud.bioUsernameInput + "). Подтверди его через Bio.";
                        }
                    }
                }
            }

            // Автоочистка старых сообщений (> 3 минут) в Firebase раз в ~20 сек
            if (tick % 30 == 15) {
                app.transport->cleanupExpiredMessages(3);
                app.transport->cleanupExpiredChatLogs(3);
            }

            ++tick;

            bool okMsg = false;
            auto msgs = app.transport->pollDirectMessages(okMsg);
            if (firstPoll && okMsg) {
                firstPoll = false;
            } else {
                for (auto& m : msgs) {
                    PlayerRecord p;
                    if (app.players.getPlayer(m.senderId, p)) {
                        if (!p.username.empty()) m.senderName = p.username;
                        if (!p.team.empty()) m.senderTeam = p.team;
                    }
                    m.distanceKnown = false;
                    m.distance = 0.0;
                    app.animator.pushMessage(m, 1.0f, 1.0f);
                    {
                        std::lock_guard<std::mutex> lock(app.uiMutex);
                        app.lastChatActivity = std::chrono::steady_clock::now();
                        app.hud.modLogScrollOffset = 0;
                        if (m.mode == "radio") app.hud.radioScrollOffset = 0;
                    }
                }
            }
            auto activeSenders = app.animator.getActiveSenderNames();
            ocr.setTrackedNames(activeSenders);
            if (!activeSenders.empty()) ocr.wakeUp();
            std::this_thread::sleep_for(std::chrono::milliseconds(650));
        }
    });

    auto lastFrame = std::chrono::steady_clock::now();
    auto lastRenderTime = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    bool prevF2 = false, prevSlash = false, prevF4 = false, prevF6 = false, prevF7 = false, prevF8 = false;
    bool prevOverPanel = false;

    MSG msg{};
    while (app.running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) app.running = false;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - lastFrame).count();
        lastFrame = now;

        bool inputOpenNow = false;
        bool bioOpenNow = false;
        {
            std::lock_guard<std::mutex> lock(app.uiMutex);
            inputOpenNow = app.hud.inputOpen;
            bioOpenNow = app.hud.bioModalOpen;
        }
        bool modalOpen = inputOpenNow || bioOpenNow;

        auto rState = robloxTracker.poll(app.window.hwnd());
        app.robloxHwnd = rState.hwnd;
        app.robloxRunning.store(rState.isRunning);

        bool visible = false;
        if (rState.isRunning && !rState.isMinimized && rState.isForeground) {
            // Показываем оверлей только поверх активного окна Roblox (при Alt-Tab в браузер/Discord не мешает!)
            visible = true;
            app.window.syncToRect(rState.clientScreenRect, true);
            app.renderer.resize(rState.width, rState.height);
            auto chatRc = app.renderer.getChatBoxRect();
            ocr.setExcludeBox({chatRc.left, chatRc.top, chatRc.right, chatRc.bottom});
            ocr.updateTargetRect(rState.clientScreenRect, true);
        } else if (bioOpenNow) {
            // Окно привязки Bio остаётся доступным даже поверх браузера (но кликабельна только сама карточка Bio)
            RECT screenRc{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
            visible = true;
            app.window.syncToRect(screenRc, true);
            app.renderer.resize(screenRc.right, screenRc.bottom);
            ocr.updateTargetRect(screenRc, false);
        } else {
            // При переключении на другое окно прячем оверлей и гарантируем click-through
            if (inputOpenNow) {
                std::lock_guard<std::mutex> lock(app.uiMutex);
                app.hud.inputOpen = false;
            }
            app.window.setClickThrough(true);
            app.window.syncToRect(rState.clientScreenRect, false);
            ocr.updateTargetRect(rState.clientScreenRect, false);
        }

        // Клавиши / или F2 открывают строку ввода (как в Roblox), F4 — окно Bio
        if (visible && (rState.isForeground || modalOpen)) {
            bool f2    = (GetAsyncKeyState(VK_F2) & 0x8000) != 0;
            bool slash = (GetAsyncKeyState(VK_OEM_2) & 0x8000) != 0;
            bool f4    = (GetAsyncKeyState(VK_F4) & 0x8000) != 0;
            bool f6    = (GetAsyncKeyState(VK_F6) & 0x8000) != 0;
            bool f7    = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
            bool f8    = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;

            if (!modalOpen && f8 && !prevF8) {
                bool nowF = false;
                {
                    std::lock_guard<std::mutex> lock(app.uiMutex);
                    app.hud.forceRadioOverlay = !app.hud.forceRadioOverlay;
                    nowF = app.hud.forceRadioOverlay;
                }
                showToast(nowF ? "Рация: всегда на экране (F8)" : "Рация: показывается сама, когда есть в руках", 2600);
            }

            if (!modalOpen && f7 && !prevF7) {
                bool nowNative = false;
                bool srvSupported = false;
                {
                    std::lock_guard<std::mutex> lock(app.uiMutex);
                    srvSupported = app.hud.serverSupportsNative3d;
                    if (!srvSupported && !app.hud.native3dMode) {
                        nowNative = false;
                    } else {
                        app.manual3dOverride = true;
                        app.hud.native3dMode = !app.hud.native3dMode;
                        nowNative = app.hud.native3dMode;
                    }
                }
                if (!srvSupported && !nowNative) {
                    showToast("Серверный 3D-аддон сейчас не отвечает, оставил режим 60FPS", 3400);
                } else {
                    ocr.setEnabled(!nowNative);
                    showToast(nowNative ? "Режим 3D: из игры" : "Режим 3D: оверлей 60FPS", 2400);
                }
            }

            if (!modalOpen && f6 && !prevF6) {
                bool opened = false;
                {
                    std::lock_guard<std::mutex> lock(app.uiMutex);
                    if (app.hud.isModerator || app.hud.isOwner) {
                        app.hud.modLogsOpen = !app.hud.modLogsOpen;
                        app.hud.modLogScrollOffset = 0;
                        opened = app.hud.modLogsOpen;
                    }
                }
                if (opened) {
                    triggerRefreshModLogs(false);
                }
            }

            if (!modalOpen && ((f2 && !prevF2) || (slash && !prevSlash))) {
                {
                    std::lock_guard<std::mutex> lock(app.uiMutex);
                    app.hud.inputOpen = true;
                    app.hud.inputText.clear();
                    app.hud.inputCaret = 0;
                    app.lastChatActivity = now;
                    app.lastCaretAction = now;
                }
                app.window.setClickThrough(false);
                app.window.focusWindow();
            }
            if (!modalOpen && f4 && !prevF4) {
                {
                    std::lock_guard<std::mutex> lock(app.uiMutex);
                    app.hud.bioModalOpen = true;
                    app.hud.bioStatusMsg.clear();
                }
                app.window.setClickThrough(false);
                app.window.focusWindow();
            }

            prevF2 = f2; prevSlash = slash; prevF4 = f4; prevF6 = f6; prevF7 = f7; prevF8 = f8;
        }

        app.animator.tick(dt, app.players.getOnlineIds(), false);

        if (visible) {
            // Прямое взаимодействие в Roblox без Alt:
            // - Клики ловятся ТОЛЬКО над строкой ввода чата (и её ручкой ⋮⋮), верхней плашкой BIO/ID и открытым окном Bio.
            // - Весь остальной экран (включая полупрозрачную историю сообщений, когда ввод закрыт) на 100% клик-сквозь!
            bool isDragging = false;
            {
                std::lock_guard<std::mutex> lock(app.uiMutex);
                isDragging = !app.activeDragPanel.empty();
                app.hud.editHoverMode = false;
            }

            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(app.window.hwnd(), &pt);

            bool overPanel = app.renderer.isPointInInteractivePanel((float)pt.x, (float)pt.y);
            app.window.setClickThrough(!(isDragging || overPanel));

            {
                std::lock_guard<std::mutex> lock(app.uiMutex);
                app.hud.mouseX = overPanel ? (float)pt.x : -1.0f;
                app.hud.mouseY = overPanel ? (float)pt.y : -1.0f;

                float idleSec = std::chrono::duration<float>(now - app.lastChatActivity).count();
                if (idleSec < 10.0f) {
                    app.hud.chatActivityAlpha = 1.0f;
                } else {
                    app.hud.chatActivityAlpha = std::clamp(1.0f - (idleSec - 10.0f) / 2.5f, 0.22f, 1.0f);
                }
                auto caretIdleMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - app.lastCaretAction).count();
                app.hud.caretVisible = (caretIdleMs < 500) || (((caretIdleMs / 530) % 2) == 0);
                if (!app.hud.toastMsg.empty()) {
                    float remToast = std::chrono::duration<float>(app.toastUntil - now).count();
                    if (remToast <= 0.0f) {
                        app.hud.toastMsg.clear();
                        app.hud.toastAlpha = 0.0f;
                    } else if (remToast < 0.6f) {
                        app.hud.toastAlpha = remToast / 0.6f;
                    } else {
                        app.hud.toastAlpha = 1.0f;
                    }
                }
            }

            std::string localUidRender;
            bool native3dNow = false;
            bool modLogsOpenNow = false;
            bool hasToastNow = false;
            {
                std::lock_guard<std::mutex> lock(app.uiMutex);
                localUidRender = app.cfg.userId;
                native3dNow = app.hud.native3dMode;
                modLogsOpenNow = app.hud.modLogsOpen;
                hasToastNow = !app.hud.toastMsg.empty();
            }

            auto activeBubbles = app.animator.getActiveBubbles();
            bool dirty = app.forceRedraw.exchange(false, std::memory_order_relaxed);
            bool needHighFps = dirty || isDragging || modalOpen || modLogsOpenNow || hasToastNow
                               || overPanel || (overPanel != prevOverPanel)
                               || app.renderer.hasActiveUiAnimations()
                               || (!native3dNow && !activeBubbles.empty());
            prevOverPanel = overPanel;

            auto sinceRenderMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastRenderTime).count();
            if (needHighFps || sinceRenderMs >= 66) {
                lastRenderTime = now;

                auto chatHistory = modLogsOpenNow ? app.animator.getRecentLog(200) : std::vector<AnimatedBubble>{};
                bool radioVisNow = false;
                {
                    std::lock_guard<std::mutex> lock(app.uiMutex);
                    radioVisNow = (app.hud.hasRadio || app.hud.forceRadioOverlay) && !app.hud.radioCollapsed;
                }
                auto radioHistory = radioVisNow ? app.animator.getRadioLog(60) : std::vector<AnimatedBubble>{};
                std::vector<RenderBubbleItem> renderList;

                if (!native3dNow) {
                    PlayerRecord mePosRec;
                    bool hasLocalPos = !localUidRender.empty() && app.players.getPlayer(localUidRender, mePosRec) && mePosRec.hasPosition;

                    for (const auto& b : activeBubbles) {
                        float targetX = 0.0f, targetY = 0.0f, targetScale = 1.0f, depth = 12.0f;
                        bool anchorFound = false;

                        // Реальная 3D-дистанция в стадах из /players.json (обновляется каждые 1.2с)
                        float worldDist = -1.0f;
                        if (hasLocalPos && b.senderId != localUidRender) {
                            PlayerRecord spRec;
                            if (app.players.getPlayer(b.senderId, spRec) && spRec.hasPosition) {
                                double dx = spRec.x - mePosRec.x;
                                double dy = spRec.y - mePosRec.y;
                                double dz = spRec.z - mePosRec.z;
                                worldDist = (float)std::sqrt(dx * dx + dy * dy + dz * dz);
                            }
                        }

                        auto np = ocr.getNameplate(b.senderName);
                        if (np.found) {
                            targetX = np.x;
                            targetY = np.y;
                            if (worldDist >= 0.0f) {
                                // Настоящее 3D перспективное масштабирование и сортировка по глубине
                                float distScale = std::clamp(1.12f - (worldDist / 65.0f) * 0.44f, 0.66f, 1.14f);
                                targetScale = np.opticalScale * 0.45f + distScale * 0.55f;
                                depth = (std::max)(2.0f, worldDist);
                            } else {
                                targetScale = np.opticalScale;
                                depth = 20.0f / (std::max)(0.4f, np.opticalScale);
                            }
                            anchorFound = true;
                        } else if (!localUidRender.empty() && b.senderId == localUidRender) {
                            float lastX = 0.0f, lastY = 0.0f, lastS = 1.0f;
                            if (ocr.getLastKnownPosition(b.senderName, lastX, lastY, lastS)) {
                                targetX = lastX;
                                targetY = lastY;
                                targetScale = lastS;
                            } else {
                                targetX = app.window.width() * 0.5f;
                                targetY = app.window.height() * 0.40f;
                                targetScale = 1.02f;
                            }
                            depth = 3.0f;
                            anchorFound = true;
                        }

                        if (anchorFound) {
                            AnimatedBubble bCopy = b;
                            if (worldDist > 42.0f) {
                                // Плавное затухание вдали (как MaxDistance в Roblox 3D BubbleChat)
                                float distFade = std::clamp(1.0f - (worldDist - 42.0f) / 30.0f, 0.20f, 1.0f);
                                bCopy.opacity *= distFade;
                            }
                            auto sm = app.animator.smoothAnchor(b.senderId, targetX, targetY, targetScale, depth, true, dt);
                            renderList.push_back({bCopy, sm.x, sm.y, sm.scale, sm.depth});
                        }
                    }
                }

                OverlayHudState hudCopy;
                {
                    std::lock_guard<std::mutex> lock(app.uiMutex);
                    hudCopy = app.hud;
                }
                app.renderer.renderFrame(renderList, chatHistory, radioHistory, hudCopy);
            }
        }

        bool fastLoop = app.forceRedraw.load(std::memory_order_relaxed) || app.renderer.hasActiveUiAnimations() || modalOpen;
        std::this_thread::sleep_for(std::chrono::milliseconds(fastLoop ? 4 : 10));
    }

    ocr.stop();
    if (netThread.joinable()) netThread.join();
    discordRpc.stop();
    if (app.trayAdded) Shell_NotifyIconW(NIM_DELETE, &app.trayNid);
    app.window.destroy();
    if (hSingleInstance) CloseHandle(hSingleInstance);
    timeEndPeriod(1);
    return 0;
}
