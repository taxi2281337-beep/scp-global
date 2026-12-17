package com.scpglobal.overlay.data;

import org.json.JSONObject;

import java.net.URLEncoder;

public final class TokenManager {
    private static final long REFRESH_MARGIN_SEC = 300L;

    private final String apiKey;
    private final String authOrigin;
    private final boolean legacyFirebase;
    private final AppPrefs prefs;

    private String idToken = "";
    private String refreshToken = "";
    private String authUid = "";
    private long expiresAtSec = 0L;

    public TokenManager(String apiKey, String authOrigin, boolean legacyFirebase, AppPrefs prefs) {
        this.apiKey = apiKey != null ? apiKey : "";
        this.authOrigin = authOrigin != null ? authOrigin.replaceAll("/+$", "") : "";
        this.legacyFirebase = legacyFirebase;
        this.prefs = prefs;
        if (prefs != null) {
            this.refreshToken = prefs.getRefreshToken();
        }
    }

    public synchronized String getAuthUid() {
        return authUid;
    }

    public synchronized String ensureValidToken(boolean forceRefresh) {
        long nowSec = System.currentTimeMillis() / 1000L;
        if (!forceRefresh && idToken.length() > 0 && nowSec < (expiresAtSec - REFRESH_MARGIN_SEC)) {
            return idToken;
        }
        if (apiKey.length() == 0) {
            return "";
        }

        if (refreshToken.length() > 0 && refreshExistingToken(nowSec)) {
            return idToken;
        }
        if (signUpAnonymous(nowSec)) {
            return idToken;
        }
        return idToken;
    }

    private boolean refreshExistingToken(long nowSec) {
        try {
            String base = legacyFirebase ? "https://securetoken.googleapis.com" : authOrigin;
            String url = base + "/v1/token?key=" + URLEncoder.encode(apiKey, "UTF-8");
            String form = "grant_type=refresh_token&refresh_token=" + URLEncoder.encode(refreshToken, "UTF-8");
            HttpTransport.Response r = HttpTransport.request(url, "POST", form, "application/x-www-form-urlencoded");
            if (!r.isOk() || r.body.length() == 0) {
                return false;
            }
            JSONObject obj = new JSONObject(r.body);
            String nextId = obj.optString("id_token", "");
            String nextRef = obj.optString("refresh_token", refreshToken);
            String uid = obj.optString("user_id", authUid);
            long ttl = obj.optLong("expires_in", 3600L);
            if (nextId.length() > 0) {
                idToken = nextId;
                refreshToken = nextRef;
                authUid = uid;
                expiresAtSec = nowSec + ttl;
                if (prefs != null) {
                    prefs.saveRefreshToken(refreshToken);
                }
                return true;
            }
        } catch (Exception ignored) {
        }
        return false;
    }

    private boolean signUpAnonymous(long nowSec) {
        try {
            String base = legacyFirebase ? "https://identitytoolkit.googleapis.com" : authOrigin;
            String url = base + "/v1/accounts:signUp?key=" + URLEncoder.encode(apiKey, "UTF-8");
            JSONObject body = new JSONObject();
            body.put("returnSecureToken", true);
            HttpTransport.Response r = HttpTransport.json(url, "POST", body.toString());
            if (!r.isOk() || r.body.length() == 0) {
                return false;
            }
            JSONObject obj = new JSONObject(r.body);
            String nextId = obj.optString("idToken", "");
            String nextRef = obj.optString("refreshToken", "");
            String uid = obj.optString("localId", "");
            long ttl = obj.optLong("expiresIn", 3600L);
            if (nextId.length() > 0 && uid.length() > 0) {
                idToken = nextId;
                refreshToken = nextRef;
                authUid = uid;
                expiresAtSec = nowSec + ttl;
                if (prefs != null && refreshToken.length() > 0) {
                    prefs.saveRefreshToken(refreshToken);
                }
                return true;
            }
        } catch (Exception ignored) {
        }
        return false;
    }
}
