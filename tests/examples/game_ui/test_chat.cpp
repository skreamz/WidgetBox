#include <string>

#include <doctest/doctest.h>

#include "core/screens/chat_panel.hpp"
#include "core/screens/pause_menu.hpp"
#include "game_fixture.hpp"

using namespace game;
using game::test::GameFixture;
using wb::GamepadButton;
using wb::Key;

namespace {

std::string lastLine(ChatPanel& chat) {
    const std::string text = chat.log().document().text();
    const auto nl = text.rfind('\n');
    return nl == std::string::npos ? text : text.substr(nl + 1);
}

}  // namespace

TEST_CASE("chat caps at 200 lines") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{640, 400}});
    auto& chat = win.root().add<ChatPanel>();
    ctx.update(0);
    CHECK(chat.lineCount() == 0);
    for (int i = 0; i < 250; ++i) chat.post("Bot", "line " + std::to_string(i));
    ctx.update(0);
    CHECK(chat.lineCount() == ChatPanel::kMaxLines);
    CHECK(lastLine(chat) == "Bot: line 249");
    CHECK(chat.log().document().text().starts_with("Bot: line 50\n"));
}

TEST_CASE("enter sends and closes") {
    GameFixture f;
    f.toHud();
    ChatPanel& chat = *f.ui.chat();
    const std::size_t lines = chat.lineCount();
    f.key(Key::T);
    REQUIRE(chat.isOpen());
    CHECK(chat.field().hasFocus());
    CHECK_FALSE(f.ui.gameInputActive());
    f.typeText("hello");
    f.key(Key::Enter);
    CHECK_FALSE(chat.isOpen());
    CHECK(chat.lineCount() == lines + 1);
    CHECK(lastLine(chat) == "You: hello");
    CHECK(f.ui.gameInputActive());
    CHECK(f.win.focusedWidget() == nullptr);
    // The pad's Y opens it too.
    f.press(GamepadButton::Y);
    CHECK(chat.isOpen());
}

TEST_CASE("the chat field stops at 120 characters, asks for Send and closes the keyboard") {
    GameFixture f;
    f.toHud();
    ChatPanel& chat = *f.ui.chat();
    f.key(Key::T);
    REQUIRE(chat.isOpen());
    wb::TextField& field = chat.field();
    CHECK(field.maxLength() == ChatPanel::kMaxLength);
    CHECK(field.textInputOptions().returnKey == wb::ReturnKey::Send);
    CHECK(field.returnAction() == wb::ReturnAction::Done);
    int rejected = 0;
    auto conn = field.rejected.connect([&] { ++rejected; });
    const std::string full(ChatPanel::kMaxLength, 'a');
    f.typeText(full.c_str());
    CHECK(field.text() == full);
    CHECK(rejected == 0);
    // The 121st character is refused, and a longer paste would be cut the same way.
    f.typeText("b");
    CHECK(field.text() == full);
    CHECK(rejected == 1);
    f.key(Key::Enter);
    CHECK_FALSE(chat.isOpen());
    CHECK(lastLine(chat) == "You: " + full);
    CHECK(f.win.focusedWidget() == nullptr);
}

TEST_CASE("escape closes without sending") {
    GameFixture f;
    f.toHud();
    ChatPanel& chat = *f.ui.chat();
    const std::size_t lines = chat.lineCount();
    f.press(GamepadButton::Y);
    REQUIRE(chat.isOpen());
    f.typeText("wasd");
    f.key(Key::Escape);
    CHECK_FALSE(chat.isOpen());
    CHECK(chat.lineCount() == lines);
    CHECK(f.ui.top() == ScreenId::Hud);  // Escape closed the chat; it did not pause
    CHECK(f.ui.gameInputActive());
    // B closes too, and the field starts empty next time.
    f.press(GamepadButton::Y);
    REQUIRE(chat.isOpen());
    CHECK(chat.field().text().empty());
    f.press(GamepadButton::B);
    CHECK_FALSE(chat.isOpen());
    CHECK(f.ui.top() == ScreenId::Hud);
}

TEST_CASE("bots post every 4 seconds of game time only in game") {
    GameFixture f;
    f.run(10);  // the main menu: no game, no chat
    CHECK(f.ui.chat() == nullptr);
    f.toHud();
    ChatPanel& chat = *f.ui.chat();
    const std::size_t start = chat.lineCount();
    CHECK(start == 0);
    f.run(8.05);
    CHECK(chat.lineCount() == 2);
    // Paused: game time stops for the bots too.
    f.press(GamepadButton::Start);
    REQUIRE(f.ui.top() == ScreenId::Pause);
    f.run(8);
    CHECK(chat.lineCount() == 2);
    f.press(GamepadButton::B);
    REQUIRE(f.ui.top() == ScreenId::Hud);
    f.run(4);
    CHECK(chat.lineCount() == 3);
}

TEST_CASE("the chat fades 5 seconds after the last message") {
    // Alone (in game the bots post every 4 s, sooner than the fade): the fade follows the game
    // time GameUi gives update().
    wb::Context ctx;
    wb::ThemeFile theme(ctx, game::test::kThemePath, {.watch = false});
    ctx.setTheme(theme.theme());
    wb::Window& win = ctx.createWindow({.size{640, 400}});
    auto& chat = win.root().add<ChatPanel>();
    ctx.update(0);
    auto advance = [&](float seconds) {
        for (int i = 0; i < static_cast<int>(seconds * 60); ++i) {
            chat.update(1.f / 60);
            ctx.update(1.0 / 60);
        }
    };
    chat.post("Mole", "hi");
    advance(ChatPanel::kFadeSeconds - 0.5f);
    CHECK_FALSE(chat.faded());
    CHECK(chat.tag() == "chat");
    advance(1.5f);
    CHECK(chat.faded());
    CHECK(chat.tag() == "chat-faded");
    CHECK(chat.opacity() == doctest::Approx(0.4f));
    chat.post("Mole", "again");
    ctx.update(0);
    CHECK_FALSE(chat.faded());
    CHECK(chat.opacity() == doctest::Approx(1.f));
    // Opening wakes it as well, and it does not fade while open.
    advance(ChatPanel::kFadeSeconds + 1);
    REQUIRE(chat.faded());
    chat.open();
    CHECK_FALSE(chat.faded());
    advance(ChatPanel::kFadeSeconds + 1);
    CHECK_FALSE(chat.faded());
}
