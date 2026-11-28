#include "core/lobby.hpp"

#include <algorithm>
#include <array>

namespace game {

namespace {

constexpr std::array<const char*, 8> kAdjectives{"Frostbite", "Ember",  "Iron",    "Hollow",
                                                 "Crimson",   "Silent", "Gilded",  "Rusted"};
constexpr std::array<const char*, 5> kNouns{"Outpost", "Harbor", "Citadel", "Depot", "Ridge"};
constexpr std::array<const char*, 6> kMaps{"Dustbowl", "Foundry", "Canopy", "Glacier", "Dockyard", "Mesa"};
constexpr std::array<const char*, 4> kModes{"Deathmatch", "Capture", "Escort", "Survival"};
constexpr std::array<const char*, 4> kRegions{"EU West", "US East", "Asia", "Oceania"};
constexpr std::array<int, 4> kCapacities{16, 24, 32, 64};

int roll(std::mt19937& rng, int lo, int hi) {
    return lo + static_cast<int>(rng() % static_cast<std::uint32_t>(hi - lo + 1));
}

}  // namespace

LobbyModel::LobbyModel(std::uint32_t seed) : rng_(seed) {
    rows_.reserve(40);
    for (std::size_t i = 0; i < 40; ++i) {
        ServerRow r;
        r.name = std::string(kAdjectives[i % kAdjectives.size()]) + " " + kNouns[i / kAdjectives.size()];
        r.map = kMaps[static_cast<std::size_t>(roll(rng_, 0, static_cast<int>(kMaps.size()) - 1))];
        r.mode = kModes[static_cast<std::size_t>(roll(rng_, 0, static_cast<int>(kModes.size()) - 1))];
        r.region = kRegions[static_cast<std::size_t>(roll(rng_, 0, static_cast<int>(kRegions.size()) - 1))];
        r.maxPlayers = kCapacities[static_cast<std::size_t>(roll(rng_, 0, 3))];
        r.players = roll(rng_, 0, r.maxPlayers);
        r.ping = roll(rng_, 12, 220);
        rows_.push_back(std::move(r));
    }
}

void LobbyModel::refresh() {
    for (ServerRow& r : rows_) {
        const int old = r.ping;
        r.ping = std::clamp(old + roll(rng_, -30, 30), 8, 250);
        if (r.ping == old) r.ping = old < 250 ? old + 1 : old - 1;  // a refresh always moves it
        r.players = std::clamp(r.players + roll(rng_, -3, 3), 0, r.maxPlayers);
    }
}

}  // namespace game
