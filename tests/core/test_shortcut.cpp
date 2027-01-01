#include <doctest/doctest.h>
#include <utility>
#include <initializer_list>

#include <string>
#include <string_view>

#include "widgetbox/context.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/strings.hpp"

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
    CHECK(!wb::Shortcut::parse("F25"));
}

TEST_CASE("Shortcut text off Apple") {
    CHECK(txt("Primary+Shift+S", false) == "Ctrl+Shift+S");
    CHECK(txt("F5", false) == "F5");
    CHECK(txt("Primary+Delete", false) == "Ctrl+Del");
    CHECK(txt("Alt+PageDown", false) == "Alt+PgDn");
    CHECK(txt("Super+Alt+Ctrl+Shift+/", false) == "Ctrl+Alt+Shift+Super+/");
}

TEST_CASE("Shortcut text on Apple") {
    CHECK(txt("Primary+Shift+S", true) == "\u21E7\u2318S");
    CHECK(txt("Ctrl+Alt+X", true) == "\u2303\u2325X");
    CHECK(txt("Primary+Delete", true) == "\u2318Del");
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

TEST_CASE("Shortcut parse rejects Primary with Ctrl or Super") {
    CHECK(!wb::Shortcut::parse("Primary+Ctrl+S"));
    CHECK(!wb::Shortcut::parse("Ctrl+Primary+S"));
    CHECK(!wb::Shortcut::parse("Primary+Cmd+S"));
    CHECK(wb::Shortcut::parse("Primary+Alt+S"));
}

TEST_CASE("Shortcut parse trims whitespace around tokens") {
    const auto want = wb::Shortcut::parse("Ctrl+S");
    REQUIRE(want);
    CHECK(wb::Shortcut::parse(" Ctrl+S") == want);
    CHECK(wb::Shortcut::parse("Ctrl + S") == want);
    CHECK(wb::Shortcut::parse("Ctrl+ S ") == want);
    CHECK(!wb::Shortcut::parse("Ctrl+ "));
    CHECK(!wb::Shortcut::parse("   "));
}

TEST_CASE("Shortcut parse handles plus, case and mixed case") {
    CHECK(!wb::Shortcut::parse("Ctrl+Plus"));
    CHECK(!wb::Shortcut::parse("Ctrl++"));
    CHECK(!wb::Shortcut::parse("+"));
    CHECK(wb::Shortcut::parse("SHIFT+ENTER") == wb::Shortcut{.key = wb::Key::Enter, .shift = true});
    CHECK(wb::Shortcut::parse("cTrL+pAgEuP") == wb::Shortcut{.key = wb::Key::PageUp, .ctrl = true});
}

TEST_CASE("Shortcut keys: Back, Unknown and a text round trip for every key") {
    CHECK(wb::Shortcut::parse("Back")->key == wb::Key::Back);
    CHECK(wb::Shortcut{.key = wb::Key::Back}.text(false) == "Back");
    CHECK(!wb::Shortcut::parse("Unknown"));
    CHECK(wb::Shortcut{}.text(false) == "Unknown");
    CHECK(wb::Shortcut{.ctrl = true}.text(false) == "Ctrl+Unknown");
    for (int k = static_cast<int>(wb::Key::Tab); k <= static_cast<int>(wb::Key::Menu); ++k) {
        for (bool apple : {false, true}) {
            wb::Shortcut s{.key = static_cast<wb::Key>(k), .shift = true};
            const std::string t = s.text(false);
            CAPTURE(k);
            CHECK(!t.empty());
            CHECK(t.back() != '+');
            CHECK(wb::Shortcut::parse(t) == s);
            CHECK(!s.text(apple).empty());
        }
    }
    CHECK(wb::Shortcut::parse("Ins") == wb::Shortcut::parse("Insert"));
    CHECK(wb::Shortcut::parse("PgDn") == wb::Shortcut::parse("PageDown"));
    CHECK(txt("Shift+S", true) == "\u21E7S");
}

TEST_CASE("shortcut names are translated for display only") {
    wb::Strings german;
    CHECK_FALSE(german.set(wb::StringId::KeyCtrl, "Strg"));
    CHECK_FALSE(german.set(wb::StringId::KeyShift, "Umschalt"));
    CHECK_FALSE(german.set(wb::StringId::KeyDelete, "Entf"));
    CHECK_FALSE(german.set(wb::StringId::KeyUnknown, "Unbekannt"));
    const auto text = [&](const char* s, bool apple) { return wb::Shortcut::parse(s)->text(apple, german); };
    CHECK(text("Ctrl+S", false) == "Strg+S");
    CHECK(text("Primary+Shift+Delete", false) == "Strg+Umschalt+Entf");
    CHECK(text("Alt+F5", false) == "Alt+F5");
    CHECK(text("Ctrl+Shift+Delete", true) == "\u2303\u21E7Entf");
    CHECK(text("Primary+S", true) == "\u2318S");
    CHECK(wb::Shortcut{}.text(false, german) == "Unbekannt");
    CHECK(wb::Shortcut{}.text(false) == "Unknown");

    // Every key: text(apple) stays English and parses back, and is what an English table gives.
    for (int k = 0; k <= 200; ++k) {
        const wb::Shortcut s{.key = static_cast<wb::Key>(k), .alt = true, .shift = true, .super = true};
        const std::string english = s.text(false);
        CAPTURE(english);
        CHECK(s.text(false, wb::Strings{}) == english);
        CHECK(s.text(true, wb::Strings{}) == s.text(true));
        if (english.ends_with("Unknown")) continue;
        CHECK(wb::Shortcut::parse(english) == s);
    }
}

TEST_CASE("shortcut: every key's name parses back") {
    for (int i = static_cast<int>(wb::Key::Unknown) + 1; i <= static_cast<int>(wb::Key::F24); ++i) {
        const wb::Shortcut plain{.key = static_cast<wb::Key>(i)};
        const wb::Shortcut held{.key = plain.key, .ctrl = true, .alt = true};
        CAPTURE(i);
        CAPTURE(plain.text(false));
        CHECK(plain.text(false) != "Unknown");
        CHECK(wb::Shortcut::parse(plain.text(false)) == plain);
        CHECK(wb::Shortcut::parse(held.text(false)) == held);
    }
    CHECK(wb::Shortcut::parse("Keypad5")->key == wb::Key::Keypad5);
    CHECK(wb::Shortcut::parse("keypad 5")->text(false) == "Keypad 5");
    // What is shown has spaces, and both forms are read.
    for (const auto& [name, shown] : std::initializer_list<std::pair<std::string_view, std::string_view>>{
             {"LeftShift", "Left Shift"}, {"RightShift", "Right Shift"}, {"LeftCtrl", "Left Ctrl"},
             {"RightCtrl", "Right Ctrl"}, {"LeftAlt", "Left Alt"}, {"RightAlt", "Right Alt"},
             {"LeftSuper", "Left Super"}, {"RightSuper", "Right Super"}, {"CapsLock", "Caps Lock"},
             {"NumLock", "Num Lock"}, {"NonUsBackslash", "Key Beside Left Shift"}, {"PrintScreen", "Print Screen"},
             {"ScrollLock", "Scroll Lock"}, {"Pause", "Pause"}}) {
        CAPTURE(name);
        const auto key = wb::Shortcut::parse(name);
        REQUIRE(key);
        CHECK(key->text(false) == shown);
        CHECK(wb::Shortcut::parse(shown) == key);
        CHECK(wb::Shortcut::parse("Ctrl+" + std::string(shown)) == wb::Shortcut::parse("Ctrl+" + std::string(name)));
    }
    CHECK(wb::Shortcut::parse("KeypadAdd")->text(false) == "Keypad +");
    CHECK(wb::Shortcut::parse("Ctrl+Keypad +")->key == wb::Key::KeypadAdd);
    CHECK(wb::Shortcut::parse("Shift+F24")->key == wb::Key::F24);
    CHECK(!wb::Shortcut::parse("Ctrl+Keypad ++"));
    CHECK(!wb::Shortcut::parse("Ctrl++"));
    CHECK(!wb::Shortcut::parse("Shift"));
}

TEST_CASE("shortcut: the new keys show through the strings") {
    wb::Strings strings;
    REQUIRE_FALSE(strings.set(wb::StringId::KeyLeftShift, "Maj gauche"));
    REQUIRE_FALSE(strings.set(wb::StringId::KeyKeypad, "Pave {key}"));
    CHECK(wb::Shortcut{.key = wb::Key::LeftShift}.text(false, strings) == "Maj gauche");
    CHECK(wb::Shortcut{.key = wb::Key::Keypad5}.text(false, strings) == "Pave 5");
    CHECK(wb::Shortcut{.key = wb::Key::KeypadDivide, .ctrl = true}.text(false, strings) == "Ctrl+Pave /");
    CHECK(wb::Shortcut{.key = wb::Key::F13}.text(false, strings) == "F13");
}

TEST_CASE("shortcut: a modifier key matches with its own flag") {
    const wb::Shortcut shift{.key = wb::Key::LeftShift};
    CHECK(shift.matches(wb::KeyEvent{wb::Key::LeftShift, true, false, {.shift = true}}, false));
    CHECK(shift.matches(wb::KeyEvent{wb::Key::LeftShift, true}, false));
    CHECK(!shift.matches(wb::KeyEvent{wb::Key::LeftShift, true, false, {.shift = true, .ctrl = true}}, false));
    CHECK(!shift.matches(wb::KeyEvent{wb::Key::RightShift, true, false, {.shift = true}}, false));
    const wb::Shortcut ctrlShift{.key = wb::Key::RightShift, .ctrl = true};
    CHECK(ctrlShift.matches(wb::KeyEvent{wb::Key::RightShift, true, false, {.shift = true, .ctrl = true}}, false));
    CHECK(!ctrlShift.matches(wb::KeyEvent{wb::Key::RightShift, true, false, {.shift = true}}, false));
    const wb::Shortcut ctrl{.key = wb::Key::RightCtrl};
    CHECK(ctrl.matches(wb::KeyEvent{wb::Key::RightCtrl, true, false, {.ctrl = true}}, false));
    const wb::Shortcut alt{.key = wb::Key::LeftAlt};
    CHECK(alt.matches(wb::KeyEvent{wb::Key::LeftAlt, true, false, {.alt = true}}, false));
    const wb::Shortcut super{.key = wb::Key::LeftSuper};
    CHECK(super.matches(wb::KeyEvent{wb::Key::LeftSuper, true, false, {.super = true}}, true));
    // Another key still needs the flags exact.
    CHECK(!wb::Shortcut{.key = wb::Key::A}.matches(wb::KeyEvent{wb::Key::A, true, false, {.shift = true}}, false));
}
