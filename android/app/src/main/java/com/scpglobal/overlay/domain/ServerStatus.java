package com.scpglobal.overlay.domain;

public final class ServerStatus {
    public final boolean online;
    public final int onlineCount;
    public final long lastUpdate;

    public ServerStatus(boolean online, int onlineCount, long lastUpdate) {
        this.online = online;
        this.onlineCount = onlineCount;
        this.lastUpdate = lastUpdate;
    }

    public static ServerStatus offline() {
        return new ServerStatus(false, 0, 0L);
    }
}
