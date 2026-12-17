#pragma once
#include "core/FirebaseTransport.hpp"
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <string>

class PlayerTracker {
public:
    void updateSnapshot(const std::unordered_map<std::string, PlayerRecord>& snapshot);
    bool getPlayer(const std::string& userId, PlayerRecord& outPlayer) const;
    std::unordered_set<std::string> getOnlineIds() const;
    std::unordered_map<std::string, PlayerRecord> getAllPlayers() const;

private:
    mutable std::mutex m_mutex;
    std::unordered_map<std::string, PlayerRecord> m_players;
};
