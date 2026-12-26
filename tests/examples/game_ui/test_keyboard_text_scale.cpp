// The game UI's chat and lobby screens under the on-screen keyboard and at large system text, and
// the HUD's fixed text size (Layer 4c Task 9; Widget::setFixedTextSize since gap batch 9). The
// window is the phone the smoke run reports, 411 x 842.
#include <cstddef>
#include <optional>
#include <vector>

#include <doctest/doctest.h>

#include "core/screens/chat_panel.hpp"
#include "core/screens/lobby_screen.hpp"
#include "core/screens/main_menu.hpp"
#include "game_fixture.hpp"
#include "glyph_bounds.hpp"

using namespace game;
using game::test::GameFixture;
using game::test::kTransitions;

namespace {

constexpr wb::Size kPhone{411, 842};
constexpr float kMargin = wb::Window::kKeyboardMargin;

void toPhone(GameFixture& f, float height = kPhone.h) {
    f.win.resize({kPhone.w, height});
    f.driver.wait(0.5);
}

wb::Rect keyboard(const wb::Window& w, float height) {
    const wb::Size s = w.size();
    return {0, s.h - height, s.w, height};
}

wb::Rect inputArea(const wb::Widget& w) {
    const std::optional<wb::TextInputArea> a = w.textInputArea();
    REQUIRE(a);
    return w.mapRectToWindow(a->rect);
}

std::vector<wb::Rect> boundsOf(wb::Widget& root) {
    std::vector<const wb::Widget*> all;
    wb::test::collectVisible(root, all);
    std::vector<wb::Rect> out;
    for (const wb::Widget* w : all) out.push_back(w->bounds());
    return out;
}

// The focused `field` of `screen` at each keyboard height: above the keyboard minus the
// margin, nothing else moved when it already was, everything back when the keyboard hides.
void checkKeyboard(GameFixture& f, wb::Widget& screen, wb::Widget& field) {
    REQUIRE(field.hasFocus());
    f.driver.wait(0.5);
    const std::vector<wb::Rect> before = boundsOf(screen);
    const float bottomBefore = inputArea(field).y + inputArea(field).h;
    for (const float h : {0.f, 260.f, 400.f}) {
        INFO("keyboard height ", h);
        f.win.setKeyboardRect(h > 0 ? std::optional<wb::Rect>(keyboard(f.win, h)) : std::nullopt);
        f.driver.wait(0.5);
        const wb::Rect a = inputArea(field);
        if (h == 0) {
            CHECK(f.win.keyboardLift() == 0);
            CHECK(boundsOf(screen) == before);
            continue;
        }
        const float top = keyboard(f.win, h).y;
        CHECK(a.y + a.h <= top - kMargin + 0.01f);
        if (bottomBefore + kMargin <= top) {  // already clear: nothing moves
            CHECK(f.win.keyboardLift() == 0);
            CHECK(boundsOf(screen) == before);
        }
    }
    f.win.setKeyboardRect(std::nullopt);
    f.driver.wait(0.5);
    CHECK(f.win.keyboardLift() == 0);
    CHECK(boundsOf(screen) == before);
}

// Every text-bearing widget of `screen` at each text scale, with followSystem on.
void checkTextScales(GameFixture& f, wb::Widget& screen) {
    f.ctx.setTextScaleSettings({.followSystem = true});
    for (const float s : {1.f, 1.3f, 2.f}) {
        INFO("text scale ", s);
        f.ctx.setSystemTextScale(s);
        f.driver.wait(0.5);
        std::size_t quads = 0;
        CHECK(wb::test::treeGlyphEscapes(f.ctx, f.win, screen, &quads) == 0);
        CHECK(quads > 0);
    }
}

}  // namespace

TEST_CASE("the chat field stays above the keyboard at 0, 260 and 400") {
    GameFixture f;
    toPhone(f);
    f.toHud();
    f.driver.key(wb::Key::T);
    f.driver.wait(kTransitions);
    ChatPanel& chat = *f.ui.chat();
    REQUIRE(chat.isOpen());
    checkKeyboard(f, chat, chat.field());
}

TEST_CASE("the lobby filter stays above the keyboard at 0, 260 and 400") {
    GameFixture f;
    toPhone(f);
    f.ui.openLobby();
    f.driver.wait(1);
    REQUIRE(f.ui.top() == ScreenId::Lobby);
    LobbyScreen& lobby = *f.ui.lobby();
    lobby.filter().focus();
    checkKeyboard(f, lobby, lobby.filter());
}

TEST_CASE("the chat paints no glyph outside its widget at text scale 1, 1.3 and 2") {
    GameFixture f;
    toPhone(f);
    f.toHud();
    f.driver.key(wb::Key::T);
    f.driver.wait(kTransitions);
    REQUIRE(f.ui.chat()->isOpen());
    f.ui.chat()->post("Mole", "a rather long line of chat that needs to wrap in a narrow panel on a phone");
    checkTextScales(f, *f.ui.chat());
}

TEST_CASE("the lobby paints no glyph outside its widget at text scale 1, 1.3 and 2") {
    GameFixture f;
    toPhone(f);
    f.ui.openLobby();
    f.driver.wait(1);
    REQUIRE(f.ui.top() == ScreenId::Lobby);
    checkTextScales(f, *f.ui.lobby());
}

TEST_CASE("the fixed-size hud keeps its layout at any system text scale while the menus follow it") {
    GameFixture base;  // the desktop: no system text size
    toPhone(base);
    base.toHud();
    // A phone platform follows the system text size, here 2, before the game starts. The menus
    // follow it; the HUD (and its terminal's window) keeps fixed glyphs, as games often do
    // (Widget::setFixedTextSize).
    GameFixture phone(game::test::PhoneTextScale{2});
    REQUIRE(phone.phoneText);
    toPhone(phone);
    REQUIRE(phone.ui.mainMenu());
    CHECK(phone.ctx.textScaleSettings().followSystem);
    CHECK(phone.ctx.fontFactor() == 2);
    CHECK(phone.ui.mainMenu()->play().fontFactor() == 2);
    phone.toHud();
    CHECK(phone.ctx.systemTextScale() == 2);
    CHECK(phone.hud().fixedTextSize());
    CHECK(phone.hud().fontFactor() == 1);
    REQUIRE(phone.ui.terminalWindow());
    CHECK(phone.ui.terminalWindow()->root().fontFactor() == 1);
    CHECK(base.ctx.fontFactor() == 1);
    const std::vector<wb::Rect> a = boundsOf(base.hud()), b = boundsOf(phone.hud());
    REQUIRE(a.size() == b.size());
    CHECK(a == b);
    const std::vector<wb::Rect> ta = boundsOf(base.ui.terminalWindow()->root()),
                                tb = boundsOf(phone.ui.terminalWindow()->root());
    REQUIRE(ta.size() == tb.size());
    CHECK(ta == tb);
}

TEST_CASE("the chat field is lifted above a 400 keyboard in a short window and back") {
    GameFixture f;
    toPhone(f, 500);  // the keyboard's top is at 100, above the field
    f.toHud();
    f.driver.key(wb::Key::T);
    f.driver.wait(kTransitions);
    ChatPanel& chat = *f.ui.chat();
    REQUIRE(chat.isOpen());
    f.driver.wait(0.5);
    const wb::Rect before = chat.bounds();
    f.win.setKeyboardRect(keyboard(f.win, 400));
    f.driver.wait(0.5);
    CHECK(f.win.keyboardLift() > 0);
    CHECK(inputArea(chat.field()).y + inputArea(chat.field()).h <= 100 - kMargin + 0.01f);
    f.win.setKeyboardRect(std::nullopt);
    f.driver.wait(0.5);
    CHECK(f.win.keyboardLift() == 0);
    CHECK(chat.bounds() == before);
}

TEST_CASE("the lobby filter is lifted above a 400 keyboard in a short window and back") {
    GameFixture f;
    toPhone(f, 500);  // the keyboard's top is at 100, above the filter
    f.ui.openLobby();
    f.driver.wait(1);
    REQUIRE(f.ui.top() == ScreenId::Lobby);
    LobbyScreen& lobby = *f.ui.lobby();
    lobby.filter().focus();
    f.driver.wait(0.5);
    f.win.setKeyboardRect(keyboard(f.win, 400));
    f.driver.wait(0.5);
    CHECK(f.win.keyboardLift() > 0);
    CHECK(inputArea(lobby.filter()).y + inputArea(lobby.filter()).h <= 100 - kMargin + 0.01f);
    f.win.setKeyboardRect(std::nullopt);
    f.driver.wait(0.5);
    CHECK(f.win.keyboardLift() == 0);
}
