#include "BubbleAnimator.hpp"
#include <algorithm>
#include <cmath>

static float easeOutCubic(float t) {
    float inv = 1.0f - std::clamp(t, 0.0f, 1.0f);
    return 1.0f - inv * inv * inv;
}

void BubbleAnimator::pushMessage(const InboxMessage& msg, float distanceScale, float alphaFactor) {
    std::lock_guard<std::mutex> lock(m_mutex);

    for (const auto& b : m_bubbles) {
        if (b.id == msg.id) return;
    }
    for (const auto& r : m_recentLog) {
        if (r.id == msg.id) return;
    }

    AnimatedBubble ab;
    ab.id = msg.id;
    ab.senderId = msg.senderId;
    ab.senderName = msg.senderName.empty() ? msg.senderId : msg.senderName;
    ab.senderTeam = msg.senderTeam;
    ab.text = msg.text;
    ab.mode = msg.mode.empty() ? "normal" : msg.mode;
    ab.channel = msg.channel;
    ab.distance = msg.distance;
    ab.distanceKnown = msg.distanceKnown;
    ab.distanceScale = distanceScale;
    ab.alphaFactor = alphaFactor;
    ab.serverTime = (msg.serverTime > 0) ? msg.serverTime : std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    ab.createdAt = std::chrono::steady_clock::now();

    float dur = 5.5f + (float)msg.text.size() * 0.045f;
    ab.lifetimeSec = std::clamp(dur, 5.5f, 12.0f);

    // Сообщения рации идут в оверлей COMMUNICATIONS RADIO, но ТАКЖЕ отрисовывают бабл над головой!
    if (ab.mode == "radio") {
        m_radioLog.push_back(ab);
        if (m_radioLog.size() > 60) {
            m_radioLog.erase(m_radioLog.begin());
        }
    }

    {
        // Не более 3 баблов в стеке на одного персонажа
        int countForSender = 0;
        for (const auto& b : m_bubbles) {
            if (b.senderId == ab.senderId) ++countForSender;
        }
        while (countForSender >= 3) {
            auto it = std::find_if(m_bubbles.begin(), m_bubbles.end(),
                [&](const AnimatedBubble& x) { return x.senderId == ab.senderId; });
            if (it != m_bubbles.end()) {
                m_bubbles.erase(it);
                --countForSender;
            } else break;
        }
        m_bubbles.push_back(ab);
    }

    m_recentLog.push_back(ab);
    if (m_recentLog.size() > 200) {
        m_recentLog.erase(m_recentLog.begin());
    }
}

void BubbleAnimator::tick(float dtSec, const std::unordered_set<std::string>& onlineIds, bool pruneOffline) {
    
    std::lock_guard<std::mutex> lock(m_mutex);
    auto now = std::chrono::steady_clock::now();

    m_bubbles.erase(std::remove_if(m_bubbles.begin(), m_bubbles.end(), [&](AnimatedBubble& b) {
        if (pruneOffline && !onlineIds.empty() && onlineIds.find(b.senderId) == onlineIds.end()) {
            return true; // Персонаж исчез/вышел — корректно удаляем бабл
        }
        float age = std::chrono::duration<float>(now - b.createdAt).count();
        if (age >= b.lifetimeSec) return true;

        // Быстрое и плавное появление (0.15 сек)
        if (age < 0.15f) {
            float t = easeOutCubic(age / 0.15f);
            b.opacity = t * b.alphaFactor;
            b.popScale = 0.90f + 0.10f * t;
            b.yOffset = 10.0f * (1.0f - t);
        }
        // Плавное исчезновение (последние 0.36 сек)
        else if (age > b.lifetimeSec - 0.36f) {
            float rem = std::clamp((b.lifetimeSec - age) / 0.36f, 0.0f, 1.0f);
            float e = easeOutCubic(rem);
            b.opacity = e * b.alphaFactor;
            b.popScale = 0.95f + 0.05f * e;
            b.yOffset = -8.0f * (1.0f - e);
        } else {
            b.opacity = b.alphaFactor;
            b.popScale = 1.0f;
            b.yOffset = 0.0f;
        }
        return false;
    }), m_bubbles.end());

    // Плавный подъём стека баблов (как в нативном Roblox BubbleChat)
    float stackK = 1.0f - std::exp(-std::max(0.001f, dtSec) * 22.0f);
    std::unordered_map<std::string, int> senderOrder;
    for (auto it = m_bubbles.rbegin(); it != m_bubbles.rend(); ++it) {
        int idx = senderOrder[it->senderId]++;
        float targetStack = (float)idx;
        it->smoothStackY += (targetStack - it->smoothStackY) * stackK;
    }
}

SmoothedAnchor BubbleAnimator::smoothAnchor(const std::string& senderId, float targetX, float targetY, float targetScale, float depth, bool visible, float dtSec) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto& a = m_anchors[senderId];
    if (!visible) {
        a.visible = false;
        return a;
    }

    float dt = std::clamp(dtSec, 0.001f, 0.05f);
    float distJump = std::hypot(targetX - a.x, targetY - a.y);
    if (!a.initialized || distJump > 130.0f) {
        a.x = targetX;
        a.y = targetY;
        a.scale = targetScale;
        a.depth = depth;
        a.initialized = true;
    } else if (distJump > 1.25f) {
        float speed = (distJump > 18.0f) ? 40.0f : 26.0f;
        float k = 1.0f - std::exp(-dt * speed);
        a.x += (targetX - a.x) * k;
        a.y += (targetY - a.y) * k;
        a.scale += (targetScale - a.scale) * (1.0f - std::exp(-dt * 18.0f));
        a.depth += (depth - a.depth) * k;
    }
    a.visible = true;
    return a;
}

std::vector<AnimatedBubble> BubbleAnimator::getActiveBubbles() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_bubbles;
}

std::vector<AnimatedBubble> BubbleAnimator::getRecentLog(size_t maxCount) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_recentLog.size() <= maxCount) return m_recentLog;
    return std::vector<AnimatedBubble>(m_recentLog.end() - maxCount, m_recentLog.end());
}

std::vector<AnimatedBubble> BubbleAnimator::getRadioLog(size_t maxCount) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_radioLog.size() <= maxCount) return m_radioLog;
    return std::vector<AnimatedBubble>(m_radioLog.end() - maxCount, m_radioLog.end());
}

std::vector<std::string> BubbleAnimator::getActiveSenderNames() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::string> names;
    for (const auto& b : m_bubbles) {
        if (std::find(names.begin(), names.end(), b.senderName) == names.end()) {
            names.push_back(b.senderName);
        }
    }
    return names;
}

void BubbleAnimator::mergeLogHistory(const std::vector<InboxMessage>& logs) {
    if (logs.empty()) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    std::unordered_set<std::string> existing;
    existing.reserve(m_recentLog.size() + logs.size());
    for (const auto& r : m_recentLog) existing.insert(r.id);

    for (const auto& m : logs) {
        if (m.id.empty() || existing.count(m.id)) continue;
        AnimatedBubble ab;
        ab.id = m.id;
        ab.senderId = m.senderId;
        ab.senderName = m.senderName.empty() ? m.senderId : m.senderName;
        ab.senderTeam = m.senderTeam;
        ab.text = m.text;
        ab.mode = m.mode.empty() ? "normal" : m.mode;
        ab.channel = m.channel;
        ab.serverTime = m.serverTime;
        ab.createdAt = std::chrono::steady_clock::now();
        m_recentLog.push_back(std::move(ab));
        existing.insert(m.id);
    }

    std::sort(m_recentLog.begin(), m_recentLog.end(), [](const AnimatedBubble& a, const AnimatedBubble& b) {
        if (a.serverTime != b.serverTime) return a.serverTime < b.serverTime;
        return a.id < b.id;
    });
    if (m_recentLog.size() > 200) {
        m_recentLog.erase(m_recentLog.begin(), m_recentLog.end() - 200);
    }
}
