package com.scpglobal.overlay.data;

import com.scpglobal.overlay.domain.ChatMessage;
import com.scpglobal.overlay.domain.PlayerInfo;
import com.scpglobal.overlay.domain.ServerStatus;

import org.json.JSONArray;
import org.json.JSONObject;

import java.net.URLEncoder;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Iterator;
import java.util.List;
import java.util.Map;
import java.util.Random;
import java.util.Set;

public final class FirebaseRepository {
    private static final int MAX_MESSAGE_AGE_SEC = 180;
    private static final int POLL_LIMIT_LAST = 25;

    public static final class ResolveResult {
        public final boolean ok;
        public final String userId;
        public final String username;
        public final String error;

        public ResolveResult(boolean ok, String userId, String username, String error) {
            this.ok = ok;
            this.userId = userId != null ? userId : "";
            this.username = username != null ? username : "";
            this.error = error != null ? error : "";
        }
    }

    public static final class VerifyResult {
        public final boolean verified;
        public final String userId;
        public final String username;
        public final String error;

        public VerifyResult(boolean verified, String userId, String username, String error) {
            this.verified = verified;
            this.userId = userId != null ? userId : "";
            this.username = username != null ? username : "";
            this.error = error != null ? error : "";
        }
    }

    private final String baseUrl;
    private final boolean legacyFirebase;
    private final TokenManager tokenManager;
    private final Set<String> seenIds = new HashSet<String>();
    private final Random rng = new Random();

    public FirebaseRepository(AppPrefs prefs) {
        String rawHost = prefs.getFirebaseHost() != null ? prefs.getFirebaseHost().trim() : "";
        rawHost = rawHost.replaceAll("/+$", "");
        String origin;
        if (rawHost.startsWith("http://") || rawHost.startsWith("https://")) {
            origin = rawHost;
        } else {
            origin = "https://" + rawHost;
        }
        String root = prefs.getFirebaseRoot();
        if (root == null || root.length() == 0) root = "/scp_global";
        if (!root.startsWith("/")) root = "/" + root;
        this.baseUrl = origin + root;
        this.legacyFirebase = origin.contains("firebasedatabase.app") || origin.contains("firebaseio.com");
        this.tokenManager = new TokenManager(prefs.getWebApiKey(), origin, this.legacyFirebase, prefs);
    }

    public boolean authenticate() {
        String tok = tokenManager.ensureValidToken(false);
        return tok != null && tok.length() > 0;
    }

    private HttpTransport.Response authedRequest(String pathAndQuery, String method, String jsonBody) {
        String tok = tokenManager.ensureValidToken(false);
        HttpTransport.Response resp = HttpTransport.json(appendAuth(baseUrl + pathAndQuery, tok), method, jsonBody);
        if (resp.code == 401) {
            tok = tokenManager.ensureValidToken(true);
            resp = HttpTransport.json(appendAuth(baseUrl + pathAndQuery, tok), method, jsonBody);
        }
        return resp;
    }

    private static String appendAuth(String url, String token) {
        if (token == null || token.length() == 0) return url;
        try {
            return url + (url.indexOf('?') >= 0 ? "&auth=" : "?auth=") + URLEncoder.encode(token, "UTF-8");
        } catch (Exception e) {
            return url;
        }
    }

    public boolean bindVerifiedAccount(String robloxUid, String username) {
        authenticate();
        String uid = tokenManager.getAuthUid();
        if (uid == null || uid.length() == 0 || robloxUid == null || robloxUid.length() == 0) {
            return false;
        }
        try {
            JSONObject obj = new JSONObject();
            obj.put("robloxId", robloxUid);
            obj.put("username", username != null && username.length() > 0 ? username : robloxUid);
            obj.put("verifiedAt", System.currentTimeMillis() / 1000L);
            return authedRequest("/users/" + uid + ".json", "PUT", obj.toString()).isOk();
        } catch (Exception e) {
            return false;
        }
    }

    public static ResolveResult resolveRobloxUserId(String usernameOrId) {
        String cleaned = usernameOrId == null ? "" : usernameOrId.trim();
        if (cleaned.startsWith("@")) {
            cleaned = cleaned.substring(1).trim();
        }
        if (cleaned.length() == 0) {
            return new ResolveResult(false, "", "", "Введи ник или ID Roblox");
        }

        boolean allDigits = true;
        for (int i = 0; i < cleaned.length(); i++) {
            char c = cleaned.charAt(i);
            if (c < '0' || c > '9') {
                allDigits = false;
                break;
            }
        }

        if (allDigits) {
            String resolvedName = cleaned;
            HttpTransport.Response info = HttpTransport.json("https://users.roblox.com/v1/users/" + cleaned, "GET", null);
            if (info.isOk() && info.body.length() > 0) {
                try {
                    String name = new JSONObject(info.body).optString("name", "");
                    if (name.length() > 0) resolvedName = name;
                } catch (Exception ignored) {
                }
            }
            return new ResolveResult(true, cleaned, resolvedName, "");
        }

        try {
            JSONObject body = new JSONObject();
            JSONArray arr = new JSONArray();
            arr.put(cleaned);
            body.put("usernames", arr);
            body.put("excludeBannedUsers", false);

            HttpTransport.Response r = HttpTransport.json("https://users.roblox.com/v1/usernames/users", "POST", body.toString());
            if (!r.isOk()) {
                return new ResolveResult(false, "", "", "Roblox API не ответил (HTTP " + r.code + ")");
            }
            JSONArray data = new JSONObject(r.body).optJSONArray("data");
            if (data == null || data.length() == 0) {
                return new ResolveResult(false, "", "", "Игрок " + cleaned + " не найден в Roblox");
            }
            JSONObject first = data.getJSONObject(0);
            long idVal = first.optLong("id", 0L);
            String canonical = first.optString("name", cleaned);
            if (idVal <= 0L) {
                return new ResolveResult(false, "", "", "Некорректный ID от Roblox");
            }
            return new ResolveResult(true, String.valueOf(idVal), canonical, "");
        } catch (Exception e) {
            return new ResolveResult(false, "", "", "Ошибка разбора ответа Roblox");
        }
    }

    public ResolveResult requestInGameVerifyCode(String usernameOrId) {
        ResolveResult rr = resolveRobloxUserId(usernameOrId);
        if (!rr.ok) return rr;

        try {
            JSONObject payload = new JSONObject();
            payload.put("requestedAt", System.currentTimeMillis() / 1000L);
            payload.put("username", rr.username);
            HttpTransport.Response r = authedRequest("/verify_req/" + rr.userId + ".json", "PUT", payload.toString());
            if (!r.isOk()) {
                return new ResolveResult(false, rr.userId, rr.username, "Сервер не принял запрос (HTTP " + r.code + ")");
            }
            return rr;
        } catch (Exception e) {
            return new ResolveResult(false, rr.userId, rr.username, "Ошибка отправки запроса");
        }
    }

    public VerifyResult verifyInGameCode(String usernameOrId, String enteredCode) {
        ResolveResult rr = resolveRobloxUserId(usernameOrId);
        if (!rr.ok) {
            return new VerifyResult(false, "", "", rr.error);
        }

        StringBuilder digits = new StringBuilder();
        if (enteredCode != null) {
            for (int i = 0; i < enteredCode.length(); i++) {
                char c = enteredCode.charAt(i);
                if (c >= '0' && c <= '9') digits.append(c);
            }
        }
        String cleanCode = digits.toString();
        if (cleanCode.length() != 4) {
            return new VerifyResult(false, rr.userId, rr.username, "Введи 4 цифры кода над персонажем");
        }

        if (!legacyFirebase) {
            try {
                authenticate();
                JSONObject body = new JSONObject();
                body.put("robloxId", rr.userId);
                body.put("code", cleanCode);
                body.put("uid", tokenManager.getAuthUid());
                body.put("username", rr.username);
                HttpTransport.Response vr = authedRequest("/verify/complete", "POST", body.toString());
                if (vr.isOk()) {
                    JSONObject obj = new JSONObject(vr.body);
                    JSONObject u = obj.optJSONObject("user");
                    String serverName = (u != null) ? u.optString("username", rr.username) : rr.username;
                    return new VerifyResult(true, rr.userId, serverName, "");
                }
                if (vr.code == 404) return new VerifyResult(false, rr.userId, rr.username, "Код ещё не появился. Зайди на сервер и нажми «Получить код».");
                if (vr.code == 409) return new VerifyResult(false, rr.userId, rr.username, "Код уже использован. Запроси новый.");
                if (vr.code == 410) return new VerifyResult(false, rr.userId, rr.username, "Срок действия кода истёк. Запроси новый.");
                if (vr.code == 400) return new VerifyResult(false, rr.userId, rr.username, "Код не совпал. Проверь 4 цифры над персонажем.");
                return new VerifyResult(false, rr.userId, rr.username, "Ошибка проверки кода (HTTP " + vr.code + ")");
            } catch (Exception e) {
                return new VerifyResult(false, rr.userId, rr.username, "Ошибка проверки кода");
            }
        }

        HttpTransport.Response r = authedRequest("/verify_codes/" + rr.userId + ".json", "GET", null);
        if (!r.isOk() || r.body.length() == 0 || "null".equals(r.body.trim())) {
            return new VerifyResult(false, rr.userId, rr.username, "Код ещё не появился. Зайди на сервер и нажми «Получить код».");
        }

        try {
            JSONObject obj = new JSONObject(r.body);
            String serverCode = obj.optString("code", "");
            String serverName = obj.optString("username", rr.username);
            if (!serverCode.equals(cleanCode)) {
                return new VerifyResult(false, rr.userId, serverName, "Код не совпал. Проверь 4 цифры над персонажем.");
            }
            authedRequest("/verify_codes/" + rr.userId + ".json", "DELETE", null);
            bindVerifiedAccount(rr.userId, serverName);
            return new VerifyResult(true, rr.userId, serverName, "");
        } catch (Exception e) {
            return new VerifyResult(false, rr.userId, rr.username, "Ошибка проверки кода");
        }
    }

    public synchronized void markSeen(String id) {
        if (id != null && id.length() > 0) {
            seenIds.add(id);
        }
    }

    public String sendMessage(
        String senderId,
        String senderName,
        String senderTeam,
        String text,
        String mode,
        String channel,
        String[] outError
    ) {
        long nowSec = System.currentTimeMillis() / 1000L;
        int randPart = 1000 + rng.nextInt(9000);
        String msgId = "m_" + nowSec + "_" + senderId + "_" + randPart;
        markSeen(msgId);

        try {
            JSONObject obj = new JSONObject();
            obj.put("id", msgId);
            obj.put("senderId", senderId);
            obj.put("senderName", (senderName != null && senderName.length() > 0) ? senderName : senderId);
            obj.put("senderTeam", senderTeam != null ? senderTeam : "");
            obj.put("text", text);
            obj.put("mode", mode != null ? mode : "normal");
            obj.put("channel", channel != null ? channel : "");
            obj.put("serverTime", nowSec);

            String payload = obj.toString();
            HttpTransport.Response r = authedRequest("/messages/" + msgId + ".json", "PUT", payload);
            if (!r.isOk()) {
                if (outError != null && outError.length > 0) {
                    outError[0] = "HTTP " + r.code + (r.error.length() > 0 ? (" " + r.error) : "");
                }
                return null;
            }
            authedRequest("/chat_logs/" + msgId + ".json", "PUT", payload);
            return msgId;
        } catch (Exception e) {
            if (outError != null && outError.length > 0) {
                outError[0] = e.getMessage() != null ? e.getMessage() : "send error";
            }
            return null;
        }
    }

    public List<ChatMessage> pollMessages(boolean initialSeedOnly, boolean[] outOk) {
        List<ChatMessage> out = new ArrayList<ChatMessage>();
        String query = "/messages.json?orderBy=%22serverTime%22&limitToLast=" + POLL_LIMIT_LAST;
        HttpTransport.Response r = authedRequest(query, "GET", null);
        if (!r.isOk()) {
            // Fallback if index is not deployed yet
            r = authedRequest("/messages.json", "GET", null);
        }
        if (outOk != null && outOk.length > 0) {
            outOk[0] = r.isOk();
        }
        if (!r.isOk() || r.body.length() == 0 || "null".equals(r.body.trim())) {
            return out;
        }

        long nowSec = System.currentTimeMillis() / 1000L;
        try {
            JSONObject root = new JSONObject(r.body);
            Iterator<String> keys = root.keys();
            synchronized (this) {
                while (keys.hasNext()) {
                    String k = keys.next();
                    JSONObject item = root.optJSONObject(k);
                    if (item == null) continue;
                    String id = item.optString("id", k);
                    if (id.length() == 0) continue;

                    long st = item.optLong("serverTime", 0L);
                    if (st > 1700000000L && (nowSec - st) > MAX_MESSAGE_AGE_SEC) {
                        seenIds.add(id);
                        continue;
                    }
                    if (seenIds.contains(id)) continue;
                    seenIds.add(id);
                    if (initialSeedOnly) continue;

                    String text = item.optString("text", "");
                    if (text.length() == 0) continue;
                    out.add(new ChatMessage(
                        id,
                        item.optString("senderId", ""),
                        item.optString("senderName", ""),
                        item.optString("senderTeam", ""),
                        text,
                        item.optString("mode", "normal"),
                        item.optString("channel", ""),
                        st
                    ));
                }
            }
        } catch (Exception ignored) {
        }

        Collections.sort(out, new Comparator<ChatMessage>() {
            @Override
            public int compare(ChatMessage a, ChatMessage b) {
                if (a.serverTime != b.serverTime) {
                    return a.serverTime < b.serverTime ? -1 : 1;
                }
                return a.id.compareTo(b.id);
            }
        });
        return out;
    }

    public Map<String, PlayerInfo> fetchPlayers() {
        Map<String, PlayerInfo> map = new HashMap<String, PlayerInfo>();
        HttpTransport.Response r = authedRequest("/players.json", "GET", null);
        if (!r.isOk() || r.body.length() == 0 || "null".equals(r.body.trim())) {
            return map;
        }
        try {
            JSONObject root = new JSONObject(r.body);
            Iterator<String> keys = root.keys();
            while (keys.hasNext()) {
                String k = keys.next();
                JSONObject item = root.optJSONObject(k);
                if (item == null) continue;
                JSONObject pos = item.optJSONObject("position");
                boolean hasPos = pos != null && pos.has("x") && pos.has("y") && pos.has("z");
                PlayerInfo p = new PlayerInfo(
                    item.optString("userId", k),
                    item.optString("username", ""),
                    item.optString("team", ""),
                    hasPos ? pos.optDouble("x", 0.0) : 0.0,
                    hasPos ? pos.optDouble("y", 0.0) : 0.0,
                    hasPos ? pos.optDouble("z", 0.0) : 0.0,
                    hasPos,
                    item.optBoolean("hasRadio", false),
                    item.optBoolean("holdingRadio", false),
                    item.optBoolean("online", false)
                );
                map.put(p.userId, p);
            }
        } catch (Exception ignored) {
        }
        return map;
    }

    public ServerStatus fetchServerStatus() {
        HttpTransport.Response r = authedRequest("/server.json", "GET", null);
        if (!r.isOk() || r.body.length() == 0 || "null".equals(r.body.trim())) {
            return ServerStatus.offline();
        }
        try {
            JSONObject obj = new JSONObject(r.body);
            int count = obj.optInt("onlineCount", 0);
            long lu = obj.optLong("lastUpdate", 0L);
            long nowSec = System.currentTimeMillis() / 1000L;
            boolean online = lu > 0L && Math.abs(nowSec - lu) <= 35L;
            return new ServerStatus(online, count, lu);
        } catch (Exception ignored) {
            return ServerStatus.offline();
        }
    }
}
