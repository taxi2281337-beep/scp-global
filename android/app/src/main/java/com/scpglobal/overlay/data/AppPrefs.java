package com.scpglobal.overlay.data;

import android.content.Context;
import android.content.SharedPreferences;

import com.scpglobal.overlay.BuildConfig;

public final class AppPrefs {
    private static final String PREFS_NAME = "scp_global_prefs";

    private final SharedPreferences sp;

    public AppPrefs(Context ctx) {
        this.sp = ctx.getApplicationContext().getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
    }

    public String getFirebaseHost() {
        return BuildConfig.FIREBASE_HOST;
    }

    public String getFirebaseRoot() {
        return BuildConfig.FIREBASE_ROOT;
    }

    public String getWebApiKey() {
        return BuildConfig.WEB_API_KEY;
    }

    public String getUserId() {
        return sp.getString("user_id", "");
    }

    public String getUsername() {
        return sp.getString("username", "");
    }

    public boolean isVerified() {
        return sp.getBoolean("verified", false) && getUserId().length() > 0;
    }

    public void saveVerifiedAccount(String userId, String username) {
        sp.edit()
            .putString("user_id", userId != null ? userId : "")
            .putString("username", username != null ? username : "")
            .putBoolean("verified", true)
            .apply();
    }

    public void clearAccount() {
        sp.edit()
            .remove("user_id")
            .remove("username")
            .putBoolean("verified", false)
            .apply();
    }

    public String getRefreshToken() {
        return sp.getString("fb_refresh_token", "");
    }

    public void saveRefreshToken(String token) {
        sp.edit().putString("fb_refresh_token", token != null ? token : "").apply();
    }

    public boolean isProximityEnabled() {
        return sp.getBoolean("proximity", false);
    }

    public void setProximityEnabled(boolean enabled) {
        sp.edit().putBoolean("proximity", enabled).apply();
    }
}
