#pragma once
#include "core/FirebaseTransport.hpp"
#include <vector>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <chrono>

struct AnimatedBubble {
    std::string id;
    std::string senderId;
    std::string senderName;
    std::string senderTeam;
    std::string text;
    std::string mode;
    std::string channel;
    double distance = 0.0;
    bool distanceKnown = false;
    float distanceScale = 1.0f;
    float alphaFactor = 1.0f;

    long long serverTime = 0;
    std::chrono::steady_clock::time_point createdAt;
    float lifetimeSec = 7.5f;

    // Текущее анимированное состояние (вычисляется в tick)
    float opacity = 0.0f;      // 0..1 (fade-in / fade-out)
    float popScale = 0.85f;    // 0.85 -> 1.0 (ease-out cubic)
    float yOffset = 14.0f;     // плавный подъём при появлении
    float smoothStackY = 0.0f; // плавный сдвиг вверх при добавлении нового пузыря
};

struct SmoothedAnchor {
    float x = 0.0f;
    float y = 0.0f;
    float scale = 1.0f;
    float depth = 10.0f;
    bool initialized = false;
    bool visible = false;
};

class BubbleAnimator {
public:
    void pushMessage(const InboxMessage& msg, float distanceScale, float alphaFactor);
    void mergeLogHistory(const std::vector<InboxMessage>& logs);
    void tick(float dtSec, const std::unordered_set<std::string>& onlineIds, bool pruneOffline);

    // Экспоненциальное сглаживание координат якоря для конкретного игрока
    SmoothedAnchor smoothAnchor(const std::string& senderId, float targetX, float targetY, float targetScale, float depth, bool visible, float dtSec);

    std::vector<AnimatedBubble> getActiveBubbles() const;
    std::vector<AnimatedBubble> getRecentLog(size_t maxCount = 7) const;
    std::vector<AnimatedBubble> getRadioLog(size_t maxCount = 60) const;
    std::vector<std::string> getActiveSenderNames() const;

private:
    mutable std::mutex m_mutex;
    std::vector<AnimatedBubble> m_bubbles;
    std::vector<AnimatedBubble> m_recentLog;
    std::vector<AnimatedBubble> m_radioLog;
    std::unordered_map<std::string, SmoothedAnchor> m_anchors;
};
