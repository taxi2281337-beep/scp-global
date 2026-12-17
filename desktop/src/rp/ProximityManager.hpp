#pragma once
#include "core/FirebaseTransport.hpp"
#include "tracking/PlayerTracker.hpp"
#include <string>

struct ProximityEvaluation {
    bool allowed = true;
    bool distanceKnown = false;
    double distance = 0.0;
    float distanceScale = 1.0f;   // Масштаб пузыря в зависимости от дистанции
    float alphaFactor = 1.0f;     // Мягкое затухание на границе радиуса
};

class ProximityManager {
public:
    static constexpr double RANGE_WHISPER = 8.0;
    static constexpr double RANGE_NORMAL  = 25.0;
    static constexpr double RANGE_SHOUT   = 60.0;
    static constexpr double MAX_VERTICAL  = 18.0;

    static double getRangeForMode(const std::string& mode);

    static ProximityEvaluation evaluate(
        const InboxMessage& msg,
        const PlayerTracker& players,
        const std::string& localUserId,
        const std::string& activeRadioChannel,
        bool enforceProximity
    );
};
