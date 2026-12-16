package com.scpglobal.overlay.domain;

public final class PlayerInfo {
    public final String userId;
    public final String username;
    public final String team;
    public final double x;
    public final double y;
    public final double z;
    public final boolean hasPosition;
    public final boolean hasRadio;
    public final boolean holdingRadio;
    public final boolean online;

    public PlayerInfo(
        String userId,
        String username,
        String team,
        double x,
        double y,
        double z,
        boolean hasPosition,
        boolean hasRadio,
        boolean holdingRadio,
        boolean online
    ) {
        this.userId = userId != null ? userId : "";
        this.username = (username != null && username.length() > 0) ? username : this.userId;
        this.team = team != null ? team : "";
        this.x = x;
        this.y = y;
        this.z = z;
        this.hasPosition = hasPosition;
        this.hasRadio = hasRadio;
        this.holdingRadio = holdingRadio;
        this.online = online;
    }
}
