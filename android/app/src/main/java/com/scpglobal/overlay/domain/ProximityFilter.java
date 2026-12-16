package com.scpglobal.overlay.domain;

import java.util.Map;

public final class ProximityFilter {
    public static final double RANGE_WHISPER = 8.0;
    public static final double RANGE_NORMAL = 25.0;
    public static final double RANGE_SHOUT = 60.0;
    public static final double MAX_VERTICAL = 18.0;

    private ProximityFilter() {}

    public static double maxRangeForMode(String mode) {
        if ("whisper".equals(mode)) return RANGE_WHISPER;
        if ("shout".equals(mode)) return RANGE_SHOUT;
        return RANGE_NORMAL;
    }

    public static boolean isVisible(
        ChatMessage msg,
        String localUserId,
        Map<String, PlayerInfo> players,
        boolean proximityEnabled
    ) {
        if (msg == null) return false;
        if (!proximityEnabled || msg.isRadio()) return true;
        if (localUserId != null && localUserId.equals(msg.senderId)) return true;
        if (players == null || localUserId == null || localUserId.length() == 0) return true;

        PlayerInfo me = players.get(localUserId);
        PlayerInfo sender = players.get(msg.senderId);
        if (me == null || sender == null || !me.hasPosition || !sender.hasPosition) {
            return true;
        }

        double dx = me.x - sender.x;
        double dy = me.y - sender.y;
        double dz = me.z - sender.z;
        double dist = Math.sqrt(dx * dx + dy * dy + dz * dz);
        return dist <= maxRangeForMode(msg.mode) && Math.abs(dy) <= MAX_VERTICAL;
    }
}
