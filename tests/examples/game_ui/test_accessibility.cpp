// The game UI's accessibility walk, in-process: the rule wb::App applies to the other examples
// under WIDGETBOX_APP_A11Y_CHECK=1 (src/sdl3/app.cpp), on every screen the game shows. Every
// node that is focusable or lists an action must have a name and a role other than Generic.
#include <cstddef>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "core/screens/settings_screen.hpp"
#include "game_fixture.hpp"
#include "widgetbox/accessibility.hpp"

using namespace game;
using game::test::GameFixture;
using game::test::kTransitions;

namespace {

// Walks the tree at every flush that has events, keeping each failure once.
struct WalkBridge : wb::AccessibilityBridge {
    std::vector<std::string> failures;
    std::size_t nodes = 0;

    void accessibilityEvents(wb::AccessTree& tree, std::span<const wb::AccessEvent>) override {
        const std::span<const wb::WindowId> listed = tree.windows();
        const std::vector<wb::WindowId> windowIds(listed.begin(), listed.end());
        for (wb::WindowId w : windowIds) {
            const wb::AccessNode* r = tree.root(w);
            if (!r) continue;
            std::string path = std::string(wb::accessRoleName(r->info.role)) + " \"" + r->info.name + "\"";
            walk(tree, *r, path);
        }
    }

    void walk(wb::AccessTree& tree, const wb::AccessNode& n, const std::string& path) {
        ++nodes;
        const wb::AccessInfo& info = n.info;
        if ((info.states.focusable || info.actions.bits != 0) &&
            (info.name.empty() || info.role == wb::AccessRole::Generic)) {
            std::string f = std::string(wb::accessRoleName(info.role)) + " at " + path;
            f += info.name.empty() ? " has no name" : " has no role";
            bool known = false;
            for (const std::string& k : failures) known = known || k == f;
            if (!known) failures.push_back(std::move(f));
        }
        for (std::size_t i = 0; i < n.children.size(); ++i) {
            const wb::AccessNode* c = tree.node(n.children[i]);
            if (!c) continue;
            std::string step = std::string(wb::accessRoleName(c->info.role));
            step += c->info.name.empty() ? "[" + std::to_string(i) + "]" : " \"" + c->info.name + "\"";
            walk(tree, *c, path + " > " + step);
        }
    }
};

// A fixture with the walking bridge installed and a screen reader active from the start.
struct WalkedGame {
    WalkBridge bridge;
    GameFixture f;
    WalkedGame() {
        f.ctx.setAccessibilityBridge(&bridge);
        f.ctx.setScreenReaderActive(true);
        f.driver.wait(kTransitions);
    }
    ~WalkedGame() { f.ctx.setAccessibilityBridge(nullptr); }
    WalkedGame(const WalkedGame&) = delete;
    WalkedGame& operator=(const WalkedGame&) = delete;

    void check() {
        for (const std::string& failure : bridge.failures) MESSAGE("a11y: " << failure);
        CHECK(bridge.nodes > 0);
        CHECK(bridge.failures.empty());
    }
};

}  // namespace

TEST_CASE("every game screen names its interactive nodes") {
    SUBCASE("the main menu and settings") {
        WalkedGame g;
        REQUIRE(g.f.ui.top() == ScreenId::MainMenu);
        g.f.ui.openSettings();
        g.f.driver.wait(kTransitions);
        REQUIRE(g.f.ui.top() == ScreenId::Settings);
        for (std::size_t tab = 0; tab < 3; ++tab) {
            g.f.ui.settingsScreen()->tabs().setCurrent(tab);
            g.f.driver.wait(kTransitions);
        }
        g.check();
    }
    SUBCASE("the lobby") {
        WalkedGame g;
        g.f.ui.openLobby();
        g.f.driver.wait(kTransitions);
        REQUIRE(g.f.ui.top() == ScreenId::Lobby);
        g.check();
    }
    SUBCASE("the hud with its chat open, then pause") {
        WalkedGame g;
        g.f.toHud();
        g.f.key(wb::Key::T);  // opens the chat
        g.f.driver.wait(kTransitions);
        REQUIRE(g.f.ui.chat()->isOpen());
        g.f.driver.type("hi");
        g.f.driver.key(wb::Key::Enter);
        g.f.driver.wait(kTransitions);
        g.f.ui.openPause();
        g.f.driver.wait(kTransitions);
        REQUIRE(g.f.ui.top() == ScreenId::Pause);
        g.check();
    }
    SUBCASE("the inventory") {
        WalkedGame g;
        g.f.toHud();
        g.f.driver.pad(wb::GamepadButton::Back);
        g.f.driver.wait(kTransitions);
        REQUIRE(g.f.ui.top() == ScreenId::Inventory);
        g.check();
    }
}
