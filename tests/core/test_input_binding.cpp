// InputBinding (input_binding.cpp), ButtonPrompt's key binding and KeyBindingButton.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/binding_button.hpp"
#include "widgetbox/button_prompt.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/input_binding.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/test_driver.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_screen.hpp"

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

namespace {

using wb::Key;
using wb::InputBinding;
using wb::KeyEvent;
using wb::Modifiers;
using wb::MouseButton;
using wb::PointerAction;
using wb::PointerEvent;
using wb::PointerType;
using wb::ScrollEvent;
using wb::StringId;
using wb::WheelDirection;
using Results = std::vector<std::optional<InputBinding>>;

// What a keyboard that is no US one prints, by place.
struct Layout : wb::test::FakePlatform {
    std::map<Key, Key> keys;
    std::map<Key, std::string> labels;
    Key keyAt(Key position) override {
        const auto it = keys.find(position);
        return it == keys.end() ? position : it->second;
    }
    std::string keyLabel(Key position) override {
        const auto it = labels.find(position);
        return it == labels.end() ? std::string() : it->second;
    }
};

KeyEvent down(Key k, Modifiers m = {}) { return {k, true, false, m, k}; }
KeyEvent up(Key k, Modifiers m = {}) { return {k, false, false, m, k}; }
PointerEvent mouse(PointerAction a, int button, Modifiers m = {}) {
    return {.action = a, .type = PointerType::Mouse, .pos = {}, .button = button, .mods = m};
}
ScrollEvent wheel(wb::Vec2 delta, Modifiers m = {}) { return {{}, delta, m}; }

std::vector<Modifiers> everyModifierSet() {
    std::vector<Modifiers> out;
    for (unsigned i = 0; i < 16; ++i)
        out.push_back({.shift = (i & 1U) != 0, .ctrl = (i & 2U) != 0, .alt = (i & 4U) != 0, .super = (i & 8U) != 0});
    return out;
}

// Whether b is a modifier key, by name, with its own flag.
bool ownFlag(const InputBinding& b) {
    const Key* const k = std::get_if<Key>(&b.input);
    if (!k || b.physical) return false;
    return ((*k == Key::LeftShift || *k == Key::RightShift) && b.mods.shift) ||
           ((*k == Key::LeftCtrl || *k == Key::RightCtrl) && b.mods.ctrl) ||
           ((*k == Key::LeftAlt || *k == Key::RightAlt) && b.mods.alt) ||
           ((*k == Key::LeftSuper || *k == Key::RightSuper) && b.mods.super);
}

struct Fixture {
    Layout platform;
    wb::test::RecordingAccessBridge bridge;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TestDriver ui{win};
    Fixture() {
        ctx.setPlatform(&platform);
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        ctx.setAppleModifiers(false);
        ctx.update(0);
    }
    ~Fixture() { ctx.setAccessibilityBridge(nullptr); }
    std::string spoken(const wb::Widget& w) {
        ctx.update(0);
        const wb::AccessNode* n = ctx.accessibilityTree()->node({w.serial(), 0});
        return n ? n->info.name : std::string("(none)");
    }
    std::string described(const wb::Widget& w) {
        ctx.update(0);
        const wb::AccessNode* n = ctx.accessibilityTree()->node({w.serial(), 0});
        return n ? n->info.description : std::string("(none)");
    }
};

// Records the pointer and wheel events it gets, and takes them.
struct Pointed : wb::Widget {
    std::vector<wb::Event> seen;
    Pointed() { setHitTestVisible(true); }
    WB_TEST_NOINLINE bool handleEvent(const wb::Event& e) override {
        if (std::holds_alternative<ScrollEvent>(e) || std::holds_alternative<PointerEvent>(e)) seen.push_back(e);
        return true;
    }
    int matches(const InputBinding& b) const {
        const auto n = std::count_if(seen.begin(), seen.end(), [&](const wb::Event& e) { return b.matches(e); });
        return static_cast<int>(n);
    }
};

struct ButtonFixture : Fixture {
    wb::KeyBindingButton& b = col.add<wb::KeyBindingButton>(InputBinding{Key::W});
    Results got;
    wb::ScopedConnection conn;
    ButtonFixture() {
        conn = b.captured.connect([this](const std::optional<InputBinding>& r) { got.push_back(r); });
        ctx.update(0);
    }
    void start() {
        b.focus();
        ui.key(Key::Enter);
        REQUIRE(b.capturing());
    }
};

// A screen in the world with a widget that fills it.
struct ScreenFixture : ButtonFixture {
    wb::WorldScreen screen{ctx, {.size{200, 100}}};
    Pointed& p = screen.content().add<Pointed>();
    ScreenFixture() {
        p.layout().offsets = {0, 0, 200, 100};
        ctx.update(0);
    }
    void aim() {  // as a game does each frame
        screen.pointerMove(wb::Vec2{0.5f, 0.5f});
        ctx.update(0);
    }
};

wb::Strings marked() {
    wb::Strings s;
    for (const StringId id : wb::Strings::all())
        CHECK_FALSE(s.set(id, "<" + std::string(wb::Strings::english(id)) + ">"));
    return s;
}

}  // namespace

TEST_CASE("InputBinding: W matches while Shift is held") {
    const InputBinding w{Key::W};
    CHECK(w.matches(down(Key::W)));
    CHECK(w.matches(down(Key::W, {.shift = true})));
    CHECK(w.matches(up(Key::W)));
    CHECK_FALSE(w.matches(down(Key::S)));
    CHECK_FALSE(w.matches(KeyEvent{Key::W, true, true}));  // a repeat is no press
    CHECK_FALSE(w.matches(wb::TextInputEvent{"w"}));
    CHECK_FALSE(w.matches(mouse(PointerAction::Down, 0)));
}

TEST_CASE("InputBinding: releasing Shift first still releases W") {
    const InputBinding w{Key::W, {.shift = true}};
    CHECK_FALSE(w.matches(down(Key::W)));
    CHECK(w.matches(down(Key::W, {.shift = true})));
    CHECK(w.matches(up(Key::W)));
    CHECK_FALSE(w.matches(up(Key::LeftShift)));
}

TEST_CASE("InputBinding: Ctrl+S needs Ctrl on the press only") {
    const InputBinding s{Key::S, {.ctrl = true}};
    CHECK_FALSE(s.matches(down(Key::S)));
    CHECK_FALSE(s.matches(down(Key::S, {.super = true})));
    CHECK(s.matches(down(Key::S, {.ctrl = true})));
    CHECK(s.matches(down(Key::S, {.shift = true, .ctrl = true})));
    CHECK(s.matches(up(Key::S)));
    for (const Modifiers& need : everyModifierSet())
        for (const Modifiers& held : everyModifierSet()) {
            const bool all = (!need.shift || held.shift) && (!need.ctrl || held.ctrl) && (!need.alt || held.alt) &&
                             (!need.super || held.super);
            CHECK(InputBinding{Key::S, need}.matches(down(Key::S, held)) == all);
        }
}

TEST_CASE("InputBinding: a modifier key matches whatever its own flag says") {
    const std::pair<Key, Modifiers> keys[] = {
        {Key::LeftShift, {.shift = true}}, {Key::RightShift, {.shift = true}}, {Key::LeftCtrl, {.ctrl = true}},
        {Key::RightCtrl, {.ctrl = true}},  {Key::LeftAlt, {.alt = true}},      {Key::RightAlt, {.alt = true}},
        {Key::LeftSuper, {.super = true}}, {Key::RightSuper, {.super = true}},
    };
    for (const auto& [key, own] : keys) {
        CAPTURE(static_cast<int>(key));
        for (const Modifiers& bound : {Modifiers{}, own}) {
            CHECK(InputBinding{key, bound}.matches(down(key)));
            CHECK(InputBinding{key, bound}.matches(down(key, own)));
            CHECK(InputBinding{key, bound}.matches(up(key)));
        }
    }
    const InputBinding both{Key::LeftShift, {.ctrl = true}};
    CHECK_FALSE(both.matches(down(Key::LeftShift, {.shift = true})));
    CHECK(both.matches(down(Key::LeftShift, {.shift = true, .ctrl = true})));
}

TEST_CASE("InputBinding: a place is matched by the position alone") {
    const InputBinding w{.input = Key::W, .physical = true};
    CHECK(w.matches(KeyEvent{Key::Z, true, false, {}, Key::W}));  // a French keyboard
    CHECK(w.matches(KeyEvent{Key::Unknown, false, false, {}, Key::W}));
    CHECK_FALSE(w.matches(KeyEvent{Key::W, true, false, {}, Key::Z}));
    // Nothing bound matches nothing.
    CHECK_FALSE(InputBinding{}.matches(KeyEvent{Key::Unknown, true}));
    CHECK_FALSE(InputBinding{.physical = true}.matches(KeyEvent{Key::W, true}));
}

TEST_CASE("InputBinding: a place is compared with the key when the host gives no position") {
    const InputBinding w{.input = Key::W, .physical = true};
    CHECK(w.matches(KeyEvent{Key::W, true}));
    CHECK(w.matches(KeyEvent{Key::W, false}));
    CHECK_FALSE(w.matches(KeyEvent{Key::Z, true}));
    CHECK_FALSE(w.matches(KeyEvent{Key::Unknown, true}));
    CHECK_FALSE(w.matches(KeyEvent{Key::W, true, true}));
    const InputBinding ctrlW{.input = Key::W, .mods = {.ctrl = true}, .physical = true};
    CHECK_FALSE(ctrlW.matches(KeyEvent{Key::W, true}));
    CHECK(ctrlW.matches(KeyEvent{Key::W, true, false, {.ctrl = true}}));
    const InputBinding shift{.input = Key::LeftShift, .physical = true};
    CHECK(shift.matches(KeyEvent{Key::LeftShift, true, false, {.shift = true}}));
    // A position that is told still decides alone.
    CHECK_FALSE(w.matches(KeyEvent{Key::W, true, false, {}, Key::Z}));
    CHECK_FALSE(InputBinding{.physical = true}.matches(KeyEvent{Key::Unknown, true}));

    // A capture on such a host gives the binding that the game has as its default.
    const auto got = InputBinding::from({.input = Key::W}, true);
    REQUIRE(got);
    CHECK(got->physical);
    CHECK(*got == w);
    CHECK(got->save() == "@W");
    CHECK(InputBinding::parse(got->save()) == w);
    const auto side = InputBinding::from({.input = Key::LeftCtrl, .mods = {.shift = true}}, true);
    CHECK(side == InputBinding{.input = Key::LeftCtrl, .mods = {.shift = true}, .physical = true});
}

TEST_CASE("InputBinding: mouse buttons") {
    for (int i = 0; i < 5; ++i) {
        const InputBinding b{static_cast<MouseButton>(i), {.alt = true}};
        for (int button = 0; button < 6; ++button) {
            CHECK(b.matches(mouse(PointerAction::Down, button, {.alt = true})) == (i == button));
            CHECK(b.matches(mouse(PointerAction::Up, button)) == (i == button));
        }
        CHECK_FALSE(b.matches(mouse(PointerAction::Down, i)));
        CHECK(b.matches(mouse(PointerAction::Cancel, 0)));  // every button is let go
        CHECK_FALSE(b.matches(mouse(PointerAction::Move, i, {.alt = true})));
        CHECK_FALSE(b.matches(mouse(PointerAction::Leave, i, {.alt = true})));
    }
    PointerEvent touch = mouse(PointerAction::Down, 0);
    touch.type = PointerType::Touch;
    CHECK_FALSE(InputBinding{MouseButton::Primary}.matches(touch));
}

TEST_CASE("InputBinding: the wheel, in whole notches and smooth") {
    const std::pair<wb::Vec2, WheelDirection> turns[] = {
        {{0, 1}, WheelDirection::Up},        {{0, -1}, WheelDirection::Down},     {{-1, 0}, WheelDirection::Left},
        {{1, 0}, WheelDirection::Right},     {{0, 0.05f}, WheelDirection::Up},    {{0, -3}, WheelDirection::Down},
        {{0.1f, -0.2f}, WheelDirection::Down}, {{0.2f, 0.1f}, WheelDirection::Right}, {{1, 1}, WheelDirection::Up},
    };
    for (const auto& [delta, way] : turns)
        for (int i = 0; i < 4; ++i) {
            const auto other = static_cast<WheelDirection>(i);
            CAPTURE(delta.x);
            CAPTURE(delta.y);
            CHECK(InputBinding{other}.matches(wheel(delta)) == (other == way));
        }
    for (int i = 0; i < 4; ++i) CHECK_FALSE(InputBinding{static_cast<WheelDirection>(i)}.matches(wheel({0, 0})));
    const InputBinding zoom{WheelDirection::Up, {.ctrl = true}};
    CHECK_FALSE(zoom.matches(wheel({0, 1})));
    CHECK(zoom.matches(wheel({0, 1}, {.ctrl = true})));
}

TEST_CASE("the wheel tells widgets the modifiers held") {
    Fixture f;
    struct Probe : wb::Widget {
        std::vector<Modifiers> seen;
        WB_TEST_NOINLINE bool handleEvent(const wb::Event& e) override {
            if (const auto* s = std::get_if<ScrollEvent>(&e)) seen.push_back(s->mods);
            return true;
        }
    };
    auto& p = f.col.add<Probe>();
    p.layout().preferred = wb::Size{100, 100};
    f.ctx.update(0);
    const ScrollEvent turn = wheel({0, 1}, {.alt = true});  // what was queued doesn't matter
    f.ui.send(turn);
    f.ui.send(down(Key::LeftCtrl));
    f.ui.send(turn);
    f.ui.send(up(Key::LeftCtrl));
    f.ui.send(turn);
    REQUIRE(p.seen.size() == 3);
    CHECK_FALSE(p.seen[0].ctrl);
    CHECK_FALSE(p.seen[0].alt);
    CHECK(p.seen[1].ctrl);
    CHECK(p.seen[1].primary);
    CHECK_FALSE(p.seen[2].ctrl);
}

TEST_CASE("a wheel's modifiers stay while a world screen is aimed at") {
    ScreenFixture f;
    const InputBinding zoom{WheelDirection::Up, {.ctrl = true}};
    f.ui.send(down(Key::LeftCtrl));  // platforms differ on whether its own event counts it
    f.aim();
    f.screen.scroll({0, 1});
    f.ctx.update(0);
    CHECK(f.p.matches(zoom) == 1);
    f.aim();
    auto& p = f.col.add<Pointed>();
    p.layout().preferred = wb::Size{100, 100};
    f.ctx.update(0);
    const wb::Rect r = p.bounds();
    f.aim();
    f.ui.send(ScrollEvent{r.center(), {0, 1}});
    CHECK(p.matches(zoom) == 1);
    f.ui.send(up(Key::LeftCtrl));
    f.aim();
    f.screen.scroll({0, 1});
    f.ctx.update(0);
    CHECK(f.p.matches(zoom) == 1);  // no more
    CHECK(f.p.matches(InputBinding{WheelDirection::Up}) == 2);
}

TEST_CASE("KeyBindingButton: Ctrl and the wheel while a world screen is aimed at") {
    ScreenFixture f;
    f.start();
    f.ui.send(down(Key::LeftCtrl));
    f.aim();
    f.ui.send(wheel({0, 1}));
    REQUIRE(f.got.size() == 1);
    CHECK(f.got[0] == InputBinding{WheelDirection::Up, {.ctrl = true}});
}

TEST_CASE("a click through a world screen has the modifiers held") {
    ScreenFixture f;
    const InputBinding pick{MouseButton::Primary, {.ctrl = true}};
    f.aim();
    f.screen.pointerDown();
    f.screen.pointerUp();
    f.ctx.update(0);
    CHECK(f.p.matches(pick) == 1);  // the release alone
    f.p.seen.clear();
    // The modifiers are those at the delivery, also of a key queued after the press before it.
    f.ctx.queueEvent(f.win.id(), down(Key::LeftCtrl, {.ctrl = true}));
    f.screen.pointerDown();
    f.screen.pointerUp();
    f.ctx.update(0);
    REQUIRE(f.p.seen.size() == 2);
    for (const wb::Event& e : f.p.seen) {
        CHECK(std::get<PointerEvent>(e).mods.ctrl);
        CHECK(std::get<PointerEvent>(e).mods.primary);
        CHECK_FALSE(std::get<PointerEvent>(e).mods.shift);
    }
    CHECK(f.p.matches(pick) == 2);
    f.ctx.queueEvent(f.win.id(), up(Key::LeftCtrl));
    f.screen.pointerDown();
    f.ctx.update(0);
    CHECK_FALSE(std::get<PointerEvent>(f.p.seen.back()).mods.ctrl);

    // And a capture takes such a click with them.
    f.screen.pointerUp();
    f.ctx.update(0);
    f.ui.wait(1);
    f.start();
    f.ui.send(down(Key::LeftCtrl));
    f.screen.pointerDown();
    f.ctx.update(0);
    REQUIRE(f.got.size() == 1);
    CHECK(f.got[0] == pick);
}

TEST_CASE("TestDriver: the wheel with modifiers") {
    ButtonFixture f;
    f.start();
    f.ui.wheel(f.b, {0, 1}, {.ctrl = true});
    REQUIRE(f.got.size() == 1);
    CHECK(f.got[0] == InputBinding{WheelDirection::Up, {.ctrl = true}});
    auto& p = f.col.add<Pointed>();
    p.layout().preferred = wb::Size{100, 100};
    f.ctx.update(0);
    f.ui.wait(1);  // past the turn that was taken
    f.ui.wheel(p, {0, 1}, {.primary = true});
    f.ui.wheel(p, {0, 1});
    std::vector<bool> ctrl;
    for (const wb::Event& e : p.seen)
        if (const auto* s = std::get_if<ScrollEvent>(&e)) ctrl.push_back(s->mods.ctrl);
    CHECK(ctrl == std::vector<bool>{true, false});
    // Those of a press that is held stay.
    f.ui.press(p, {.mods = {.shift = true}});
    f.ui.wheel(p, {0, 1}, {.ctrl = true});
    f.ui.release();
    const auto last = std::find_if(p.seen.rbegin(), p.seen.rend(),
                                   [](const wb::Event& e) { return std::holds_alternative<ScrollEvent>(e); });
    REQUIRE(last != p.seen.rend());
    CHECK(std::get<ScrollEvent>(*last).mods.ctrl);
    CHECK(std::get<ScrollEvent>(*last).mods.shift);
}

TEST_CASE("InputBinding: a modifier key's own flag is not compared, saved or shown") {
    const wb::Strings english;
    const InputBinding plain{Key::LeftShift}, flagged{Key::LeftShift, {.shift = true}};
    CHECK(plain == flagged);
    CHECK(flagged.save() == "LeftShift");
    CHECK(flagged.text(false, english) == plain.text(false, english));
    CHECK(InputBinding::parse("Shift+LeftShift") == plain);
    const InputBinding both{Key::LeftShift, {.shift = true, .ctrl = true}};
    CHECK(both == InputBinding{Key::LeftShift, {.ctrl = true}});
    CHECK_FALSE(both == plain);
    CHECK(both.save() == "Ctrl+LeftShift");
    CHECK_FALSE(InputBinding{Key::S, {.shift = true}} == InputBinding{Key::S});
    // A place's key depends on the keyboard, so there it counts, and shows where it is another's.
    const InputBinding place{.input = Key::LeftAlt, .mods = {.alt = true}, .physical = true};
    CHECK_FALSE(place == InputBinding{.input = Key::LeftAlt, .physical = true});
    CHECK(place.save() == "Alt+@LeftAlt");
    CHECK(InputBinding::parse("Alt+@LeftAlt") == place);
    Layout usual, swapped;
    swapped.keys = {{Key::LeftAlt, Key::LeftCtrl}, {Key::LeftCtrl, Key::LeftAlt}};
    CHECK(place.text(false, english) == "Left Alt");
    CHECK(place.text(false, english, &usual) == "Left Alt");
    CHECK(place.text(false, english, &swapped) == "Alt+Left Ctrl");
}

TEST_CASE("InputBinding: swapped modifier keys keep a modifier that is held") {
    // Ctrl and Alt swapped in the layout: Alt is held, and the key at LeftAlt types Ctrl.
    const KeyEvent press{Key::LeftCtrl, true, false, {.ctrl = true, .alt = true}, Key::LeftAlt};
    const auto b = InputBinding::from({.input = Key::LeftCtrl, .mods = {.alt = true}, .position = Key::LeftAlt}, true);
    REQUIRE(b);
    CHECK(b->save() == "Alt+@LeftAlt");
    CHECK(b->matches(press));
    CHECK_FALSE(b->matches(KeyEvent{Key::LeftCtrl, true, false, {.ctrl = true}, Key::LeftAlt}));
    // The pressed key's own flag doesn't matter.
    const InputBinding own{.input = Key::LeftAlt, .mods = {.ctrl = true}, .physical = true};
    CHECK(own.matches(KeyEvent{Key::LeftCtrl, true, false, {}, Key::LeftAlt}));
}

TEST_CASE("InputBinding: nothing bound shows nothing") {
    const wb::Strings english;
    Layout none;
    none.keys[Key::W] = Key::Unknown;
    for (const InputBinding& b :
         {InputBinding{}, InputBinding{Key::Unknown, {.ctrl = true}}, InputBinding{.physical = true}}) {
        CHECK(b.text(false, english).empty());
        CHECK(b.text(true, english, &none).empty());
        CHECK(b.save().empty());
        CHECK(b == InputBinding{});
    }
    CHECK_FALSE(InputBinding{} == InputBinding{Key::W});

    Fixture f;
    auto& p = f.col.add<wb::ButtonPrompt>(InputBinding{}, "Lean");
    auto& bare = f.col.add<wb::ButtonPrompt>(InputBinding{});
    auto& b = f.col.add<wb::KeyBindingButton>(InputBinding{});
    auto& empty = f.col.add<wb::KeyBindingButton>();
    f.ctx.update(0);
    CHECK(p.measure({400, 300}) == wb::Size{0, 0});  // its label included, as for nullopt
    CHECK(bare.accessibleName().empty());
    CHECK(b.prompt().bounds().w == 0);
    CHECK(b.bounds().w == empty.bounds().w);
    CHECK(f.spoken(b) == f.spoken(empty));
    f.ctx.paintWindow(f.win);
    // A known place whose key the platform can't name is bound, and shows.
    f.platform.keys[Key::W] = Key::Unknown;
    b.setBinding(InputBinding{.input = Key::W, .physical = true});
    f.ctx.update(0);
    CHECK(b.prompt().bounds().w > 0);
    CHECK(f.spoken(b) == "Unknown");
}

TEST_CASE("InputBinding: save and parse") {
    std::vector<InputBinding> inputs;
    for (int k = static_cast<int>(Key::Unknown) + 1; k <= static_cast<int>(Key::F24); ++k) {
        inputs.push_back({static_cast<Key>(k)});
        inputs.push_back({.input = static_cast<Key>(k), .physical = true});
    }
    for (int i = 0; i < 5; ++i) inputs.push_back({static_cast<MouseButton>(i)});
    for (int i = 0; i < 4; ++i) inputs.push_back({static_cast<WheelDirection>(i)});
    std::set<std::string> texts;
    for (InputBinding b : inputs)
        for (const Modifiers& m : everyModifierSet()) {
            b.mods = m;
            const std::string saved = b.save();
            CAPTURE(saved);
            REQUIRE_FALSE(saved.empty());
            CHECK(texts.insert(saved).second != ownFlag(b));  // no two alike, but for a modifier's own flag
            CHECK(InputBinding::parse(saved) == b);
            CHECK_FALSE(InputBinding::parse(saved + " "));
            CHECK_FALSE(InputBinding::parse(saved + "+"));
            CHECK_FALSE(InputBinding::parse(" " + saved));
        }
}

// The format of files that exist: a name here never changes.
TEST_CASE("InputBinding: the saved names") {
    const std::pair<InputBinding, std::string_view> names[] = {
        {{Key::S, {.ctrl = true}}, "Ctrl+S"},
        {{Key::S, {.shift = true, .ctrl = true, .alt = true, .super = true}}, "Ctrl+Alt+Shift+Super+S"},
        {{.input = Key::W, .physical = true}, "@W"},
        {{.input = Key::W, .mods = {.ctrl = true}, .physical = true}, "Ctrl+@W"},
        {{MouseButton::Primary}, "Mouse Primary"},
        {{MouseButton::Middle}, "Mouse Middle"},
        {{MouseButton::Secondary}, "Mouse Secondary"},
        {{MouseButton::Back}, "Mouse Back"},
        {{MouseButton::Forward}, "Mouse Forward"},
        {{WheelDirection::Up}, "Wheel Up"},
        {{WheelDirection::Down}, "Wheel Down"},
        {{WheelDirection::Left}, "Wheel Left"},
        {{WheelDirection::Right}, "Wheel Right"},
        {{Key::A}, "A"}, {{Key::Num0}, "0"}, {{Key::Num9}, "9"}, {{Key::F1}, "F1"}, {{Key::F24}, "F24"},
        {{Key::Enter}, "Enter"}, {{Key::Escape}, "Escape"}, {{Key::Tab}, "Tab"}, {{Key::Space}, "Space"},
        {{Key::Backspace}, "Backspace"}, {{Key::Delete}, "Delete"}, {{Key::Insert}, "Insert"},
        {{Key::Home}, "Home"}, {{Key::End}, "End"}, {{Key::PageUp}, "PageUp"}, {{Key::PageDown}, "PageDown"},
        {{Key::Left}, "Left"}, {{Key::Right}, "Right"}, {{Key::Up}, "Up"}, {{Key::Down}, "Down"},
        {{Key::Menu}, "Menu"}, {{Key::Back}, "Back"}, {{Key::Minus}, "-"}, {{Key::Equals}, "="},
        {{Key::LeftBracket}, "["}, {{Key::RightBracket}, "]"}, {{Key::Backslash}, "\\"}, {{Key::Semicolon}, ";"},
        {{Key::Apostrophe}, "'"}, {{Key::Comma}, ","}, {{Key::Period}, "."}, {{Key::Slash}, "/"}, {{Key::Grave}, "`"},
        {{Key::LeftShift}, "LeftShift"}, {{Key::RightShift}, "RightShift"}, {{Key::LeftCtrl}, "LeftCtrl"},
        {{Key::RightCtrl}, "RightCtrl"}, {{Key::LeftAlt}, "LeftAlt"}, {{Key::RightAlt}, "RightAlt"},
        {{Key::LeftSuper}, "LeftSuper"}, {{Key::RightSuper}, "RightSuper"}, {{Key::CapsLock}, "CapsLock"},
        {{Key::NumLock}, "NumLock"}, {{Key::NonUsBackslash}, "NonUsBackslash"}, {{Key::PrintScreen}, "PrintScreen"},
        {{Key::ScrollLock}, "ScrollLock"}, {{Key::Pause}, "Pause"}, {{Key::Keypad0}, "Keypad0"},
        {{Key::Keypad9}, "Keypad9"}, {{Key::KeypadDecimal}, "KeypadDecimal"}, {{Key::KeypadDivide}, "KeypadDivide"},
        {{Key::KeypadMultiply}, "KeypadMultiply"}, {{Key::KeypadSubtract}, "KeypadSubtract"},
        {{Key::KeypadAdd, {.ctrl = true}}, "Ctrl+KeypadAdd"},
    };
    for (const auto& [b, name] : names) {
        CAPTURE(name);
        CHECK(b.save() == name);
        CHECK(InputBinding::parse(name) == b);
    }
    CHECK(InputBinding::parse("shift+ctrl+s") == InputBinding{Key::S, {.shift = true, .ctrl = true}});
    CHECK(InputBinding::parse("mouse secondary") == InputBinding{MouseButton::Secondary});
    CHECK(InputBinding{}.save().empty());  // nothing bound
}

TEST_CASE("InputBinding: what parse refuses") {
    for (const std::string_view bad :
         {"", " ", "+", "++", "Ctrl", "Ctrl+", "Ctrl++", "+S", "Ctrl+Ctrl+S", "Ctrl+ctrl+S", "S+Ctrl", "A+B", "Ctrl S",
          "Ctrl + S", "S ", "S\n", "SS", "@", "@@W", "@ W", "@Ctrl+W", "@Mouse Primary", "@Wheel Up", "Unknown",
          "Primary+S", "Cmd+S", "Esc", "Keypad +", "Ctrl+Keypad +", "Keypad 5", "Keypad", "Mouse", "Mouse ",
          "Mouse  Primary", "Mouse Up", "Mouse Left", "MousePrimary", "Wheel", "Wheel Back", "WheelUp", "Wheel Up Up",
          "F0", "F25", "10", "\xC3\xA9", "\xFF\xFE", "Mouse 1"}) {
        CAPTURE(bad);
        CHECK_FALSE(InputBinding::parse(bad));
    }
    CHECK_FALSE(InputBinding::parse(std::string_view("S\0", 2)));
    CHECK_FALSE(InputBinding::parse(std::string(100000, '+')));
}

TEST_CASE("InputBinding: Modifiers::primary says nothing") {
    const InputBinding plain{Key::S, {.ctrl = true}}, marked{Key::S, {.ctrl = true, .primary = true}};
    CHECK(plain == marked);
    CHECK(marked.save() == "Ctrl+S");
    CHECK(marked.matches(down(Key::S, {.ctrl = true})));
    CHECK(marked.text(false, wb::Strings{}) == "Ctrl+S");
    CHECK(InputBinding{Key::S, {.primary = true}} == InputBinding{Key::S});
    CHECK_FALSE(plain == InputBinding{Key::S});
    CHECK_FALSE(InputBinding{Key::S} == InputBinding{.input = Key::S, .physical = true});
    // A place is a key's only.
    CHECK(InputBinding{MouseButton::Back} == InputBinding{.input = MouseButton::Back, .physical = true});
}

TEST_CASE("InputBinding: from a captured input") {
    using wb::CapturedInput;
    const CapturedInput z{.input = Key::Z, .mods = {.ctrl = true, .primary = true}, .position = Key::W};
    REQUIRE(InputBinding::from(z));
    CHECK(*InputBinding::from(z) == InputBinding{Key::Z, {.ctrl = true}});
    CHECK_FALSE(InputBinding::from(z)->mods.primary);
    CHECK(InputBinding::from(z, true) == InputBinding{.input = Key::W, .mods = {.ctrl = true}, .physical = true});
    // No Key: always by place.
    const CapturedInput accent{.input = Key::Unknown, .position = Key::Num2};
    for (const bool physical : {false, true})
        CHECK(InputBinding::from(accent, physical) == InputBinding{.input = Key::Num2, .physical = true});
    // No place: the key, as the place.
    CHECK(InputBinding::from({.input = Key::Z}, true) == InputBinding{.input = Key::Z, .physical = true});
    CHECK(InputBinding::from({.input = Key::Z}) == InputBinding{Key::Z});
    const auto side = InputBinding::from({.input = MouseButton::Back, .mods = {.shift = true}}, true);
    REQUIRE(side);
    CHECK(*side == InputBinding{MouseButton::Back, {.shift = true}});
    CHECK_FALSE(side->physical);
    CHECK(InputBinding::from({.input = WheelDirection::Left}) == InputBinding{WheelDirection::Left});
    // Nothing to bind.
    CHECK_FALSE(InputBinding::from({}));
    CHECK_FALSE(InputBinding::from({.input = Key::Unknown}));
    CHECK_FALSE(InputBinding::from({.input = Key::Unknown}, true));
    CHECK_FALSE(InputBinding::from({.input = wb::GamepadButton::A, .gamepadId = 1}));
    CHECK_FALSE(InputBinding::from({.input = wb::GamepadAxis::LeftTrigger, .gamepadId = 1}));
    CHECK_FALSE(InputBinding::from({.input = wb::StickDirection{wb::GamepadStick::Left, wb::NavDirection::Up}}));
}

TEST_CASE("InputBinding: the text shown") {
    const wb::Strings english;
    CHECK(InputBinding{Key::S, {.ctrl = true}}.text(false, english) == "Ctrl+S");
    CHECK(InputBinding{Key::S, {.super = true}}.text(true, english) == "\u2318S");
    CHECK(InputBinding{Key::KeypadAdd, {.ctrl = true}}.text(false, english) == "Ctrl+Keypad +");
    const std::pair<InputBinding, std::string_view> mice[] = {
        {{MouseButton::Primary}, "Left Click"},   {{MouseButton::Middle}, "Middle Click"},
        {{MouseButton::Secondary}, "Right Click"}, {{MouseButton::Back}, "Mouse Back"},
        {{MouseButton::Forward}, "Mouse Forward"}, {{WheelDirection::Up}, "Wheel Up"},
        {{WheelDirection::Down}, "Wheel Down"},   {{WheelDirection::Left}, "Wheel Left"},
        {{WheelDirection::Right}, "Wheel Right"},
    };
    for (const auto& [b, shown] : mice) {
        CHECK(b.text(false, english) == shown);
        CHECK(b.text(false, marked()) == "<" + std::string(shown) + ">");
    }
    CHECK(InputBinding{MouseButton::Secondary, {.shift = true}}.text(false, marked()) == "<Shift>+<Right Click>");
}

TEST_CASE("InputBinding: a place shows the printed key") {
    const wb::Strings english;
    const InputBinding w{.input = Key::W, .physical = true}, two{.input = Key::Num2, .physical = true};
    CHECK(w.text(false, english) == "W");  // no platform: a US keyboard
    Layout french;
    french.keys[Key::W] = Key::Z;
    CHECK(w.text(false, english, &french) == "Z");  // a platform with keyAt alone
    french.labels = {{Key::W, "Z"}, {Key::Num2, "\u00C9"}};
    CHECK(w.text(false, english, &french) == "Z");
    CHECK(two.text(false, english, &french) == "\u00C9");
    CHECK(InputBinding{.input = Key::Num2, .mods = {.ctrl = true}, .physical = true}.text(false, english, &french) ==
          "Ctrl+\u00C9");
    CHECK(InputBinding{.input = Key::Num3, .physical = true}.text(false, english, &french) == "3");
    // By name the layout says nothing.
    CHECK(InputBinding{Key::W}.text(false, english, &french) == "W");
    CHECK(InputBinding{.input = Key::Space, .physical = true}.text(false, marked(), &french) == "<Space>");
}

TEST_CASE("a prompt shows a key binding in every family") {
    Fixture f;
    auto& p = f.col.add<wb::ButtonPrompt>(InputBinding{MouseButton::Secondary});
    f.ctx.update(0);
    CHECK(p.accessibleName() == "Right Click");
    CHECK(p.shownFamily() == wb::InputFamily::KeyboardMouse);
    const float english = p.measure({400, 300}).w;
    CHECK(english > 0);
    f.ctx.setStrings(marked());
    f.ctx.update(0);
    CHECK(p.accessibleName() == "<Right Click>");
    CHECK(p.measure({400, 300}).w > english);
    // A binding and a key replace each other.
    p.setKey(wb::Shortcut{.key = Key::E});
    CHECK_FALSE(p.binding());
    CHECK(p.accessibleName() == "E");
    p.setBinding(InputBinding{Key::Q});
    CHECK_FALSE(p.key());
    CHECK(p.accessibleName() == "Q");
    p.setBinding(std::nullopt);
    CHECK(p.accessibleName().empty());
    auto& named = f.col.add<wb::ButtonPrompt>(InputBinding{Key::Q}, "Lean");
    CHECK(named.accessibleName() == "Lean");
}

TEST_CASE("a prompt asks the layout again when its binding is set again") {
    Fixture f;
    const InputBinding place{.input = Key::W, .physical = true};
    auto& p = f.col.add<wb::ButtonPrompt>(place);
    auto& b = f.col.add<wb::KeyBindingButton>(place);
    f.ctx.update(0);
    CHECK(p.accessibleName() == "W");
    f.platform.keys[Key::W] = Key::Z;
    f.platform.labels[Key::W] = "Z";
    p.setBinding(place);
    b.setBinding(place);
    f.ctx.update(0);
    CHECK(p.accessibleName() == "Z");
    CHECK(f.spoken(b) == "Z");
}

TEST_CASE("a prompt's theme icon is the printed key's, for a key alone") {
    Fixture f;
    auto theme = std::make_shared<wb::Theme>(f.ctx.theme());
    wb::NineSlice icon;
    icon.texture = wb::TextureId{77};
    icon.textureSize = {32, 32};
    for (const Key k : {Key::Z, Key::Num2, Key::LeftShift}) theme->setPromptIcon(k, icon);
    f.ctx.setTheme(theme);
    f.platform.keys[Key::W] = Key::Z;
    f.platform.labels = {{Key::W, "Z"}, {Key::Num2, "\u00C9"}};
    auto& p = f.col.add<wb::ButtonPrompt>(InputBinding{.input = Key::W, .physical = true});
    const auto icons = [&] {
        f.ctx.update(0);
        int n = 0;
        for (const wb::DrawCmd& c : f.ctx.paintWindow(f.win).commands)
            if (c.indexCount > 0 && c.texture == wb::TextureId{77}) ++n;
        return n;
    };
    CHECK(icons() == 1);
    CHECK(p.accessibleName() == "Z");
    p.setBinding(InputBinding{Key::Z});
    CHECK(icons() == 1);
    p.setBinding(InputBinding{Key::Z, {.ctrl = true}});
    CHECK(icons() == 0);  // the icon would hide Ctrl
    p.setBinding(InputBinding{Key::LeftShift, {.shift = true}});
    CHECK(icons() == 1);  // its own flag hides nothing
    p.setBinding(InputBinding{.input = Key::Num2, .physical = true});
    CHECK(icons() == 0);  // no 2 is printed there
    p.setBinding(InputBinding{MouseButton::Primary});
    CHECK(icons() == 0);
}

TEST_CASE("KeyBindingButton: the button captures, reports and leaves the binding") {
    ButtonFixture f;
    CHECK(f.b.typeName() == "KeyBindingButton");
    const wb::InputCaptureOptions& o = f.b.captureOptions();
    CHECK((o.keys && o.mouse && o.wheel && o.modifierKeys && o.combinations && o.escapeCancels && o.backCancels));
    f.start();
    CHECK(f.b.text() == "Press a key or button\u2026");
    CHECK(f.got.empty());
    f.ui.key(Key::S, {.ctrl = true});
    REQUIRE(f.got.size() == 1);
    CHECK(f.got[0] == InputBinding{Key::S, {.ctrl = true}});
    CHECK_FALSE(f.b.capturing());
    CHECK(f.b.text().empty());
    CHECK(f.b.binding() == InputBinding{Key::W});  // the app applies it
    f.b.setBinding(f.got[0]);
    CHECK(f.b.prompt().accessibleName() == "Ctrl+S");

    f.start();
    f.ui.key(Key::LeftShift);
    REQUIRE(f.got.size() == 2);
    CHECK(f.got[1] == InputBinding{Key::LeftShift});

    f.start();
    f.ui.wheel(f.b, {0, -1});
    REQUIRE(f.got.size() == 3);
    CHECK(f.got[2] == InputBinding{WheelDirection::Down});

    f.start();
    f.ui.key(Key::Escape);
    REQUIRE(f.got.size() == 4);
    CHECK_FALSE(f.got[3]);
    f.b.setBinding(std::nullopt);
    CHECK_FALSE(f.b.binding());
    CHECK(f.b.prompt().accessibleName().empty());
}

TEST_CASE("KeyBindingButton: a click starts it and the next one is taken") {
    ButtonFixture f;
    f.ui.click(f.b);
    CHECK(f.b.capturing());
    CHECK(f.got.empty());
    f.ui.wait(1);  // past a double click
    f.ui.click(f.b);
    REQUIRE(f.got.size() == 1);
    CHECK(f.got[0] == InputBinding{MouseButton::Primary});
    CHECK_FALSE(f.b.capturing());  // the click was not one on the button
}

TEST_CASE("KeyBindingButton: a pad's buttons are not taken, and its Back cancels") {
    ButtonFixture f;
    f.ui.connectPad(wb::GamepadType::Xbox);
    f.start();
    f.ui.pad(wb::GamepadButton::X);
    f.ui.padAxis(wb::GamepadAxis::RightTrigger, 1);
    f.ui.padAxis(wb::GamepadAxis::RightTrigger, 0);
    CHECK(f.got.empty());
    CHECK(f.b.capturing());
    CHECK(f.ctx.capturingInput());
    CHECK(f.b.text() == "Press a key or button\u2026");
    f.ui.pad(wb::GamepadButton::Back);
    REQUIRE(f.got.size() == 1);
    CHECK_FALSE(f.got[0]);
    CHECK_FALSE(f.b.capturing());
    // A key still works after a pad's button.
    f.start();
    f.ui.pad(wb::GamepadButton::A);
    f.ui.key(Key::E);
    REQUIRE(f.got.size() == 2);
    CHECK(f.got[1] == InputBinding{Key::E});
}

TEST_CASE("KeyBindingButton: a pad's button does not put off the timeout") {
    ButtonFixture f;
    wb::InputCaptureOptions o = f.b.captureOptions();
    o.timeoutSeconds = 2;
    f.b.setCaptureOptions(o);
    f.start();
    f.ui.wait(1.5);
    f.ui.pad(wb::GamepadButton::X);
    CHECK(f.b.capturing());
    f.ui.wait(0.6);
    REQUIRE(f.got.size() == 1);
    CHECK_FALSE(f.got[0]);
    CHECK_FALSE(f.b.capturing());
}

TEST_CASE("KeyBindingButton: a pad's input keeps a modifier that waits for its release") {
    ButtonFixture f;
    f.start();
    f.ui.send(down(Key::LeftShift, {.shift = true}));
    f.ui.pad(wb::GamepadButton::X);
    f.ui.padAxis(wb::GamepadAxis::LeftTrigger, 1);
    f.ui.padAxis(wb::GamepadAxis::LeftTrigger, 0);
    CHECK(f.got.empty());
    f.ui.send(up(Key::LeftShift));
    REQUIRE(f.got.size() == 1);
    CHECK(f.got[0] == InputBinding{Key::LeftShift});
}

TEST_CASE("KeyBindingButton: a pad's input keeps the double click that started it out") {
    for (const bool withPad : {false, true}) {
        CAPTURE(withPad);
        ButtonFixture f;
        // The window counts these (PointerEvent::clicks is 0).
        const auto click = [&] {
            PointerEvent e = mouse(PointerAction::Down, 0);
            e.pos = f.b.mapRectToWindow(f.b.bounds()).center();
            f.ui.send(e);
            e.action = PointerAction::Up;
            f.ui.send(e);
        };
        click();
        REQUIRE(f.b.capturing());
        if (withPad) f.ui.pad(wb::GamepadButton::X);
        click();  // at once: the second of a double click
        CHECK(f.got.empty());
        CHECK(f.b.capturing());
        f.ui.wait(1);
        click();
        REQUIRE(f.got.size() == 1);
        CHECK(f.got[0] == InputBinding{MouseButton::Primary});
    }
}

TEST_CASE("KeyBindingButton: a pad's input keeps out a modifier held as the focus came") {
    ButtonFixture f;
    f.start();
    f.ctx.keyboardFocusLost();
    f.ctx.keyboardFocusGained();
    f.ctx.queueEvent(f.win.id(), down(Key::LeftAlt, {.alt = true}));  // the platform's
    f.ctx.update(0);
    f.ui.pad(wb::GamepadButton::X);
    f.ui.send(up(Key::LeftAlt));
    CHECK(f.got.empty());
    CHECK(f.b.capturing());
    f.ui.key(Key::LeftAlt);
    REQUIRE(f.got.size() == 1);
    CHECK(f.got[0] == InputBinding{Key::LeftAlt});
}

TEST_CASE("KeyBindingButton: a pad's Back that does not cancel is ignored too") {
    ButtonFixture f;
    wb::InputCaptureOptions o = f.b.captureOptions();
    o.backCancels = false;
    o.triggers = false;
    f.b.setCaptureOptions(o);
    f.start();
    f.ui.pad(wb::GamepadButton::Back);
    f.ui.pad(wb::GamepadButton::RightTrigger);
    f.ui.padAxis(wb::GamepadAxis::RightTrigger, 1);
    CHECK(f.got.empty());
    CHECK(f.b.capturing());
}

// Both remapping buttons.
TEST_CASE("a stick moves the focus away during a capture, which goes on") {
    Fixture f;
    auto& keys = f.col.add<wb::KeyBindingButton>(InputBinding{Key::W});
    auto& pad = f.col.add<wb::BindingButton>(wb::GamepadButton::A);
    f.col.add<wb::Button>("Next");
    f.ctx.update(0);
    for (wb::Button* b : {static_cast<wb::Button*>(&keys), static_cast<wb::Button*>(&pad)}) {
        b->focus();
        f.ui.key(Key::Enter);
        REQUIRE(f.ctx.capturingInput());
        f.ui.padAxis(wb::GamepadAxis::LeftY, 1);
        CHECK_FALSE(b->hasFocus());
        CHECK(f.ctx.capturingInput());
        f.ui.padAxis(wb::GamepadAxis::LeftY, 0);
        f.ctx.cancelInputCapture();
    }
    // Taken or swallowed, it moves nothing, and binds no key.
    Results got;
    auto c = keys.captured.connect([&](const std::optional<InputBinding>& r) { got.push_back(r); });
    wb::InputCaptureOptions o = keys.captureOptions();
    o.sticks = true;
    o.triggers = false;
    keys.focus();
    f.ui.key(Key::Enter);
    keys.setCaptureOptions(o);  // for the next one
    f.ui.padAxis(wb::GamepadAxis::LeftY, 1);
    CHECK_FALSE(keys.hasFocus());
    f.ui.padAxis(wb::GamepadAxis::LeftY, 0);
    f.ctx.cancelInputCapture();
    REQUIRE(got.size() == 1);
    keys.focus();
    f.ui.key(Key::Enter);
    f.ui.padAxis(wb::GamepadAxis::LeftY, 1);
    f.ui.padAxis(wb::GamepadAxis::LeftY, 0);
    f.ui.padAxis(wb::GamepadAxis::RightTrigger, 1);
    f.ui.padAxis(wb::GamepadAxis::RightTrigger, 0);
    CHECK(keys.hasFocus());
    CHECK(keys.capturing());
    CHECK(got.size() == 1);
}

TEST_CASE("KeyBindingButton: right to left") {
    std::vector<std::pair<std::string, wb::Rect>> ink[2];  // what was drawn, in the button's own places
    wb::Rect prompts[2], boxes[2];
    for (const bool rtl : {false, true}) {
        ButtonFixture f;
        f.ctx.setLayoutDirection(rtl ? wb::LayoutDirection::RightToLeft : wb::LayoutDirection::LeftToRight);
        f.b.setBinding(InputBinding{Key::S, {.ctrl = true}});
        f.b.setStylePatch(wb::StylePatch{.padding = wb::Insets{20, 4, 6, 4}});
        f.ctx.update(0);
        boxes[rtl] = f.b.bounds();
        prompts[rtl] = f.b.prompt().bounds();
        CHECK(f.b.prompt().accessibleName() == "Ctrl+S");  // read the same way round
        const auto drawn = [&] {
            f.ctx.update(0);
            float lo = 1e9f, hi = -1e9f;
            const wb::DrawList& d = f.ctx.paintWindow(f.win);
            for (const wb::DrawCmd& c : d.commands)
                if (c.texture != wb::TextureId::Invalid)
                    for (std::uint32_t i = c.indexOffset; i < c.indexOffset + c.indexCount; ++i) {
                        const float x = d.vertices[d.indices[i]].pos.x;
                        lo = std::min(lo, x);
                        hi = std::max(hi, x);
                    }
            return wb::Rect{lo, 0, hi - lo, 0};
        };
        ink[rtl].emplace_back("prompt", drawn());
        f.start();
        CHECK_FALSE(f.b.prompt().visible());
        ink[rtl].emplace_back("capturing", drawn());
    }
    REQUIRE(boxes[0] == boxes[1]);
    const auto reflected = [&](wb::Rect r) { return 2 * boxes[0].x + boxes[0].w - r.x - r.w; };
    CHECK(prompts[0].x < boxes[0].center().x);
    CHECK(prompts[1].x == doctest::Approx(reflected(prompts[0])));
    for (std::size_t i = 0; i < ink[0].size(); ++i) {
        CAPTURE(ink[0][i].first);
        CHECK(ink[0][i].second.w > 0);
        CHECK(ink[1][i].second.w == doctest::Approx(ink[0][i].second.w));
        CHECK(ink[1][i].second.x == doctest::Approx(reflected(ink[0][i].second)).epsilon(0.02));
    }
}

TEST_CASE("KeyBindingButton: by place") {
    ButtonFixture f;
    f.platform.keys[Key::W] = Key::Z;
    f.platform.labels = {{Key::W, "Z"}, {Key::Num2, "\u00C9"}};
    f.b.setPhysical(true);
    CHECK(f.b.physical());
    f.start();
    f.ui.key(Key::Z, {}, Key::W);
    REQUIRE(f.got.size() == 1);
    const InputBinding place{.input = Key::W, .physical = true};
    CHECK(f.got[0] == place);
    f.b.setBinding(f.got[0]);
    f.ctx.update(0);
    CHECK(f.spoken(f.b) == "Z");
    // A key without a Key is bound by place also when that is off.
    f.b.setPhysical(false);
    f.start();
    f.ui.key(Key::Unknown, {}, Key::Num2);
    REQUIRE(f.got.size() == 2);
    REQUIRE(f.got[1]);
    CHECK(f.got[1]->save() == "@2");
    f.b.setBinding(f.got[1]);
    f.ctx.update(0);
    CHECK(f.spoken(f.b) == "\u00C9");
}

TEST_CASE("KeyBindingButton: destroying it while it captures") {
    ButtonFixture f;
    f.start();
    f.b.remove(wb::Transition::Immediate);
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.capturingInput());
    CHECK(f.got.empty());

    auto& other = f.ctx.createWindow({.size{100, 100}});
    auto& b = other.root().add<wb::KeyBindingButton>();
    int emitted = 0;
    auto c = b.captured.connect([&](const std::optional<InputBinding>&) { ++emitted; });
    f.ctx.update(0);
    b.focus();
    f.ctx.queueEvent(other.id(), KeyEvent{Key::Enter, true});
    f.ctx.update(0);
    REQUIRE(b.capturing());
    f.ctx.destroyWindow(other);
    CHECK_FALSE(f.ctx.capturingInput());
    CHECK(emitted == 0);
}

TEST_CASE("KeyBindingButton: its accessible name") {
    ButtonFixture f;
    f.b.setBinding(InputBinding{MouseButton::Secondary, {.ctrl = true}});
    f.ctx.update(0);
    CHECK(f.spoken(f.b) == "Ctrl+Right Click");
    f.ctx.setStrings(marked());
    f.ctx.update(0);
    CHECK(f.spoken(f.b) == "<Ctrl>+<Right Click>");
    f.start();
    f.ctx.update(0);
    CHECK(f.spoken(f.b) == "<Ctrl>+<Right Click>");
    CHECK(f.described(f.b) == "<Press a key or button\u2026>");
    f.ctx.setStrings(wb::Strings{});
    f.ctx.update(0);
    CHECK(f.b.text() == "Press a key or button\u2026");
    f.b.setCapturingText("Press it");
    CHECK(f.b.text() == "Press it");
    CHECK(f.b.capturingText() == "Press it");
    f.ui.key(Key::Escape);
    f.b.setLabel("Fire");
    f.ctx.update(0);
    CHECK(f.spoken(f.b) == "Fire");
}

TEST_CASE("KeyBindingButton: without a binding it says that none is set") {
    ButtonFixture f;
    const float bound = f.b.measure({400, 300}).w;
    f.b.setBinding(std::nullopt);
    f.ctx.update(0);
    CHECK(f.b.text() == "Not set");
    CHECK(f.b.measure({400, 300}).w > bound);  // and shows it
    CHECK(f.spoken(f.b) == "Not set");
    CHECK(f.described(f.b).empty());
    f.ctx.setStrings(marked());
    f.ctx.update(0);
    CHECK(f.b.text() == "<Not set>");
    CHECK(f.spoken(f.b) == "<Not set>");
    f.b.setBinding(InputBinding{});  // no key: nothing bound
    CHECK(f.b.text() == "<Not set>");
    f.b.setBinding(InputBinding{Key::S});
    f.ctx.update(0);
    CHECK(f.b.text().empty());
    CHECK(f.spoken(f.b) == "S");
    // Made without one, before it is in a window with other texts.
    auto& late = f.col.add<wb::KeyBindingButton>();
    f.ctx.update(0);
    CHECK(late.text() == "<Not set>");
    f.ctx.update(0);
    CHECK(f.spoken(late) == "<Not set>");
    // A capture ends with it again.
    late.focus();
    f.ui.key(Key::Enter);
    REQUIRE(late.capturing());
    CHECK(late.text() == "<Press a key or button\u2026>");
    f.ui.key(Key::Escape);
    CHECK(late.text() == "<Not set>");
}

TEST_CASE("KeyBindingButton: an app's text comes back after every end of a capture") {
    ButtonFixture f;
    f.b.setBinding(std::nullopt);
    f.b.setText("Choose");
    CHECK(f.b.text() == "Choose");
    f.start();
    CHECK(f.b.text() == "Press a key or button\u2026");
    f.ui.key(Key::Escape);
    CHECK(f.b.text() == "Choose");
    f.start();
    f.ui.key(Key::S);
    CHECK(f.b.text() == "Choose");
    f.b.setBinding(f.got.back());
    CHECK(f.b.text() == "Choose");
    f.b.setCaptureOptions({.keys = true, .timeoutSeconds = 1});
    f.start();
    f.ui.wait(2);
    REQUIRE_FALSE(f.b.capturing());
    CHECK(f.b.text() == "Choose");
    f.start();
    f.ctx.cancelInputCapture();
    f.ctx.update(0);
    REQUIRE_FALSE(f.b.capturing());
    CHECK(f.b.text() == "Choose");
    // One set while it captures is there at the end too.
    f.start();
    f.b.setText("Other");
    f.ui.key(Key::S);
    REQUIRE_FALSE(f.b.capturing());
    CHECK(f.b.text() == "Other");
    // In a handler of the capture as well.
    auto c = f.b.captured.connect([&](const std::optional<InputBinding>&) { f.b.setText("New"); });
    f.start();
    f.ui.key(Key::S);
    CHECK(f.b.text() == "New");
}

TEST_CASE("KeyBindingButton: named by the app, its description says the binding") {
    ButtonFixture f;
    wb::Label& label = f.col.add<wb::Label>("Forward");
    SUBCASE("setAccessibleName") { f.b.setAccessibleName("Forward"); }
    SUBCASE("setLabel") { f.b.setLabel("Forward"); }
    SUBCASE("setLabeledBy") { f.b.setLabeledBy(&label); }
    f.ctx.update(0);
    CHECK(f.spoken(f.b) == "Forward");
    CHECK(f.described(f.b) == "W");
    f.b.setBinding(InputBinding{Key::S, {.ctrl = true}});
    CHECK(f.described(f.b) == "Ctrl+S");
    f.start();
    CHECK(f.described(f.b) == "Press a key or button\u2026");
    CHECK(f.spoken(f.b) == "Forward");
    f.b.setCapturingText("Press it");
    CHECK(f.described(f.b) == "Press it");
    f.ui.key(Key::Escape);
    CHECK(f.described(f.b) == "Ctrl+S");
    f.b.setBinding(std::nullopt);
    CHECK(f.described(f.b) == "Not set");
    f.b.setText("Choose");  // what it shows then
    CHECK(f.described(f.b) == "Choose");
}

TEST_CASE("KeyBindingButton: the app's description follows the binding") {
    ButtonFixture f;
    f.b.setAccessibleDescription("Hold to run");
    CHECK(f.described(f.b) == "Hold to run");  // its name is the binding
    CHECK(f.spoken(f.b) == "W");
    f.b.setAccessibleName("Forward");
    CHECK(f.described(f.b) == "W. Hold to run");
    f.start();
    CHECK(f.described(f.b) == "Press a key or button\u2026 Hold to run");
    f.ui.key(Key::Escape);
    f.b.setBinding(std::nullopt);
    CHECK(f.described(f.b) == "Not set. Hold to run");
    f.b.setBinding(InputBinding{Key::S});
    // A copy of the binding isn't said twice.
    f.b.setAccessibleDescription("S");
    CHECK(f.described(f.b) == "S");
    f.b.setAccessibleDescription({});
    f.b.setTooltip(std::string("Runs"));
    CHECK(f.described(f.b) == "S. Runs");
    f.b.setInvalidReason("Jump has it");
    CHECK(f.described(f.b) == "S. Jump has it");
    f.b.setAccessibleDescription("Hold to run");
    CHECK(f.described(f.b) == "S. Hold to run");
}

TEST_CASE("KeyBindingButton: nothing is said twice when the app didn't name it") {
    ButtonFixture f;
    CHECK(f.spoken(f.b) == "W");
    CHECK(f.described(f.b).empty());
    f.start();
    CHECK(f.spoken(f.b) == "W");  // its name stays, and no reader says a new one
    CHECK(f.described(f.b) == "Press a key or button\u2026");
    f.ui.key(Key::Escape);
    CHECK(f.described(f.b).empty());
    f.b.setBinding(std::nullopt);
    CHECK(f.described(f.b).empty());
    // A label without a name names nothing.
    wb::Label& empty = f.col.add<wb::Label>("");
    f.b.setLabeledBy(&empty);
    f.b.setBinding(InputBinding{Key::S});
    CHECK(f.described(f.b).empty());
    CHECK(f.spoken(f.b) == "S");
}

TEST_CASE("rebinding buttons: the start and the end of a capture are announced once each") {
    ButtonFixture f;
    auto& pad = f.col.add<wb::BindingButton>(wb::GamepadButton::A);
    wb::Label& label = f.col.add<wb::Label>("Forward");
    bool isNamed = false;
    SUBCASE("not named") {}
    SUBCASE("setAccessibleName") {
        isNamed = true;
        f.b.setAccessibleName("Forward");
        pad.setAccessibleName("Jump");
    }
    SUBCASE("setLabel") {
        isNamed = true;
        f.b.setLabel("Forward");
        pad.setLabel("Jump");
    }
    SUBCASE("setLabeledBy") {
        isNamed = true;
        f.b.setLabeledBy(&label);
        pad.setLabeledBy(&label);
    }
    f.b.focus();
    f.ctx.update(0);
    using Said = std::vector<std::string>;
    const auto said = [&] {
        f.ctx.update(0);
        Said out;
        for (const auto& e : f.bridge.events)
            if (e.kind == wb::AccessEvent::Kind::Announcement) out.push_back(e.text);
        f.bridge.clear();
        return out;
    };
    (void)said();
    const std::string before = f.spoken(f.b);
    f.start();
    CHECK(said() == Said{"Press a key or button\u2026"});
    CHECK(f.spoken(f.b) == before);  // the announcement is all there is to hear
    f.ui.key(Key::Escape);  // cancelled: what is still bound
    CHECK(said() == Said{"W"});
    f.b.setCapturingText("Press it");
    const auto c = f.b.captured.connect([&](const std::optional<InputBinding>& b) {
        if (b) f.b.setBinding(b);
    });
    f.start();
    CHECK(said() == Said{"Press it"});
    f.ui.key(Key::S);
    CHECK(said() == Said{"S"});
    CHECK(f.spoken(f.b) == (isNamed ? "Forward" : "S"));
    // A change of the binding that no capture made is the app's own matter.
    f.b.setBinding(InputBinding{Key::D});
    CHECK(said().empty());
    f.b.setBinding(std::nullopt);
    f.start();
    (void)said();
    f.ui.key(Key::Escape);
    CHECK(said() == Said{"Not set"});

    const std::string a = pad.prompt().accessibleName();
    pad.focus();
    f.ui.key(Key::Enter);
    REQUIRE(pad.capturing());
    CHECK(said() == Said{"Press a button\u2026"});
    f.ui.key(Key::Escape);
    REQUIRE_FALSE(pad.capturing());
    CHECK(said() == Said{a});
}

TEST_CASE("rebinding buttons: an announcement of the app's own stands for the button's at the end") {
    ButtonFixture f;
    f.b.setAccessibleName("Forward");
    const auto c = f.b.captured.connect([&](const std::optional<InputBinding>& b) {
        if (!b) return;
        f.b.setBinding(b);
        f.ctx.announce("Forward: S. Back has no key now.");
    });
    f.start();
    f.ctx.update(0);
    f.bridge.clear();
    f.ui.key(Key::S);
    f.ctx.update(0);
    using Kind = wb::AccessEvent::Kind;
    REQUIRE(f.bridge.count(Kind::Announcement) == 1);
    CHECK(f.bridge.last(Kind::Announcement)->text == "Forward: S. Back has no key now.");
    f.start();
    f.ctx.update(0);
    f.bridge.clear();
    f.ui.key(Key::Escape);  // nothing of the app's this time
    f.ctx.update(0);
    REQUIRE(f.bridge.count(Kind::Announcement) == 1);
    CHECK(f.bridge.last(Kind::Announcement)->text == "S");
}

TEST_CASE("rebinding buttons: a capture that another one ends is said before the new one") {
    ButtonFixture f;
    auto& other = f.col.add<wb::KeyBindingButton>(InputBinding{Key::S});
    other.setCapturingText("The other");
    f.ctx.update(0);
    f.start();
    f.ctx.update(0);
    f.bridge.clear();
    REQUIRE(f.ctx.requestAccessibilityAction({other.serial(), 0}, wb::AccessAction::Activate));
    f.ctx.update(0);
    REQUIRE(other.capturing());
    REQUIRE_FALSE(f.b.capturing());
    std::vector<std::string> said;
    for (const auto& e : f.bridge.events)
        if (e.kind == wb::AccessEvent::Kind::Announcement) said.push_back(e.text);
    CHECK(said == std::vector<std::string>{"W", "The other"});
}

namespace {

// The announcements of a capture that gets an input (S, or a pad's X) and whose handler runs `then`,
// with the button, the row around it, and a window of their own. The handler sets no binding.
template <class B, class Binding>
std::vector<std::string> saidAtEnd(Binding binding, const std::function<void(Fixture&, B&, wb::Row&, wb::Window&)>& then) {
    Fixture f;
    wb::Window& own = f.ctx.createWindow({.size{300, 200}});
    wb::Row& row = own.root().add<wb::Row>();
    B& b = row.add<B>(binding);
    int emitted = 0;
    b.captured.connect([&](const auto& got) {
        ++emitted;
        if constexpr (std::is_same_v<B, wb::KeyBindingButton>) CHECK(got.has_value());
        else CHECK(got.button().has_value());
        then(f, b, row, own);
    });
    f.ctx.update(0);
    REQUIRE(f.ctx.requestAccessibilityAction({b.serial(), 0}, wb::AccessAction::Activate));
    f.ctx.update(0);
    REQUIRE(b.capturing());
    f.bridge.clear();
    if constexpr (std::is_same_v<B, wb::KeyBindingButton>) f.ui.key(Key::S);
    else f.ui.pad(wb::GamepadButton::X);
    f.ctx.update(0);
    CHECK(emitted == 1);
    std::vector<std::string> out;
    for (const auto& e : f.bridge.events)
        if (e.kind == wb::AccessEvent::Kind::Announcement) out.push_back(e.text);
    return out;
}

template <class B, class Binding>
void checkRemovedSaysNothing(Binding binding, const std::string& old) {
    using Said = std::vector<std::string>;
    const auto said = [&](const std::function<void(Fixture&, B&, wb::Row&, wb::Window&)>& then) {
        return saidAtEnd<B>(binding, then);
    };
    // Kept, and the input not taken: what is still bound.
    CHECK(said([](Fixture&, B&, wb::Row&, wb::Window&) {}) == Said{old});
    CHECK(said([](Fixture&, B& b, wb::Row&, wb::Window&) { b.remove(); }) == Said{});
    CHECK(said([](Fixture&, B& b, wb::Row&, wb::Window&) { b.remove(wb::Transition::Immediate); }) == Said{});
    CHECK(said([](Fixture&, B&, wb::Row& row, wb::Window&) { row.remove(); }) == Said{});
    CHECK(said([](Fixture& f, B&, wb::Row&, wb::Window& own) { f.ctx.destroyWindow(own); }) == Said{});
    // The app says itself what came of it, with the rows built again.
    CHECK(said([](Fixture& f, B&, wb::Row& row, wb::Window& own) {
              row.remove();
              own.root().add<wb::Row>().add<B>(std::nullopt);
              f.ctx.announce("Taken");
          }) == Said{"Taken"});
}

}  // namespace

TEST_CASE("rebinding buttons: a button that its handler removes says nothing") {
    SUBCASE("KeyBindingButton") {
        checkRemovedSaysNothing<wb::KeyBindingButton>(std::optional{InputBinding{Key::W}}, "W");
    }
    SUBCASE("BindingButton") {
        checkRemovedSaysNothing<wb::BindingButton>(std::optional{wb::GamepadButton::A}, "A");
    }
}

TEST_CASE("rebinding buttons: one that goes as its capture starts says nothing") {
    ButtonFixture f;
    wb::KeyBindingButton* other = &f.col.add<wb::KeyBindingButton>(InputBinding{Key::S});
    const auto c = f.b.captured.connect([&](const std::optional<InputBinding>&) { other->remove(); });
    f.ctx.update(0);
    f.start();
    f.ctx.update(0);
    f.bridge.clear();
    REQUIRE(f.ctx.requestAccessibilityAction({other->serial(), 0}, wb::AccessAction::Activate));
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(f.bridge.count(wb::AccessEvent::Kind::Announcement) == 1);
    CHECK(f.bridge.last(wb::AccessEvent::Kind::Announcement)->text == "W");  // the one that stays
}

TEST_CASE("rebinding buttons: a text beside the prompt is said too") {
    ButtonFixture f;
    f.b.setText("Fire");
    CHECK(f.spoken(f.b) == "Fire. W");
    CHECK(f.described(f.b).empty());
    f.start();
    CHECK(f.spoken(f.b) == "Fire. W");
    f.ui.key(Key::Escape);
    f.b.setText("Fire:");
    CHECK(f.spoken(f.b) == "Fire: W");
    f.b.setText("W");  // what the prompt shows
    CHECK(f.spoken(f.b) == "W");
    f.b.setText("Fire");
    SUBCASE("named otherwise") {
        f.b.setAccessibleName("Weapon");
        CHECK(f.spoken(f.b) == "Weapon");
        CHECK(f.described(f.b) == "Fire. W");
    }
    // The name says the text already.
    SUBCASE("setAccessibleName") {
        f.b.setAccessibleName("Fire");
        CHECK(f.described(f.b) == "W");
    }
    SUBCASE("setLabel") {
        f.b.setLabel("Fire");
        CHECK(f.described(f.b) == "W");
    }
    SUBCASE("setLabeledBy") {
        f.b.setLabeledBy(&f.col.add<wb::Label>("Fire"));
        CHECK(f.described(f.b) == "W");
    }
}

TEST_CASE("rebinding buttons: a text that ends in punctuation gets no full stop") {
    ButtonFixture f;
    f.b.setAccessibleName("Forward");
    f.b.setAccessibleDescription("Hold");
    f.start();
    for (const char* text : {"Ready?", "Ready!", "Ready.", "Ready:", "Ready\u2026", "\u062C\u0627\u0647\u0632\u061F",
                             "\u6E96\u5099\u3002", "\u6E96\u5099\uFF1F", "\u6E96\u5099\uFF01", "\u0924\u0948\u092F\u093E\u0930\u0964"}) {
        f.b.setCapturingText(text);
        CHECK(f.described(f.b) == std::string(text) + " Hold");
    }
    for (const char* text : {"Ready", "Ready)", "\u6E96\u5099"}) {
        f.b.setCapturingText(text);
        CHECK(f.described(f.b) == std::string(text) + ". Hold");
    }
}

TEST_CASE("BindingButton: what it says named by the app, unbound and capturing") {
    Fixture f;
    auto& b = f.col.add<wb::BindingButton>(wb::GamepadButton::A);
    f.ctx.update(0);
    const std::string a = b.prompt().accessibleName();
    REQUIRE_FALSE(a.empty());
    CHECK(f.spoken(b) == a);
    CHECK(f.described(b).empty());
    b.setLabel("Jump");
    CHECK(f.described(b) == a);
    CHECK(f.spoken(b) == "Jump");
    b.setAccessibleDescription("Hold to fly");
    CHECK(f.described(b) == a + ". Hold to fly");
    b.setBinding(std::nullopt);
    CHECK(b.text() == "Not set");
    CHECK(f.described(b) == "Not set. Hold to fly");
    b.setAccessibleDescription({});
    f.ctx.setStrings(marked());
    f.ctx.update(0);
    CHECK(f.described(b) == "<Not set>");
    f.bridge.clear();
    b.focus();
    f.ui.key(Key::Enter);
    REQUIRE(b.capturing());
    CHECK(f.described(b) == "<Press a button\u2026>");
    CHECK(f.bridge.count(wb::AccessEvent::Kind::Announcement) == 1);
    f.ui.key(Key::Escape);
    REQUIRE_FALSE(b.capturing());
    CHECK(b.text() == "<Not set>");
    b.setText("Choose");
    f.ui.key(Key::Enter);
    f.ui.key(Key::Escape);
    CHECK(b.text() == "Choose");
}

TEST_CASE("TestDriver: a key has the place of a US keyboard") {
    Fixture f;
    struct Probe : wb::Widget {
        std::vector<KeyEvent> seen;
        bool focusable() const override { return true; }
        WB_TEST_NOINLINE bool handleEvent(const wb::Event& e) override {
            if (const auto* k = std::get_if<KeyEvent>(&e)) seen.push_back(*k);
            return true;
        }
    };
    auto& p = f.col.add<Probe>();
    f.ctx.update(0);
    p.focus();
    f.ui.key(Key::W);
    f.ui.key(Key::Z, {}, Key::W);
    f.ui.shortcut("Ctrl+S");
    f.ui.send(KeyEvent{Key::Q, true});
    f.ui.send(KeyEvent{Key::Q, false, false, {}, Key::A});
    std::vector<std::pair<Key, Key>> got;
    for (const KeyEvent& k : p.seen) got.emplace_back(k.key, k.position);
    const std::vector<std::pair<Key, Key>> want = {{Key::W, Key::W}, {Key::W, Key::W}, {Key::Z, Key::W},
                                                   {Key::Z, Key::W}, {Key::S, Key::S}, {Key::S, Key::S},
                                                   {Key::Q, Key::Q}, {Key::Q, Key::A}};
    CHECK(got == want);
}
