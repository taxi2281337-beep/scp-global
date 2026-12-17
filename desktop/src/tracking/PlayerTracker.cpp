#include "PlayerTracker.hpp"

void PlayerTracker::updateSnapshot(const std::unordered_map<std::string, PlayerRecord>& snapshot) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_players = snapshot;
}

bool PlayerTracker::getPlayer(const std::string& userId, PlayerRecord& outPlayer) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_players.find(userId);
    if (it == m_players.end()) return false;
    outPlayer = it->second;
    return true;
}

std::unordered_set<std::string> PlayerTracker::getOnlineIds() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::unordered_set<std::string> ids;
    for (const auto& kv : m_players) {
        if (kv.second.online) ids.insert(kv.first);
    }
    return ids;
}

std::unordered_map<std::string, PlayerRecord> PlayerTracker::getAllPlayers() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_players;
}
