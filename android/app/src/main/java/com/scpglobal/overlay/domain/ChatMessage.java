package com.scpglobal.overlay.domain;

public final class ChatMessage {
    public final String id;
    public final String senderId;
    public final String senderName;
    public final String senderTeam;
    public final String text;
    public final String mode;
    public final String channel;
    public final long serverTime;

    public ChatMessage(
        String id,
        String senderId,
        String senderName,
        String senderTeam,
        String text,
        String mode,
        String channel,
        long serverTime
    ) {
        this.id = id != null ? id : "";
        this.senderId = senderId != null ? senderId : "";
        this.senderName = (senderName != null && senderName.length() > 0) ? senderName : this.senderId;
        this.senderTeam = senderTeam != null ? senderTeam : "";
        this.text = text != null ? text : "";
        this.mode = (mode != null && mode.length() > 0) ? mode : "normal";
        this.channel = channel != null ? channel : "";
        this.serverTime = serverTime;
    }

    public ChatMessage withResolvedSender(String resolvedName, String resolvedTeam) {
        String finalName = (resolvedName != null && resolvedName.length() > 0) ? resolvedName : this.senderName;
        String finalTeam = (resolvedTeam != null && resolvedTeam.length() > 0) ? resolvedTeam : this.senderTeam;
        return new ChatMessage(id, senderId, finalName, finalTeam, text, mode, channel, serverTime);
    }

    public boolean isRadio() {
        return "radio".equals(mode);
    }

    public boolean isRobloxChat() {
        return "roblox_chat".equals(mode);
    }
}
