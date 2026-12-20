// Players on pads (Context::setGamepadPlayer, gamepadForPlayer, GamepadInfo::player).
#include <doctest/doctest.h>

#include <optional>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"

namespace {

wb::GamepadDeviceEvent added(int id) { return {id, true, wb::GamepadType::Xbox, "Pad"}; }

// Records every setGamepadPlayer call.
struct PlayerPlatform : wb::test::FakePlatform {
    std::vector<std::pair<int, int>> players;
    void setGamepadPlayer(int id, int player) override { players.emplace_back(id, player); }
};

int playerOf(const wb::Context& ctx, int id) {
    for (const wb::GamepadInfo& g : ctx.gamepads())
        if (g.id == id) return g.player;
    return -2;
}

}  // namespace

TEST_CASE("players are assigned, moved between pads and cleared") {
    wb::Context ctx;
    PlayerPlatform p;
    ctx.setPlatform(&p);
    ctx.createWindow({.size{300, 300}});
    ctx.queueGamepadDevice(added(3));
    ctx.queueGamepadDevice(added(5));
    ctx.update(0);
    CHECK(playerOf(ctx, 3) == -1);
    CHECK(playerOf(ctx, 5) == -1);
    CHECK(!ctx.gamepadForPlayer(0));

    ctx.setGamepadPlayer(3, 0);
    CHECK(playerOf(ctx, 3) == 0);
    CHECK(ctx.gamepadForPlayer(0) == 3);
    CHECK(p.players == std::vector<std::pair<int, int>>{{3, 0}});

    ctx.setGamepadPlayer(5, 1);
    CHECK(ctx.gamepadForPlayer(1) == 5);

    // Player 0 moves to pad 5: pad 3 has none, and pad 5's old player 1 is gone.
    p.players.clear();
    ctx.setGamepadPlayer(5, 0);
    CHECK(playerOf(ctx, 3) == -1);
    CHECK(playerOf(ctx, 5) == 0);
    CHECK(ctx.gamepadForPlayer(0) == 5);
    CHECK(!ctx.gamepadForPlayer(1));
    CHECK(p.players == std::vector<std::pair<int, int>>{{3, -1}, {5, 0}});

    // The same assignment again is silent.
    p.players.clear();
    ctx.setGamepadPlayer(5, 0);
    CHECK(p.players.empty());

    // -1 (or any negative) clears.
    ctx.setGamepadPlayer(5, -1);
    CHECK(playerOf(ctx, 5) == -1);
    CHECK(!ctx.gamepadForPlayer(0));
    CHECK(p.players == std::vector<std::pair<int, int>>{{5, -1}});
    ctx.setGamepadPlayer(3, 2);
    ctx.setGamepadPlayer(3, -7);
    CHECK(playerOf(ctx, 3) == -1);
    CHECK(!ctx.gamepadForPlayer(-7));
    CHECK(!ctx.gamepadForPlayer(-1));
}

TEST_CASE("a disconnect forgets the pad's player") {
    wb::Context ctx;
    ctx.createWindow({.size{300, 300}});
    ctx.queueGamepadDevice(added(3));
    ctx.update(0);
    ctx.setGamepadPlayer(3, 1);
    REQUIRE(ctx.gamepadForPlayer(1) == 3);
    ctx.queueGamepadDevice({3, false, wb::GamepadType::Generic, {}});
    ctx.update(0);
    CHECK(!ctx.gamepadForPlayer(1));
    // Reconnecting starts with no player.
    ctx.queueGamepadDevice(added(3));
    ctx.update(0);
    CHECK(playerOf(ctx, 3) == -1);
    CHECK(!ctx.gamepadForPlayer(1));
}

TEST_CASE("the virtual pad and unknown pads take no player") {
    wb::Context ctx;
    PlayerPlatform p;
    ctx.setPlatform(&p);
    ctx.createWindow({.size{300, 300}});
    ctx.setGamepadPlayer(wb::kVirtualGamepadId, 0);
    ctx.setGamepadPlayer(9, 0);
    CHECK(!ctx.gamepadForPlayer(0));
    CHECK(p.players.empty());
    // A pad updated by a second "added" keeps its player.
    ctx.queueGamepadDevice(added(4));
    ctx.update(0);
    ctx.setGamepadPlayer(4, 2);
    ctx.queueGamepadDevice({4, true, wb::GamepadType::PlayStation, "Renamed"});
    ctx.update(0);
    CHECK(playerOf(ctx, 4) == 2);
}

TEST_CASE("setGamepadPlayer works without a platform") {
    wb::Context ctx;
    ctx.createWindow({.size{300, 300}});
    ctx.queueGamepadDevice(added(1));
    ctx.update(0);
    ctx.setGamepadPlayer(1, 0);
    CHECK(ctx.gamepadForPlayer(0) == 1);
}
