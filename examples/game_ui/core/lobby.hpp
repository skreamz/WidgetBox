#pragma once

#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace game {

struct ServerRow {
    std::string name, map, mode, region;
    int players = 0, maxPlayers = 0, ping = 0;
};

// 40 fake servers, seeded; refresh() re-rolls pings and player counts.
class LobbyModel {
public:
    explicit LobbyModel(std::uint32_t seed = 11);
    std::span<const ServerRow> rows() const { return rows_; }
    void refresh();

private:
    std::vector<ServerRow> rows_;
    std::mt19937 rng_;
};

}  // namespace game
