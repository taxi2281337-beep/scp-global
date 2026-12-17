#include "ProximityManager.hpp"
#include <cmath>
#include <algorithm>

double ProximityManager::getRangeForMode(const std::string& mode) {
    if (mode == "whisper") return RANGE_WHISPER;
    if (mode == "shout")   return RANGE_SHOUT;
    return RANGE_NORMAL;
}

ProximityEvaluation ProximityManager::evaluate(
    const InboxMessage& msg,
    const PlayerTracker& players,
    const std::string& localUserId,
    const std::string& activeRadioChannel,
    bool enforceProximity)
{
    ProximityEvaluation res;

    // Рация не ограничивается 3D-дистанцией — фильтруется только по совпадению канала
    if (msg.mode == "radio") {
        res.allowed = (msg.channel.empty() || msg.channel == activeRadioChannel);
        res.distanceKnown = false;
        res.distanceScale = 1.0f;
        res.alphaFactor = 1.0f;
        return res;
    }

    // Собственные сообщения всегда видны
    if (msg.senderId == localUserId) {
        res.allowed = true;
        res.distanceKnown = true;
        res.distance = 0.0;
        res.distanceScale = 1.05f;
        res.alphaFactor = 1.0f;
        return res;
    }

    PlayerRecord localPl, senderPl;
    bool hasLocal = players.getPlayer(localUserId, localPl) && localPl.hasPosition;
    bool hasSender = players.getPlayer(msg.senderId, senderPl) && senderPl.hasPosition;

    if (!hasLocal || !hasSender) {
        // Если сервер ещё не прислал координаты после спавна, не ломаем чат
        res.allowed = true;
        res.distanceKnown = false;
        res.distanceScale = 1.0f;
        res.alphaFactor = 1.0f;
        return res;
    }

    double dx = localPl.x - senderPl.x;
    double dy = localPl.y - senderPl.y;
    double dz = localPl.z - senderPl.z;
    double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    double vDiff = std::abs(dy);

    res.distance = dist;
    res.distanceKnown = true;

    double maxRange = getRangeForMode(msg.mode);
    if (enforceProximity && (dist > maxRange || vDiff > MAX_VERTICAL)) {
        res.allowed = false;
        return res;
    }

    res.allowed = true;
    // Плавное масштабирование пузыря по дистанции: вблизи 1.12x, на границе радиуса 0.68x
    float t = (float)std::clamp(dist / std::max(1.0, maxRange), 0.0, 1.0);
    res.distanceScale = 1.12f - 0.44f * t;
    res.alphaFactor = (t > 0.80f) ? (1.0f - (t - 0.80f) * 1.5f) : 1.0f;
    res.alphaFactor = std::clamp(res.alphaFactor, 0.55f, 1.0f);
    return res;
}
