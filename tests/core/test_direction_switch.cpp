// Every scenario of the mirror test (test_mirror.cpp) again: at other scales and at an odd width, one
// direction inside a window of the other, and with the direction changed while it runs.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "mirror_stage.hpp"
#include "widgetbox/dialog.hpp"

namespace {

using wb::test::mirror::Otherwise;
using wb::test::mirror::Drawing;
using wb::test::mirror::Setup;
using wb::test::mirror::Stage;
constexpr wb::LayoutDirection kLtr = wb::LayoutDirection::LeftToRight, kRtl = wb::LayoutDirection::RightToLeft;

// Where a text is more than one pixel off at another scale. The painter puts the start of a text, and each
// glyph in it, on whole pixels, rounding a half up in both directions: a text that begins at half a pixel in
// both is one pixel off as a whole, and its glyphs' own rounding adds to that.
struct Wider {
    std::string_view scenario, text;
    float pixels;
    int used = 0;
};

const Otherwise kOtherwise[] = {
    {"popups on each side, at a point and as tooltips", "at a point", 296, "it was opened at that point of the window"},
    {"a dock, its frames, a drag over it and a maximised panel", "a frame", 180, "a frame stays where the user has it"},
    {"a dock, its frames, a drag over it and a maximised panel", "a drag", 180, "a frame stays where the user has it"},
    {"a dock, its frames, a drag over it and a maximised panel", "over the frame", Otherwise::kApart,
     "a frame stays where the user has it, and the pointer is over it in one of the two only"},
    {"a dock, its frames, a drag over it and a maximised panel", "dropped", 180, "a frame stays where the user has it"},
    {"a dock, its frames, a drag over it and a maximised panel", "maximised", 180, "a frame stays where the user has it"},
    {"a dialog, its buttons, a move and a resize", "resized", 80, "a dialog stays where the user has it"},
    {"a splitter", "dragging", Otherwise::kStill, "a held handle goes by as far as the pointer does"},
    {"screens over one another, with their focus", "on its way", Otherwise::kRests, "a change of direction ends a slide"},
};

// How often the direction changes amid the random input in one state of a scenario.
constexpr int kTurns = 20;

// The typeName() of every widget that shows in a window of the stage: visible, with something of it inside.
void addShown(const Stage& s, std::set<std::string>& types) {
    for (wb::Window* w : s.ctx.windows()) {
        const std::function<void(const wb::Widget&)> walk = [&](const wb::Widget& x) {
            if (!x.visible()) return;
            const wb::Rect b = x.bounds();
            if (b.w > 0 && b.h > 0 && b.x < w->layoutSize().w && b.x + b.w > 0 && b.y < w->layoutSize().h && b.y + b.h > 0)
                types.insert(std::string(x.typeName()));
            for (const auto& c : x.children()) walk(*c);
        };
        walk(w->root());
        walk(w->overlay());
    }
}

// Looks whether a change of the direction there and back, and a layout of the whole tree, leave the picture as
// it is. Then changes it `turns` times amid random input, lets go of everything and looks again. `shown` gets the
// types that showed at a change.
void playAbout(Stage& s, unsigned seed, int turns, std::vector<std::string>& faults, std::set<std::string>& shown) {
    const auto turn = [&] {
        addShown(s, shown);
        s.ctx.setLayoutDirection(s.ctx.layoutDirection() == kRtl ? kLtr : kRtl);
    };
    const auto lookAgain = [&](const std::string& when) {
        const auto compare = [&](const std::vector<Drawing>& want, std::string_view how) {
            const std::vector<Drawing> got = s.drawings();
            if (want.size() != got.size()) return faults.push_back(when + ", " + std::string(how) + ": other windows");
            for (std::size_t w = 0; w < want.size(); ++w)
                if (const std::string d = wb::test::mirror::difference(want[w], got[w]); !d.empty())
                    return faults.push_back(when + ", " + std::string(how) + ": " + d);
        };
        for (int i = 0; i < 2; ++i) {
            const std::vector<Drawing> before = s.drawings();
            turn();
            s.frame();
            const std::vector<Drawing> turned = s.drawings();
            // An empty picture, or one without sides, would be the same whatever went wrong.
            const bool alike = std::ranges::equal(before, turned, [](const Drawing& a, const Drawing& b) {
                return wb::test::mirror::difference(a, b).empty();
            });
            if (alike) faults.push_back(when + " it looks the same in both directions");
            s.ctx.setTheme(std::make_shared<wb::Theme>(s.ctx.theme()));
            s.frame();  // no time passes, so a caret keeps its phase
            compare(turned, "laid out afresh");
            turn();
            s.frame();
            compare(before, "after a change and back");
            turn();
            s.frame();
        }
    };
    // Before any input, which closes the popups, menus and lists before long.
    for (int i = 0; i < 2; ++i) {
        turn();
        s.frame();
        s.drawings();
    }
    // The pointer is over something else after a change, and what it is over looks different.
    const auto leave = [&s](std::initializer_list<wb::PointerAction> actions) {
        for (const wb::PointerType type : {wb::PointerType::Mouse, wb::PointerType::Touch})
            for (wb::Window* w : s.ctx.windows())
                for (const wb::PointerAction a : actions)
                    s.ctx.queueEvent(w->id(), wb::PointerEvent{a, type, a == wb::PointerAction::Leave ? wb::Vec2{-50, -50} : wb::Vec2{}, 0, 1, 1});
        s.frame();
        for (int i = 0; i < 4; ++i) s.frame(2);
    };
    leave({wb::PointerAction::Leave});
    lookAgain("at first");
    if (turns == 0) return;
    std::mt19937 rng(seed);
    const auto upTo = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
    const auto window = [&]() -> wb::Window& { return *s.ctx.windows()[upTo(static_cast<unsigned>(s.ctx.windows().size()))]; };
    const auto somewhere = [&](const wb::Window& w) {
        const auto along = [&](float length) { return static_cast<float>(upTo(static_cast<unsigned>(length) + 20)) - 10; };
        const float x = along(w.layoutSize().w);
        return wb::Vec2{x, along(w.layoutSize().h)};
    };
    using wb::Key;
    constexpr Key kKeys[] = {Key::Left, Key::Right, Key::Left, Key::Right, Key::Up, Key::Down, Key::Home, Key::End,
                             Key::PageDown, Key::PageUp, Key::Tab, Key::Enter, Key::Space, Key::Escape, Key::F2, Key::F10};
    constexpr wb::GamepadButton kButtons[] = {wb::GamepadButton::DPadLeft, wb::GamepadButton::DPadRight,
                                              wb::GamepadButton::DPadDown, wb::GamepadButton::RightShoulder};
    const auto pointer = [&](wb::PointerAction a, wb::PointerType type) {
        wb::Window& w = window();
        s.ctx.queueEvent(w.id(), wb::PointerEvent{a, type, somewhere(w), 0, 1, 1});
    };
    // Most inputs in a dialog close it before long, and a closed one shows nothing.
    const auto reopen = [&s] {
        for (const auto& c : s.win.overlay().children())
            if (auto* d = dynamic_cast<wb::Dialog*>(c.get()); d && !d->isOpen()) d->open();
    };
    for (int done = 0; done < turns;) {
        reopen();
        const auto type = upTo(4) == 0 ? wb::PointerType::Touch : wb::PointerType::Mouse;
        const wb::Modifiers m{.shift = upTo(4) == 0, .ctrl = false, .alt = upTo(8) == 0};
        switch (upTo(9)) {
            case 0: pointer(wb::PointerAction::Down, type); break;
            case 1: pointer(wb::PointerAction::Up, type); break;
            case 2:
            case 3: pointer(wb::PointerAction::Move, type); break;
            case 4: {
                wb::Window& w = window();
                s.ctx.queueEvent(w.id(), wb::ScrollEvent{somewhere(w), {static_cast<float>(upTo(5)) - 2, static_cast<float>(upTo(5)) - 2}});
                break;
            }
            case 5: {
                const Key k = kKeys[upTo(static_cast<unsigned>(std::size(kKeys)))];
                const wb::WindowId id = window().id();
                s.ctx.queueEvent(id, wb::KeyEvent{k, true, false, m});
                s.ctx.queueEvent(id, wb::KeyEvent{k, false, false, m});
                break;
            }
            case 6: s.pad(kButtons[upTo(static_cast<unsigned>(std::size(kButtons)))]); break;
            case 7: s.ctx.queueEvent(window().id(), wb::TextInputEvent{upTo(2) == 0 ? "a" : "\xD7\x90"}); break;
            default:
                turn();
                ++done;
        }
        // Now and then two inputs come in one frame, or a change of direction with an input.
        if (upTo(4) != 0) s.frame(upTo(3) == 0 ? 0.05 : 0);
        if (upTo(6) == 0) s.drawings();
    }
    leave({wb::PointerAction::Cancel, wb::PointerAction::Leave});
    reopen();
    for (int i = 0; i < 4; ++i) s.frame(2);
    lookAgain("at the end");
}

}  // namespace

TEST_CASE("every widget again, at other scales") {
    Wider wider[] = {{"the file dialog, its places, columns and names", "the text \"Save\"", 1.5f},
                     {"toasts, their actions and their places", "the text \"one two three", 1.5f}};
    for (const Setup at : {Setup{.scale = 1.25f}, Setup{.width = 641}, Setup{.width = 641, .scale = 1.5f}}) {
        Setup setup = at;
        setup.tolerance = 1 / at.scale + 0.02f;
        for (const auto& s : wb::test::mirror::scenarios()) {
            const auto w = std::ranges::find(wider, s.name, &Wider::scenario);
            bool texts = false;
            for (const std::string& f : wb::test::mirror::judge(s, setup)) {
                if (w != std::end(wider) && f.contains(w->text)) texts = true;
                else FAIL_CHECK(s.name << ", width " << at.width << ", scale " << at.scale << ", " << f);
            }
            if (!texts) continue;
            ++w->used;
            Setup more = at;
            more.tolerance = w->pixels / at.scale + 0.02f;
            for (const std::string& f : wb::test::mirror::judge(s, more))
                FAIL_CHECK(s.name << ", width " << at.width << ", scale " << at.scale << ", " << f);
        }
    }
    for (const Wider& w : wider) CHECK_MESSAGE(w.used > 0, w.scenario << " needs no wider tolerance: take it out");
}

TEST_CASE("every widget, one direction inside the other") {
    for (const auto& s : wb::test::mirror::scenarios())
        for (const std::string& f : wb::test::mirror::nestedFaults(s.play)) FAIL_CHECK(s.name << ", " << f);
}

TEST_CASE("switching live") {
    std::array<int, std::size(kOtherwise)> used{};
    for (const auto& s : wb::test::mirror::scenarios())
        for (const std::string& f : wb::test::mirror::switchFaults(s.name, s.play, kOtherwise, used))
            FAIL_CHECK(s.name << ", " << f);
    for (std::size_t i = 0; i < used.size(); ++i)
        CHECK_MESSAGE(used[i] > 0, kOtherwise[i].scenario << ", \"" << kOtherwise[i].check << "\" is not otherwise: take it out");
}

TEST_CASE("switching live amid random input") {
    std::set<std::string> everywhere;
    for (const auto& s : wb::test::mirror::scenarios()) {
        const Setup setup;
        const std::size_t checks = wb::test::mirror::playOnce(s.play, setup, nullptr, {}).checks;
        REQUIRE_MESSAGE(checks > 0, s.name << " has no check()");
        std::set<std::string> shown;
        const auto at = [&](std::size_t check, unsigned seed, int turns) {
            std::vector<std::string> faults;
            const auto random = [&](Stage& stage) { playAbout(stage, seed, turns, faults, shown); };
            const wb::test::mirror::Play play =
                wb::test::mirror::playOnce(s.play, setup, nullptr, {.randomAt = check, .random = random});
            if (!play.ranRandom) FAIL_CHECK(s.name << ", check " << check << ": the random input never ran");
            for (const std::string& f : faults) FAIL_CHECK(s.name << ", check " << check << ", " << f);
        };
        // Half of the changes in the middle of the scenario, half at its end.
        at(checks / 2, static_cast<unsigned>(checks / 2) + 1, kTurns);
        at(checks - 1, static_cast<unsigned>(checks - 1) + 101, kTurns);
        // And what the scenario is about shows at a change, in one of its other states if need be.
        const auto missing = [&] {
            return std::ranges::find_if(s.covers, [&](std::string_view t) { return !shown.contains(std::string(t)); });
        };
        for (std::size_t c = 0; c < checks && missing() != s.covers.end(); ++c) at(c, 0, 0);
        if (missing() != s.covers.end()) FAIL_CHECK(s.name << ": no " << *missing() << " shows at a change of direction");
        everywhere.merge(shown);
    }
    // What opens over the others, too.
    for (const char* type : {"Popup", "Menu", "Tooltip", "ComboList", "DropdownItem", "Calendar", "Dialog", "Toast", "PropertyRow"})
        CHECK_MESSAGE(everywhere.contains(type), type << " shows at no change of direction");
}

TEST_CASE("switching live tells of random input that never ran, and of an exception that nobody needs") {
    using namespace wb::test::mirror;
    const auto scenario = [](Stage& s) {
        auto& box = s.col.add<wb::Row>().add<wb::Panel>();
        box.setStylePatch(wb::StylePatch{.background = wb::Color{200, 0, 0, 255}});
        box.layout().preferred = wb::Size{60, 20};
        s.same("no check", "1");
        s.check("first");
        s.probe("places", {{10, 10}, {300, 10}}, [] { return std::string("1"); });
        s.check("second");
        s.same("nor this", "2");
    };
    CHECK(playOnce(scenario, {}, nullptr, {}).checks == 2);
    CHECK(playOnce(scenario, {}, nullptr, {}).steps.size() > 2);
    for (const std::size_t at : {0, 1, 2, 3}) {
        int ran = 0;
        const Play p = playOnce(scenario, {}, nullptr, {.randomAt = at, .random = [&ran](Stage&) { ++ran; }});
        CHECK(p.ranRandom == (at < 2));
        CHECK(ran == (at < 2 ? 1 : 0));
    }
    // Each kind, on a check() that needs none and on a name that no check() has.
    for (const float kind : {Otherwise::kRests, Otherwise::kStill, Otherwise::kApart, 30.f})
        for (const std::string_view check : {"first", "nowhere"}) {
            const Otherwise needless[] = {{"scenario", check, kind, "none"}};
            std::array<int, 1> used{};
            CHECK(switchFaults("scenario", scenario, needless, used).empty());
            CHECK(used[0] == 0);
        }
    // Without a check() nothing would be compared.
    const auto none = [](Stage& s) { s.same("only this", "1"); };
    CHECK(switchFaults("none", none).size() == 1);
    CHECK_FALSE(nestedFaults(none).empty());
}
