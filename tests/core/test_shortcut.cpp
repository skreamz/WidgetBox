#include <doctest/doctest.h>

#include "widgetbox/context.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/shortcut.hpp"

namespace {
std::string txt(const char* s, bool apple) { return wb::Shortcut::parse(s)->text(apple); }
}  // namespace

TEST_CASE("Shortcut parse accepts modifiers in any order and case") {
    CHECK(wb::Shortcut::parse("shift+primary+s") ==
          wb::Shortcut{.key = wb::Key::S, .primary = true, .shift = true});
    CHECK(wb::Shortcut::parse("Ctrl+F5")->key == wb::Key::F5);
    CHECK(wb::Shortcut::parse("Alt+[")->key == wb::Key::LeftBracket);
    CHECK(wb::Shortcut::parse("Cmd+Esc")->super);
    CHECK(wb::Shortcut::parse("Option+Del")->alt);
    CHECK(wb::Shortcut::parse("Control+0")->key == wb::Key::Num0);
    CHECK(wb::Shortcut::parse("Ctrl+`")->key == wb::Key::Grave);
}

TEST_CASE("Shortcut parse rejects unknown names, empty keys and repeated modifiers") {
    CHECK(!wb::Shortcut::parse(""));
    CHECK(!wb::Shortcut::parse("Ctrl+"));
    CHECK(!wb::Shortcut::parse("Ctrl+Ctrl+S"));
    CHECK(!wb::Shortcut::parse("Ctrl+Control+S"));
    CHECK(!wb::Shortcut::parse("Hyper+S"));
    CHECK(!wb::Shortcut::parse("S+Ctrl"));
    CHECK(!wb::Shortcut::parse("+S"));
    CHECK(!wb::Shortcut::parse("F13"));
}

TEST_CASE("Shortcut text off Apple") {
    CHECK(txt("Primary+Shift+S", false) == "Ctrl+Shift+S");
    CHECK(txt("F5", false) == "F5");
    CHECK(txt("Primary+Delete", false) == "Ctrl+Del");
    CHECK(txt("Alt+PageDown", false) == "Alt+PgDn");
    CHECK(txt("Super+Alt+Ctrl+Shift+/", false) == "Ctrl+Alt+Shift+Super+/");
}

TEST_CASE("Shortcut text on Apple") {
    CHECK(txt("Primary+Shift+S", true) == "⇧⌘S");
    CHECK(txt("Ctrl+Alt+X", true) == "⌃⌥X");
    CHECK(txt("Primary+Delete", true) == "⌘Del");
}

TEST_CASE("Primary matches Ctrl off Apple and Cmd on Apple, exactly") {
    const auto sc = *wb::Shortcut::parse("Primary+S");
    const wb::KeyEvent ctrl{wb::Key::S, true, false, {.ctrl = true}};
    const wb::KeyEvent cmd{wb::Key::S, true, false, {.super = true}};
    CHECK(sc.matches(ctrl, false));
    CHECK(!sc.matches(ctrl, true));
    CHECK(sc.matches(cmd, true));
    CHECK(!sc.matches(cmd, false));
    const wb::KeyEvent shifted{wb::Key::S, true, false, {.shift = true, .ctrl = true}};
    CHECK(!sc.matches(shifted, false));
    const wb::KeyEvent shiftedCmd{wb::Key::S, true, false, {.shift = true, .super = true}};
    CHECK(!sc.matches(shiftedCmd, true));
    CHECK(!sc.matches(wb::KeyEvent{wb::Key::A, true, false, {.ctrl = true}}, false));
}

TEST_CASE("Shortcut hasCommandModifier resolves Primary") {
    CHECK(wb::Shortcut::parse("Primary+S")->hasCommandModifier(false));
    CHECK(wb::Shortcut::parse("Primary+S")->hasCommandModifier(true));
    CHECK(wb::Shortcut::parse("Alt+S")->hasCommandModifier(false));
    CHECK(!wb::Shortcut::parse("Shift+S")->hasCommandModifier(false));
    CHECK(!wb::Shortcut::parse("F5")->hasCommandModifier(false));
}

TEST_CASE("appleModifiers defaults to the build platform and can be set") {
    wb::Context ctx;
#ifdef __APPLE__
    CHECK(ctx.appleModifiers());
#else
    CHECK(!ctx.appleModifiers());
#endif
    ctx.setAppleModifiers(true);
    CHECK(ctx.appleModifiers());
    ctx.setAppleModifiers(false);
    CHECK(!ctx.appleModifiers());
}
