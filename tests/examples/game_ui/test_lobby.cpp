#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "core/lobby.hpp"

using namespace game;

TEST_CASE("40 seeded rows, refresh changes pings but keeps names") {
    LobbyModel a(11), b(11);
    REQUIRE(a.rows().size() == 40);
    std::set<std::string> names;
    for (std::size_t i = 0; i < 40; ++i) {
        const ServerRow& r = a.rows()[i];
        CHECK(r.name == b.rows()[i].name);
        CHECK(r.ping == b.rows()[i].ping);
        CHECK(r.players >= 0);
        CHECK(r.players <= r.maxPlayers);
        CHECK(r.ping > 0);
        CHECK_FALSE(r.map.empty());
        CHECK_FALSE(r.mode.empty());
        CHECK_FALSE(r.region.empty());
        names.insert(r.name);
    }
    CHECK(names.size() == 40);

    std::vector<ServerRow> before(a.rows().begin(), a.rows().end());
    a.refresh();
    for (std::size_t i = 0; i < 40; ++i) {
        CHECK(a.rows()[i].name == before[i].name);
        CHECK(a.rows()[i].map == before[i].map);
        CHECK(a.rows()[i].ping != before[i].ping);
        CHECK(a.rows()[i].players <= a.rows()[i].maxPlayers);
    }
    CHECK(LobbyModel(12).rows()[0].ping != LobbyModel(11).rows()[0].ping);
}
