// NumberField (typing, keys, scrubbing, touch, mixed values, sessions) and DragLabel.
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The field's padding is {8, 6, 8, 6}, so a field at the window's top-left with no prefix
// measures 64 + 16 = 80 by 28.8 and its text box is {8, 6, 64, 16.8}.

namespace {

using wb::Key;
using wb::PointerAction;
using wb::PointerType;

constexpr double kTwo53 = 9007199254740992.0;

// A container that records the keys bubbling to it and consumes none.
struct KeySink : wb::Column {
    std::vector<Key> keys;
    bool handleEvent(const wb::Event& e) override {
        if (auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down) keys.push_back(k->key);
        return false;
    }
};

// What a field's session signals emitted.
struct Rec {
    int begun = 0;
    std::vector<double> values;
    std::vector<bool> ended;
    void attach(wb::NumberField& nf) {
        nf.onEditBegun([this] { ++begun; })
            .onValueChanged([this](double v) { values.push_back(v); })
            .onEditEnded([this](bool c) { ended.push_back(c); });
    }
};

// A NumberField above a DragLabel and a Button, in a key-recording Column at the window's top-left.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    KeySink& col = win.root().add<KeySink>();
    wb::NumberField& nf = col.add<wb::NumberField>();
    wb::DragLabel& label = col.add<wb::DragLabel>("X", &nf);
    wb::Button& other = col.add<wb::Button>("other");
    Rec rec;

    Fixture() {
        ctx.setPlatform(&platform);
        nf.layout().crossAlign = wb::Align::Start;
        label.layout().crossAlign = wb::Align::Start;
        other.layout().crossAlign = wb::Align::Start;
        rec.attach(nf);
        ctx.update(0);
    }
    wb::Vec2 at(float dx = 0) const { return {nf.bounds().x + 20 + dx, nf.bounds().center().y}; }
    wb::Vec2 labelAt(float dx = 0) const { return {label.bounds().center().x + dx, label.bounds().center().y}; }

    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p, wb::Modifiers m = {}, PointerType t = PointerType::Mouse,
             std::uint64_t id = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, id, 0, m});
        ctx.update(0);
    }
    void click(wb::Vec2 p) {
        ptr(PointerAction::Down, p);
        ptr(PointerAction::Up, p);
        ctx.update(1);  // past the double-click interval
    }
};

// Solid axis-aligned rects of colour c in the draw list (Painter::fillRect's two triangles).
std::vector<wb::Rect> solidRects(const wb::DrawList& dl, wb::Color col) {
    std::vector<wb::Rect> out;
    const std::uint32_t packed = col.packABGR();
    for (const auto& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Solid) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 5 < cmd.indexOffset + cmd.indexCount; i += 3) {
            const auto& a = dl.vertices[dl.indices[i]];
            const auto& b = dl.vertices[dl.indices[i + 1]];
            const auto& c = dl.vertices[dl.indices[i + 2]];
            if (a.color != packed || b.color != packed || c.color != packed) continue;
            if (a.pos.y != b.pos.y || b.pos.x != c.pos.x || !(b.pos.x > a.pos.x) || !(c.pos.y > b.pos.y))
                continue;
            out.push_back({a.pos.x, a.pos.y, b.pos.x - a.pos.x, c.pos.y - b.pos.y});
        }
    }
    return out;
}

}  // namespace

TEST_CASE("a NumberField measures 64 wide plus its prefix and padding") {
    Fixture f;
    CHECK(f.nf.bounds().w == doctest::Approx(80));
    CHECK(f.nf.bounds().h == doctest::Approx(16.8 + 12));
    CHECK(f.nf.typeName() == "NumberField");
    CHECK(f.nf.role() == wb::Role::TextField);
    CHECK(f.nf.text() == "0");
    CHECK(f.nf.decimals() == 3);
    CHECK(std::isinf(f.nf.minimum()));
    CHECK(f.nf.minimum() < 0);
    CHECK(std::isinf(f.nf.maximum()));
    f.nf.setPrefix("X");
    f.ctx.update(0);
    // The prefix (8.4) and the prefix part's right padding (6) are reserved.
    CHECK(f.nf.bounds().w == doctest::Approx(80 + 8.4 + 6));
    CHECK(f.nf.prefix() == "X");
    CHECK(f.nf.textInputArea()->rect.x == doctest::Approx(8 + 8.4 + 6));
    CHECK(f.nf.textInputArea()->rect.w == doctest::Approx(64));
    CHECK(f.label.typeName() == "DragLabel");
    CHECK(f.label.target() == &f.nf);
}

TEST_CASE("a NumberField keeps room for its suffix at the end") {
    Fixture f;
    CHECK(f.nf.suffix().empty());
    CHECK(&f.nf.setSuffix("px") == &f.nf);
    CHECK(f.nf.suffix() == "px");
    f.ctx.update(0);
    // The suffix (2 * 8.4) and the suffix part's left padding (6) are reserved.
    CHECK(f.nf.bounds().w == doctest::Approx(80 + 16.8 + 6));
    CHECK(f.nf.bounds().h == doctest::Approx(16.8 + 12));
    CHECK(f.nf.textInputArea()->rect.x == doctest::Approx(8));
    CHECK(f.nf.textInputArea()->rect.w == doctest::Approx(64));
    f.nf.setPrefix("X");
    f.ctx.update(0);
    CHECK(f.nf.bounds().w == doctest::Approx(80 + 8.4 + 6 + 16.8 + 6));
    CHECK(f.nf.textInputArea()->rect.x == doctest::Approx(8 + 8.4 + 6));
    CHECK(f.nf.textInputArea()->rect.w == doctest::Approx(64));
    f.nf.setPrefix("").setSuffix("");
    f.ctx.update(0);
    CHECK(f.nf.bounds().w == doctest::Approx(80));
}

TEST_CASE("a NumberField's suffix is no part of its text") {
    Fixture f;
    f.ctx.setAppleModifiers(false);  // Ctrl is Primary
    f.nf.setValue(5).setSuffix("percent");
    f.ctx.update(0);
    CHECK(f.nf.text() == "5");
    CHECK(f.nf.value() == 5);
    f.click(f.at());
    REQUIRE(f.nf.hasFocus());
    f.key(Key::A, {.ctrl = true});
    CHECK(f.nf.selectedText() == "5");
    f.key(Key::C, {.ctrl = true});
    CHECK(f.platform.clipboard == "5");
    // Its own word typed over the selection is filtered as without a suffix, and is no number.
    f.type("percent");
    CHECK(f.nf.text() == "ee");
    CHECK(f.nf.suffix() == "percent");
    f.key(Key::Enter);
    CHECK(f.nf.text() == "5");
    CHECK(f.rec.values.empty());
    f.nf.selectAll();
    f.type("7");
    CHECK(f.nf.text() == "7");
    f.key(Key::Enter);
    CHECK(f.nf.value() == 7);
    // A number pasted with its unit keeps the number.
    f.nf.setSuffix("px");
    f.platform.clipboard = "12 px";
    f.nf.selectAll();
    f.key(Key::V, {.ctrl = true});
    f.key(Key::Enter);
    CHECK(f.nf.value() == 12);
    CHECK(f.nf.text() == "12");
    CHECK(f.nf.suffix() == "px");
}

TEST_CASE("a NumberField is scrubbed and clicked on its suffix as elsewhere") {
    Fixture f;
    f.nf.setStep(1).setValue(10).setSuffix("px");
    f.ctx.update(0);
    const wb::Vec2 on{f.nf.bounds().x + f.nf.bounds().w - 8 - 4, f.nf.bounds().center().y};
    f.ptr(PointerAction::Down, on);
    f.ptr(PointerAction::Move, {on.x + 8, on.y});
    f.ptr(PointerAction::Up, {on.x + 8, on.y});
    CHECK(f.nf.value() == 12);  // step 1: 0.25 per unit
    CHECK(f.rec.ended == std::vector<bool>{true});
    f.ctx.update(1);
    f.click(on);
    CHECK(f.nf.hasFocus());
    CHECK(f.nf.selectedText() == "12");
}

TEST_CASE("a suffix set while typing keeps the caret in the text box") {
    Fixture f;
    f.nf.layout().preferred.w = 80;
    f.ctx.update(0);
    f.click(f.at());
    f.type("1234567");  // 58.8 of the 64
    f.nf.setSuffix("px");
    f.ctx.update(0);
    CHECK(f.nf.text() == "1234567");
    const auto area = f.nf.textInputArea();
    CHECK(area->rect.w == doctest::Approx(64 - 16.8 - 6));
    CHECK(area->cursorX >= 0);
    CHECK(area->cursorX <= area->rect.w);
}

TEST_CASE("dragging the field scrubs and a click without dragging starts typing") {
    Fixture f;
    f.nf.setRange(0, 100).setValue(50).setStep(0);
    CHECK(f.nf.cursor() == wb::PlatformBackend::Cursor::ResizeH);
    f.ptr(PointerAction::Down, f.at());
    CHECK_FALSE(f.nf.hasFocus());
    f.ptr(PointerAction::Move, f.at(3));
    CHECK(f.rec.begun == 0);
    CHECK_FALSE(f.nf.editing());
    f.ptr(PointerAction::Move, f.at(40));
    CHECK(f.rec.begun == 1);
    CHECK(f.nf.editing());
    CHECK(f.nf.value() == 60);  // 100 / 400 = 0.25 per unit
    CHECK(f.nf.text() == "60");
    f.ptr(PointerAction::Move, f.at(44));
    CHECK(f.nf.value() == 61);
    CHECK(f.rec.values == std::vector<double>{60, 61});
    CHECK(f.rec.ended.empty());
    f.ptr(PointerAction::Up, f.at(44));
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK_FALSE(f.nf.editing());
    CHECK_FALSE(f.nf.hasFocus());
    CHECK(f.rec.begun == 1);
    f.ctx.update(1);
    // A click (no drag) focuses the field and selects all, with no session.
    f.click(f.at());
    CHECK(f.nf.hasFocus());
    CHECK(f.nf.selectedText() == "61");
    CHECK(f.nf.cursor() == wb::PlatformBackend::Cursor::IBeam);
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended.size() == 1);
    CHECK(f.rec.values.size() == 2);
}

TEST_CASE("Shift scrubs ten times faster and Alt ten times slower") {
    Fixture f;
    f.nf.setRange(0, 100).setValue(50);
    f.ptr(PointerAction::Down, f.at());
    f.ptr(PointerAction::Move, f.at(8), {.shift = true});
    CHECK(f.nf.value() == doctest::Approx(70));  // 8 * 0.25 * 10
    f.ptr(PointerAction::Up, f.at(8));
    f.ptr(PointerAction::Down, f.at());
    f.ptr(PointerAction::Move, f.at(8), {.alt = true});
    CHECK(f.nf.value() == doctest::Approx(70.2));  // 8 * 0.25 * 0.1
    f.ptr(PointerAction::Move, f.at(12));
    CHECK(f.nf.value() == doctest::Approx(71.2));  // then 4 * 0.25 unmodified
    f.ptr(PointerAction::Up, f.at(12));
    CHECK(f.rec.begun == 2);
    CHECK(f.rec.ended == std::vector<bool>{true, true});
}

TEST_CASE("Escape during a scrub restores the start value") {
    Fixture f;
    f.nf.setRange(0, 100).setValue(50);
    f.other.focus();
    f.ptr(PointerAction::Down, f.at());
    f.ptr(PointerAction::Move, f.at(40));
    REQUIRE(f.nf.value() == 60);
    f.key(Key::Escape);
    CHECK(f.nf.value() == 50);
    CHECK(f.nf.text() == "50");
    CHECK(f.rec.values == std::vector<double>{60, 50});
    CHECK(f.rec.ended == std::vector<bool>{false});
    CHECK_FALSE(f.nf.editing());
    CHECK(f.col.keys.empty());  // consumed
    // The rest of the gesture does nothing, and its release does not focus.
    f.ptr(PointerAction::Move, f.at(80));
    f.ptr(PointerAction::Up, f.at(80));
    CHECK(f.nf.value() == 50);
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended.size() == 1);
    CHECK_FALSE(f.nf.hasFocus());
}

TEST_CASE("a typed expression commits on Enter as one session") {
    Fixture f;
    std::vector<std::string> submits;
    f.nf.onSubmit([&](const std::string& s) { submits.push_back(s); });
    f.click(f.at());
    REQUIRE(f.nf.hasFocus());
    f.type("2*21");
    CHECK(f.nf.text() == "2*21");
    CHECK(f.rec.begun == 0);
    f.key(Key::Enter);
    CHECK(f.nf.value() == 42);
    CHECK(f.nf.text() == "42");
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.values == std::vector<double>{42});
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK(submits == std::vector<std::string>{"42"});
    // The same value again is no session.
    f.nf.selectAll();
    f.type("40+2");
    f.key(Key::Enter);
    CHECK(f.nf.text() == "42");
    CHECK(f.rec.begun == 1);
    // Blur commits too.
    f.nf.selectAll();
    f.type("8");
    f.click(f.other.bounds().center());
    CHECK_FALSE(f.nf.hasFocus());
    CHECK(f.nf.value() == 8);
    CHECK(f.rec.begun == 2);
    CHECK(f.rec.values == std::vector<double>{42, 8});
    CHECK(f.rec.ended == std::vector<bool>{true, true});
}

TEST_CASE("a typed entry that does not evaluate reverts and emits nothing") {
    Fixture f;
    f.nf.setValue(7);
    f.click(f.at());
    for (const char* bad : {"abc", "1/0", "--5", "1e400", "nan", ""}) {
        CAPTURE(bad);
        f.nf.selectAll();
        f.type("x");  // the text differs from the value's
        f.nf.selectAll();
        if (*bad) f.type(bad);
        else f.key(Key::Backspace);
        f.key(Key::Enter);
        CHECK(f.nf.text() == "7");
        CHECK(f.nf.value() == 7);
    }
    f.nf.selectAll();
    f.type("1/0");
    f.click(f.other.bounds().center());  // blur
    CHECK(f.nf.text() == "7");
    CHECK(f.nf.value() == 7);
    CHECK(f.rec.begun == 0);
    CHECK(f.rec.values.empty());
    CHECK(f.rec.ended.empty());
}

TEST_CASE("Escape reverts an uncommitted entry and then bubbles") {
    Fixture f;
    f.nf.setValue(7);
    f.click(f.at());
    f.type("9");
    CHECK(f.nf.text() == "9");
    f.key(Key::Escape);
    CHECK(f.nf.text() == "7");
    CHECK(f.col.keys.empty());
    CHECK(f.nf.hasFocus());
    f.key(Key::Escape);
    CHECK(f.col.keys == std::vector<Key>{Key::Escape});
    CHECK(f.nf.value() == 7);
    CHECK(f.rec.begun == 0);
}

TEST_CASE("integer fields round and stay within plus or minus 2^53") {
    Fixture f;
    f.nf.setInteger(true);
    CHECK(f.nf.integer());
    CHECK(f.nf.decimals() == 0);
    f.nf.setValue(2.6);
    CHECK(f.nf.value() == 3);
    CHECK(f.nf.text() == "3");
    f.nf.setValue(1e300);
    CHECK(f.nf.value() == kTwo53);
    CHECK(f.nf.maximum() == kTwo53);
    CHECK(f.nf.minimum() == -kTwo53);
    f.nf.setValue(-std::numeric_limits<double>::infinity());
    CHECK(f.nf.value() == -kTwo53);
    f.nf.setValue(std::numeric_limits<double>::quiet_NaN());  // ignored
    CHECK(f.nf.value() == -kTwo53);
    f.nf.setValue(0);
    f.click(f.at());
    f.type("1e300");
    f.key(Key::Enter);
    CHECK(f.nf.value() == kTwo53);
    f.nf.selectAll();
    f.type("7/2");
    f.key(Key::Enter);
    CHECK(f.nf.value() == 4);  // 3.5 rounds away from zero
    CHECK(f.nf.text() == "4");
    // An unbounded non-integer field keeps a huge value finite.
    f.nf.setInteger(false);
    f.nf.setValue(std::numeric_limits<double>::infinity());
    CHECK(std::isfinite(f.nf.value()));
}

TEST_CASE("step snaps from the minimum") {
    Fixture f;
    f.nf.setRange(1, 10).setStep(2);
    f.nf.setValue(4.2);
    CHECK(f.nf.value() == 5);
    f.nf.setValue(-3);
    CHECK(f.nf.value() == 1);
    // Without a finite minimum, the grid is k * step.
    f.nf.setRange(std::numeric_limits<double>::quiet_NaN(), 10);
    CHECK(std::isinf(f.nf.minimum()));
    f.nf.setValue(4.2);
    CHECK(f.nf.value() == 4);
    // A reversed range is swapped, and the value re-clamped without a signal.
    f.nf.setRange(3, 0);
    CHECK(f.nf.minimum() == 0);
    CHECK(f.nf.maximum() == 3);
    CHECK(f.nf.value() <= 3);
    CHECK(f.rec.values.empty());
}

TEST_CASE("Up and Down step and each press is one session") {
    Fixture f;
    f.nf.setValue(5);
    f.click(f.at());
    f.key(Key::Up);
    CHECK(f.nf.value() == 6);
    CHECK(f.nf.text() == "6");
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
    f.key(Key::Down);
    f.key(Key::Down);
    CHECK(f.nf.value() == 4);
    CHECK(f.rec.begun == 3);
    CHECK(f.rec.values == std::vector<double>{6, 5, 4});
    CHECK(f.rec.ended.size() == 3);
    f.key(Key::PageUp);
    CHECK(f.nf.value() == 14);
    f.nf.setStep(0.5);
    f.key(Key::Up);
    CHECK(f.nf.value() == 14.5);
    f.key(Key::PageDown);
    CHECK(f.nf.value() == 9.5);
    CHECK(f.rec.begun == 6);
    CHECK(f.col.keys.empty());
    // At the maximum, Up changes nothing and starts no session.
    f.nf.setRange(0, 9.5);
    f.key(Key::Up);
    CHECK(f.nf.value() == 9.5);
    CHECK(f.rec.begun == 6);
}

TEST_CASE("a mixed field shows the dash placeholder and setValue clears mixed") {
    Fixture f;
    f.nf.setPlaceholder("none").setValue(5);
    f.nf.setMixed(true);
    CHECK(f.nf.mixed());
    CHECK(f.nf.text().empty());
    CHECK(f.nf.placeholder() == "\u2014");
    f.nf.setValue(3);
    CHECK_FALSE(f.nf.mixed());
    CHECK(f.nf.text() == "3");
    CHECK(f.nf.placeholder() == "none");
    // Up on a mixed field starts from value() and clears mixed, as one session.
    f.nf.setMixed(true);
    f.click(f.at());
    f.key(Key::Up);
    CHECK_FALSE(f.nf.mixed());
    CHECK(f.nf.value() == 4);
    CHECK(f.rec.begun == 1);
    // A scrub too.
    f.nf.setMixed(true);
    f.click(f.other.bounds().center());
    f.ptr(PointerAction::Down, f.at());
    f.ptr(PointerAction::Move, f.at(10));
    CHECK_FALSE(f.nf.mixed());
    CHECK(f.nf.value() == doctest::Approx(4.4));  // unbounded, no step: max(|4|, 1) * 0.01 per unit
    CHECK(f.nf.text() == "4.4");
    f.ptr(PointerAction::Up, f.at(10));
    CHECK(f.rec.begun == 2);
    CHECK(f.rec.ended.size() == 2);
}

TEST_CASE("a mixed field commits a typed value equal to its value and an empty entry stays mixed") {
    Fixture f;
    f.nf.setValue(5).setMixed(true);
    f.click(f.at());
    f.type("5");
    f.key(Key::Enter);
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.values == std::vector<double>{5});
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK_FALSE(f.nf.mixed());
    CHECK(f.nf.text() == "5");

    Fixture g;
    g.nf.setValue(5).setMixed(true);
    g.click(g.at());
    g.key(Key::Enter);
    CHECK(g.nf.mixed());
    CHECK(g.nf.text().empty());
    CHECK(g.nf.placeholder() == "\u2014");
    g.type("abc");
    g.key(Key::Enter);
    CHECK(g.nf.mixed());
    CHECK(g.nf.text().empty());
    g.type("7");
    g.key(Key::Escape);  // reverts to the empty mixed display
    CHECK(g.nf.text().empty());
    CHECK(g.nf.mixed());
    g.type("abc");
    g.click(g.other.bounds().center());  // blur
    CHECK(g.nf.text().empty());
    CHECK(g.nf.mixed());
    CHECK(g.rec.begun == 0);
    CHECK(g.rec.values.empty());
    CHECK(g.rec.ended.empty());
}

TEST_CASE("setValue keeps a typed entry in progress") {
    Fixture f;
    f.nf.setValue(1);
    f.click(f.at());
    f.type("7");
    f.nf.setValue(3);
    CHECK(f.nf.value() == 3);
    CHECK(f.nf.text() == "7");
    CHECK_FALSE(f.nf.editing());
    f.key(Key::Enter);
    CHECK(f.nf.value() == 7);
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.values == std::vector<double>{7});
    CHECK(f.rec.ended == std::vector<bool>{true});
    // Escape after a setValue under an entry reverts to the new value.
    f.nf.selectAll();
    f.type("9");
    f.nf.setValue(2);
    f.key(Key::Escape);
    CHECK(f.nf.text() == "2");
    // Without an entry in progress, setValue shows the new value.
    f.nf.setValue(6);
    CHECK(f.nf.text() == "6");
}

TEST_CASE("setText applies an expression and ignores garbage") {
    Fixture f;
    wb::NumberField& r = f.nf.setText("2+3");
    CHECK(&r == &f.nf);
    CHECK(f.nf.value() == 5);
    CHECK(f.nf.text() == "5");
    f.nf.setText("garbage");
    CHECK(f.nf.value() == 5);
    CHECK(f.nf.text() == "5");
    f.nf.setDecimals(2).setText("1/3");
    CHECK(f.nf.text() == "0.33");
    CHECK(f.nf.value() == doctest::Approx(1.0 / 3));
    CHECK(f.rec.begun == 0);
    CHECK(f.rec.values.empty());
}

TEST_CASE("the fill part follows the value's fraction") {
    Fixture f;
    f.nf.setRange(0, 10).setValue(2.5);
    f.ctx.update(0);
    const wb::Color fill = f.nf.theme().resolve("NumberField", "", {}, "fill").background;
    REQUIRE(fill.a > 0);
    std::vector<wb::Rect> rects = solidRects(f.ctx.paintWindow(f.win), fill);
    REQUIRE(rects.size() == 1);
    CHECK(rects[0].x == doctest::Approx(8).epsilon(0.1));
    CHECK(rects[0].w == doctest::Approx(16).epsilon(0.1));  // a quarter of the 64-wide text box
    // Beside a prefix and a suffix it keeps to the text box.
    f.nf.setPrefix("X").setSuffix("px").setValue(10);
    f.ctx.update(0);
    rects = solidRects(f.ctx.paintWindow(f.win), fill);
    REQUIRE(rects.size() == 1);
    CHECK(rects[0].x == doctest::Approx(8 + 8.4 + 6).epsilon(0.1));
    CHECK(rects[0].w == doctest::Approx(64).epsilon(0.02));
    // Unbounded: no fill.
    f.nf.setRange(0, std::numeric_limits<double>::infinity());
    f.ctx.update(0);
    CHECK(solidRects(f.ctx.paintWindow(f.win), fill).empty());
}

TEST_CASE("a DragLabel scrubs its target and a click focuses it") {
    Fixture f;
    f.nf.setStep(1).setValue(10);
    CHECK(f.label.cursor() == wb::PlatformBackend::Cursor::ResizeH);
    f.ptr(PointerAction::Down, f.labelAt());
    const wb::Color primary = f.label.theme().tokens().palette.primary;
    CHECK(f.label.style().foreground == primary);  // DragLabel:pressed
    f.ptr(PointerAction::Move, f.labelAt(wb::kDragThreshold - 1));
    CHECK(f.rec.begun == 0);  // not past the threshold yet
    f.ptr(PointerAction::Move, f.labelAt(8));
    CHECK(f.rec.begun == 1);
    CHECK(f.nf.value() == 12);  // step 1: 0.25 per unit
    CHECK(f.nf.editing());
    f.ptr(PointerAction::Up, f.labelAt(8));
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK_FALSE(f.nf.hasFocus());
    CHECK(f.label.style().foreground == f.label.theme().tokens().palette.text);  // released
    f.ctx.update(1);
    f.click(f.labelAt());
    CHECK(f.nf.hasFocus());
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended.size() == 1);
    CHECK(f.rec.values == std::vector<double>{12});
}

TEST_CASE("Escape during a DragLabel scrub restores the target and ends uncommitted") {
    Fixture f;
    f.nf.setStep(1).setValue(10);
    f.other.focus();
    f.ptr(PointerAction::Down, f.labelAt());
    f.ptr(PointerAction::Move, f.labelAt(8));
    REQUIRE(f.nf.value() == 12);
    f.key(Key::Escape);
    CHECK(f.nf.value() == 10);
    CHECK(f.rec.values.back() == 10);
    CHECK(f.rec.ended == std::vector<bool>{false});
    CHECK(f.col.keys.empty());
    f.ptr(PointerAction::Move, f.labelAt(40));
    f.ptr(PointerAction::Up, f.labelAt(40));
    CHECK(f.nf.value() == 10);
    CHECK(f.rec.ended.size() == 1);
    CHECK(f.rec.begun == 1);
    CHECK(f.other.hasFocus());
    f.key(Key::Escape);  // no scrub now: it reaches the focused button and bubbles
    CHECK(f.col.keys == std::vector<Key>{Key::Escape});
}

TEST_CASE("a throwing valueChanged handler during a scrub propagates and the release still ends the session once") {
    Fixture f;
    f.nf.setRange(0, 100).setValue(50);
    bool throwOnce = true;
    f.nf.onValueChanged([&](double) {
        if (std::exchange(throwOnce, false)) throw std::runtime_error("setter failed");
    });
    f.ptr(PointerAction::Down, f.at());
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, f.at(40), 0, 0});
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK(f.nf.editing());
    CHECK(f.nf.value() == 60);  // the value as set
    f.ptr(PointerAction::Move, f.at(44));
    CHECK(f.nf.value() == 61);
    f.ptr(PointerAction::Up, f.at(44));
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK_FALSE(f.nf.editing());
    f.ptr(PointerAction::Move, f.at(80));
    CHECK(f.rec.ended.size() == 1);
}

TEST_CASE("hiding a NumberField mid-scrub ends the session from afterLayout") {
    Fixture f;
    f.nf.setRange(0, 100).setValue(50);
    f.ptr(PointerAction::Down, f.at());
    f.ptr(PointerAction::Move, f.at(40));
    REQUIRE(f.nf.value() == 60);
    f.nf.setVisible(false);
    CHECK(f.rec.ended.empty());  // nothing inside the capture purge
    f.ctx.update(0);
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK(f.nf.value() == 60);
    CHECK_FALSE(f.nf.editing());
    f.ctx.update(0);
    CHECK(f.rec.ended.size() == 1);
    f.ptr(PointerAction::Up, f.at(40));
    CHECK(f.rec.ended.size() == 1);
}

TEST_CASE("hiding a DragLabel mid-scrub ends the target's session from afterLayout") {
    Fixture f;
    f.nf.setStep(1).setValue(10);
    f.ptr(PointerAction::Down, f.labelAt());
    f.ptr(PointerAction::Move, f.labelAt(8));
    REQUIRE(f.nf.value() == 12);
    f.label.setVisible(false);
    CHECK(f.rec.ended.empty());
    f.ctx.update(0);
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK(f.nf.value() == 12);
    CHECK_FALSE(f.nf.editing());
}

TEST_CASE("a horizontal touch drag scrubs and a vertical one scrolls the enclosing area") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::ScrollArea& sa = col.add<wb::ScrollArea>();
    wb::NumberField& nf = sa.add<wb::NumberField>(50);
    ctx.setPlatform(&platform);
    sa.layout().preferred = wb::Size{200, 100};
    sa.layout().crossAlign = wb::Align::Start;
    nf.layout().crossAlign = wb::Align::Start;
    sa.add<wb::Widget>().layout().preferred.h = 300;
    nf.setRange(0, 100);
    Rec rec;
    rec.attach(nf);
    ctx.update(0);
    auto touch = [&](PointerAction a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
        ctx.update(0);
    };
    const float y = nf.bounds().center().y;
    touch(PointerAction::Down, {20, y});
    CHECK_FALSE(nf.hasFocus());
    touch(PointerAction::Move, {60, y + 2});
    CHECK(rec.begun == 1);
    CHECK(nf.value() == 60);
    touch(PointerAction::Move, {60, y - 30});  // vertical travel during a scrub does not pan
    CHECK(sa.scrollOffset().y == doctest::Approx(0));
    touch(PointerAction::Up, {60, y - 30});
    CHECK(rec.ended == std::vector<bool>{true});
    CHECK_FALSE(nf.hasFocus());
    ctx.update(1);
    // A vertical drag pans and scrubs nothing.
    touch(PointerAction::Down, {20, y});
    touch(PointerAction::Move, {22, y - 4});
    touch(PointerAction::Move, {22, y - 30});
    CHECK(sa.scrollOffset().y == doctest::Approx(30));
    CHECK(rec.begun == 1);
    CHECK(nf.value() == 60);
    touch(PointerAction::Up, {22, y - 30});
    CHECK_FALSE(nf.hasFocus());
    CHECK(rec.ended.size() == 1);
    sa.setScrollOffset({0, 0});
    ctx.update(0);
    // A tap focuses for typing.
    const float y2 = nf.bounds().center().y;
    touch(PointerAction::Down, {20, y2});
    touch(PointerAction::Up, {20, y2});
    CHECK(nf.hasFocus());
    CHECK(rec.begun == 1);
}

TEST_CASE("removing a NumberField from valueChanged during a scrub is safe") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    wb::Column& holder = win.root().add<wb::Column>();
    wb::NumberField& nf = holder.add<wb::NumberField>(50);
    ctx.setPlatform(&platform);
    nf.layout().crossAlign = wb::Align::Start;
    nf.setRange(0, 100);
    Rec rec;
    rec.attach(nf);
    nf.onValueChanged([&](double) { nf.remove(); });
    ctx.update(0);
    auto mouse = [&](PointerAction a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Mouse, p, 0, 0});
        ctx.update(0);
    };
    const wb::Vec2 p{20, nf.bounds().center().y};
    mouse(PointerAction::Down, p);
    mouse(PointerAction::Move, {p.x + 40, p.y});
    CHECK(holder.children().empty());
    CHECK(rec.values == std::vector<double>{60});
    CHECK(rec.ended.empty());
    mouse(PointerAction::Move, {p.x + 60, p.y});
    mouse(PointerAction::Up, {p.x + 60, p.y});
    ctx.update(0);
    CHECK(rec.ended.empty());
}

TEST_CASE("a DragLabel whose target was destroyed does nothing") {
    Fixture f;
    f.nf.remove();
    f.ctx.update(0);
    CHECK(f.label.target() == nullptr);
    CHECK(f.label.cursor() == wb::PlatformBackend::Cursor::Arrow);
    f.ptr(PointerAction::Down, f.labelAt());
    f.ptr(PointerAction::Move, f.labelAt(20));
    f.ptr(PointerAction::Up, f.labelAt(20));
    f.click(f.labelAt());
    f.key(Key::Escape);
    CHECK(f.rec.begun == 0);
    // A new target works.
    wb::NumberField& again = f.col.add<wb::NumberField>(1);
    f.label.setTarget(&again);
    CHECK(f.label.target() == &again);
    f.ctx.update(0);
    CHECK(f.label.cursor() == wb::PlatformBackend::Cursor::ResizeH);
}

TEST_CASE("a second pointer's press during a scrub is ignored and the first pointer's release ends it") {
    Fixture f;
    f.nf.setRange(0, 100).setValue(50);
    f.ptr(PointerAction::Down, f.at());
    f.ptr(PointerAction::Move, f.at(40));
    REQUIRE(f.rec.begun == 1);
    // A touch tap (id 7) on the field during the mouse scrub.
    f.ptr(PointerAction::Down, f.at(10), {}, PointerType::Touch, 7);
    f.ptr(PointerAction::Up, f.at(10), {}, PointerType::Touch, 7);
    CHECK_FALSE(f.nf.hasFocus());
    CHECK(f.nf.editing());
    f.ptr(PointerAction::Move, f.at(44));
    CHECK(f.nf.value() == 61);  // the mouse still scrubs
    f.ptr(PointerAction::Up, f.at(44));
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK_FALSE(f.nf.editing());

    // The same through the DragLabel, with a pen as the second pointer.
    f.ctx.update(1);
    f.ptr(PointerAction::Down, f.labelAt());
    f.ptr(PointerAction::Move, f.labelAt(20));
    REQUIRE(f.rec.begun == 2);
    f.ptr(PointerAction::Down, f.labelAt(), {}, PointerType::Pen, 3);
    f.ptr(PointerAction::Move, f.labelAt(60), {}, PointerType::Pen, 3);
    f.ptr(PointerAction::Up, f.labelAt(60), {}, PointerType::Pen, 3);
    CHECK(f.nf.editing());
    CHECK_FALSE(f.nf.hasFocus());
    f.ptr(PointerAction::Up, f.labelAt(20));
    CHECK(f.rec.begun == 2);
    CHECK(f.rec.ended == std::vector<bool>{true, true});
    CHECK_FALSE(f.nf.editing());
}

TEST_CASE("a throwing handler in a typed or key session leaves it open until Escape, a release or blur") {
    Fixture f;
    f.nf.setValue(1);
    int throwValue = 0, throwBegun = 0;
    f.nf.onValueChanged([&](double) {
        if (throwValue > 0 && throwValue-- == 1) throw std::runtime_error("setter failed");
    });
    f.nf.onEditBegun([&] {
        if (throwBegun > 0 && throwBegun-- == 1) throw std::runtime_error("begin failed");
    });
    auto throws = [&](Key k) {
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{k, true, false, {}});
        CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    };
    f.click(f.at());
    REQUIRE(f.nf.hasFocus());

    // Escape ends it, uncommitted: the value before the session comes back.
    f.type("7");
    throwValue = 1;
    throws(Key::Enter);
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended.empty());
    CHECK(f.nf.editing());
    CHECK(f.nf.value() == 7);  // the value as set
    f.key(Key::Escape);
    CHECK(f.rec.ended == std::vector<bool>{false});
    CHECK(f.nf.value() == 1);
    CHECK(f.rec.values == std::vector<double>{7, 1});
    CHECK_FALSE(f.nf.editing());
    CHECK(f.col.keys.empty());  // consumed

    // A new key session first ends the open one, committed.
    throwValue = 1;
    throws(Key::Up);
    CHECK(f.rec.begun == 2);
    CHECK(f.nf.value() == 2);
    f.key(Key::Up);
    CHECK(f.rec.begun == 3);
    CHECK(f.rec.ended == std::vector<bool>{false, true, true});
    CHECK(f.nf.value() == 3);

    // A release ends it, committed.
    throwBegun = 1;
    throws(Key::Up);
    CHECK(f.rec.begun == 4);
    CHECK(f.nf.value() == 3);  // editBegun threw before the value was set
    CHECK(f.nf.editing());
    f.click(f.at());
    CHECK(f.rec.ended == std::vector<bool>{false, true, true, true});
    CHECK_FALSE(f.nf.editing());

    // Blur ends it, committed, from afterLayout().
    throwValue = 1;
    throws(Key::Down);
    CHECK(f.nf.editing());
    f.click(f.other.bounds().center());
    CHECK_FALSE(f.nf.hasFocus());
    CHECK(f.rec.ended.size() == 5);
    CHECK(f.rec.ended.back());
    CHECK_FALSE(f.nf.editing());
    CHECK(f.rec.begun == 5);
}

TEST_CASE("a throwing editEnded from afterLayout does not lose the blur commit") {
    Fixture f;
    f.nf.setValue(1);
    int throwValue = 0, throwEnded = 0;
    f.nf.onValueChanged([&](double) {
        if (throwValue > 0 && throwValue-- == 1) throw std::runtime_error("setter failed");
    });
    f.nf.onEditEnded([&](bool) {
        if (throwEnded > 0 && throwEnded-- == 1) throw std::runtime_error("end failed");
    });
    f.click(f.at());
    f.type("7");
    throwValue = 1;
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Enter, true, false, {}});
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    REQUIRE(f.nf.editing());
    f.nf.selectAll();
    f.type("9");
    // Blur: the open session's end and the entry's commit are both owed to afterLayout().
    throwEnded = 1;
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, f.other.bounds().center(), 0, 0});
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK(f.rec.ended == std::vector<bool>{true});
    f.ctx.update(0);
    CHECK(f.nf.value() == 9);
    CHECK(f.rec.begun == 2);
    CHECK(f.rec.ended == std::vector<bool>{true, true});
    CHECK_FALSE(f.nf.editing());
}

TEST_CASE("the maximum is reachable when it is off the step grid") {
    Fixture f;
    f.nf.setRange(0, 1).setStep(0.3);
    f.nf.setValue(1);
    CHECK(f.nf.value() == 1);
    f.nf.setValue(0.95);
    CHECK(f.nf.value() == doctest::Approx(0.9));
    f.nf.setValue(-5);
    CHECK(f.nf.value() == 0);
    f.nf.setValue(0.9);
    f.click(f.at());
    f.key(Key::Up);
    CHECK(f.nf.value() == 1);
    // An integer field's bound off the integers gives the nearest integer inside.
    f.nf.setStep(0).setRange(0, 9.5).setInteger(true);
    f.nf.setValue(100);
    CHECK(f.nf.value() == 9);
}

TEST_CASE("step keys during a DragLabel scrub of the focused field are consumed and open no session") {
    Fixture f;
    f.nf.setStep(1).setValue(10);
    f.nf.focus();
    f.ctx.update(0);
    REQUIRE(f.nf.hasFocus());
    f.ptr(PointerAction::Down, f.labelAt());
    f.ptr(PointerAction::Move, f.labelAt(8));
    REQUIRE(f.nf.value() == 12);
    REQUIRE(f.rec.begun == 1);
    for (Key k : {Key::Up, Key::Down, Key::PageUp, Key::PageDown}) f.key(k);
    CHECK(f.nf.value() == 12);
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended.empty());
    CHECK(f.col.keys.empty());  // consumed
    CHECK(f.nf.editing());
    f.ptr(PointerAction::Move, f.labelAt(16));
    CHECK(f.nf.value() == 14);
    f.ptr(PointerAction::Up, f.labelAt(16));
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
    // With the scrub over, Up steps again.
    f.key(Key::Up);
    CHECK(f.nf.value() == 15);
    CHECK(f.rec.begun == 2);
}

TEST_CASE("a press on the field during its DragLabel scrub is ignored") {
    Fixture f;
    f.nf.setStep(1).setValue(10);
    f.ptr(PointerAction::Down, f.labelAt());
    f.ptr(PointerAction::Move, f.labelAt(8));
    REQUIRE(f.nf.value() == 12);
    // A touch press-drag-release (id 7) on the field.
    f.ptr(PointerAction::Down, f.at(), {}, PointerType::Touch, 7);
    f.ptr(PointerAction::Move, f.at(30), {}, PointerType::Touch, 7);
    f.ptr(PointerAction::Up, f.at(30), {}, PointerType::Touch, 7);
    CHECK(f.nf.value() == 12);
    CHECK(f.rec.ended.empty());
    CHECK(f.nf.editing());
    CHECK_FALSE(f.nf.hasFocus());
    // A pen press-drag-release (id 3) on the field.
    f.ptr(PointerAction::Down, f.at(), {}, PointerType::Pen, 3);
    f.ptr(PointerAction::Move, f.at(30), {}, PointerType::Pen, 3);
    f.ptr(PointerAction::Up, f.at(30), {}, PointerType::Pen, 3);
    CHECK(f.nf.value() == 12);
    CHECK(f.rec.ended.empty());
    CHECK_FALSE(f.nf.hasFocus());
    // The label's mouse still scrubs and its release ends the one session.
    f.ptr(PointerAction::Move, f.labelAt(16));
    CHECK(f.nf.value() == 14);
    f.ptr(PointerAction::Up, f.labelAt(16));
    CHECK(f.rec.begun == 1);
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK_FALSE(f.nf.editing());
}

TEST_CASE("a NumberField asks for a numeric keypad when its values cannot be negative") {
    Fixture f;
    CHECK(f.nf.textInputOptions() == wb::TextInputOptions{.kind = wb::TextInputKind::Text, .autocorrect = false});
    f.nf.focus();
    REQUIRE(f.platform.textInputOptions.size() == 1);
    CHECK(f.platform.textInputOptions.back() == f.nf.textInputOptions());
    f.nf.setRange(0, 100);
    REQUIRE(f.platform.textInputOptions.size() == 2);
    CHECK(f.platform.textInputOptions.back() == wb::TextInputOptions{.kind = wb::TextInputKind::Number, .autocorrect = false});
    f.nf.setRange(-1, 100);
    REQUIRE(f.platform.textInputOptions.size() == 3);
    CHECK(f.platform.textInputOptions.back()->kind == wb::TextInputKind::Text);
}

TEST_CASE("a double click on a NumberField follows the click count") {
    Fixture f;
    f.nf.setValue(42);
    f.ctx.update(0);
    const auto press = [&](int clicks) {
        const wb::Vec2 p{f.nf.bounds().x + 8 + 8.4f + 1, f.at().y};
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, 0, 0, clicks});
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p});
        f.ctx.update(0);
    };
    press(1);  // takes focus and selects all, for typing over
    CHECK(f.nf.selectedText() == "42");
    press(2);  // the word under it: the number again, not a caret in it
    CHECK(f.nf.selectedText() == "42");
    press(1);
    press(1);
    CHECK(f.nf.selectedText().empty());
    CHECK(f.nf.caret() == 1);
    CHECK(f.nf.value() == 42);
}

TEST_CASE("a double click on a NumberField without focus keeps the whole number selected") {
    for (const double v : {-12.5, 1234.5}) {
        CAPTURE(v);
        Fixture f;
        f.nf.setValue(v);
        f.ctx.update(0);
        const std::string all = f.nf.text(), word = v < 0 ? "12" : "1234";
        // On the second character. 0: the window counts.
        const wb::Vec2 at{f.nf.bounds().x + 8 + 8.4f + 1, f.at().y};
        const auto press = [&](int clicks, wb::Vec2 p) {
            f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, 0, 0, clicks});
            f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p});
            f.ctx.update(0);
        };
        SUBCASE("without focus") {
            press(0, at);
            press(0, at);
            CHECK(f.nf.selectedText() == all);
            press(0, at);  // a third press places the caret, a fourth selects the word
            CHECK(f.nf.selectedText().empty());
            press(0, at);
            CHECK(f.nf.selectedText() == word);
        }
        SUBCASE("a drag with its second press keeps it") {
            press(1, at);
            f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, at, 0, 0, 2});
            const wb::Vec2 away = at + wb::Vec2{20, 0};
            f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, away});
            f.ctx.update(0);
            CHECK(f.nf.selectedText() == all);
            CHECK(f.nf.value() == v);
        }
        SUBCASE("with focus") {
            press(1, at);
            f.ctx.update(1);
            press(1, at);
            CHECK(f.nf.selectedText().empty());
            press(2, at);
            CHECK(f.nf.selectedText() == word);
        }
        SUBCASE("the second press far from the first") {
            press(1, at);
            press(2, at + wb::Vec2{12, 0});
            CHECK(f.nf.selectedText().empty());
        }
    }
}

TEST_CASE("a NumberField emits committed after its session, for a typed entry that changed the value") {
    Fixture f;
    std::vector<std::string> log;
    f.nf.onEditBegun([&] { log.push_back("begun"); })
        .onValueChanged([&](double) { log.push_back("value"); })
        .onEditEnded([&](bool) { log.push_back("ended"); })
        .onCommit([&](const std::string& s) { log.push_back("commit:" + s); })
        .onSubmit([&](const std::string& s) { log.push_back("submit:" + s); });
    const auto enter = [&](const char* s) {
        f.nf.focus();
        f.nf.selectAll();
        f.type(s);
    };
    SUBCASE("Enter, then blur") {
        enter("1+2");
        f.key(Key::Enter);
        f.other.focus();
        f.ctx.update(0);
        CHECK(log == std::vector<std::string>{"begun", "value", "ended", "commit:3", "submit:3"});
    }
    SUBCASE("blur") {
        enter("1+2");
        f.other.focus();
        f.ctx.update(0);
        CHECK(log == std::vector<std::string>{"begun", "value", "ended", "commit:3"});
    }
    SUBCASE("the same value in other words, and no number") {
        enter("0+0");
        f.key(Key::Enter);
        enter("1+");
        f.key(Key::Enter);
        CHECK(log == std::vector<std::string>{"submit:0", "submit:0"});
    }
    SUBCASE("the value an entry shows, set meanwhile") {
        enter("7");
        f.nf.setValue(7);
        f.other.focus();
        f.ctx.update(0);
        CHECK(log.empty());
    }
    SUBCASE("steps and scrubs") {
        f.nf.focus();
        f.key(Key::Up);
        f.other.focus();
        f.ctx.update(0);
        f.nf.beginScrub();
        f.nf.scrubBy(500, {});
        f.nf.endScrub(true);
        f.ctx.update(0);
        CHECK(log == std::vector<std::string>{"begun", "value", "ended", "begun", "value", "ended"});
    }
    SUBCASE("removed by editEnded") {
        f.nf.onEditEnded([&](bool) { f.nf.remove(); });
        enter("4");
        SUBCASE("through the window") { f.key(Key::Enter); }
        SUBCASE("through a direct call") { f.nf.handleEvent(wb::KeyEvent{Key::Enter, true, false, {}}); }
        CHECK(log == std::vector<std::string>{"begun", "value", "ended"});
    }
    SUBCASE("removed by committed") {
        f.nf.onCommit([&](const std::string&) { f.nf.remove(); });
        enter("4");
        f.key(Key::Enter);
        CHECK(log == std::vector<std::string>{"begun", "value", "ended", "commit:4"});
    }
}

TEST_CASE("setText inside a NumberField's changed keeps its entry rules") {
    Fixture f;
    std::vector<std::string> commits;
    f.nf.onCommit([&](const std::string& s) { commits.push_back(s); });
    const auto enter = [&](const char* s) {
        f.nf.focus();
        f.nf.selectAll();
        f.type(s);
        f.key(Key::Enter);
    };
    SUBCASE("another value: the entry stays, and commits against it") {
        f.nf.onChange([&](const std::string&) { f.nf.setText("10"); });
        enter("12");
        CHECK(f.nf.value() == 12);
        CHECK(commits == std::vector<std::string>{"12"});
    }
    SUBCASE("through a TextField: a typed entry") {
        f.nf.onChange([&](const std::string&) { static_cast<wb::TextField&>(f.nf).setText("10"); });
        enter("12");
        CHECK(f.nf.value() == 10);
        CHECK(commits == std::vector<std::string>{"10"});
    }
    SUBCASE("the entry's own value: setText has set it, so nothing is left to commit") {
        f.nf.onChange([&](const std::string& s) { f.nf.setText(s); });
        enter("12");
        CHECK(f.nf.value() == 12);
        CHECK(commits.empty());
        CHECK(f.rec.begun == 0);
    }
}

TEST_CASE("a NumberField removed by an owed editEnded does not commit the entry a blur left") {
    Fixture f;
    bool removes = false;
    SUBCASE("removed") { removes = true; }
    SUBCASE("kept") {}
    f.nf.onEditEnded([&](bool) {
        if (removes) f.nf.remove();
    });
    f.nf.focus();
    f.ctx.update(0);
    f.ptr(PointerAction::Down, f.labelAt());
    f.ptr(PointerAction::Move, f.labelAt(20));
    REQUIRE(f.rec.begun == 1);
    f.nf.selectAll();
    f.type("77");
    REQUIRE(f.nf.text() == "77");
    f.label.setVisible(false);  // its scrub's end is owed
    f.other.focus();            // and the entry's commit
    REQUIRE(f.rec.ended.empty());
    f.ctx.update(0);
    CHECK(f.rec.begun == (removes ? 1 : 2));
    CHECK(f.rec.ended.size() == (removes ? 1u : 2u));
    f.ctx.update(0);
}

TEST_CASE("setText inside a NumberField's rejected keeps its entry rules") {
    Fixture f;
    std::vector<std::string> commits;
    f.nf.onCommit([&](const std::string& s) { commits.push_back(s); });
    f.nf.rejected.connect([&] { f.nf.setText("10"); });
    f.nf.focus();
    f.nf.selectAll();
    SUBCASE("an entry goes on, and commits against the value set") {
        f.type("12");
        f.type("x");
        CHECK(f.nf.text() == "12");
        f.key(Key::Enter);
        CHECK(commits == std::vector<std::string>{"12"});
    }
    SUBCASE("no entry") {
        f.type("x");
        f.key(Key::Enter);
        CHECK(f.nf.value() == 10);
        CHECK(commits.empty());
    }
}

TEST_CASE("a scrub that starts in the frame of a lost release ends the old one at its press") {
    for (const bool onLabel : {false, true})
        for (const int what : {0, 1, 2, 3}) {  // the editEnded handler: nothing, disables, hides, removes
            CAPTURE(onLabel);
            CAPTURE(what);
            Fixture f;
            f.nf.setStep(1).setValue(10);
            bool gone = false, armed = true;
            f.nf.destroyed.connect([&gone] { gone = true; });
            f.nf.onEditEnded([&, what](bool) {
                if (!std::exchange(armed, false)) return;
                if (what == 1) f.nf.setEnabled(false);
                if (what == 2) f.nf.setVisible(false, wb::Transition::Immediate);
                if (what == 3) f.nf.remove(wb::Transition::Immediate);
            });
            const auto at = [&](float dx) { return onLabel ? f.labelAt(dx) : f.at(dx); };
            const wb::Vec2 from = at(0), to = at(8);
            f.ptr(PointerAction::Down, from);
            f.ptr(PointerAction::Move, to);
            REQUIRE(f.rec.begun == 1);
            // No Up. The next press and its drag come in one update.
            f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, from});
            f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, to});
            f.ctx.update(0);
            CHECK(f.rec.ended == std::vector<bool>{true});
            CHECK(gone == (what == 3));
            CHECK(f.rec.begun == (what == 0 ? 2 : 1));
            if (gone) continue;
            CHECK(f.nf.editing() == (what == 0));
            f.ptr(PointerAction::Up, to);
            if (what == 0) CHECK(f.rec.ended == std::vector<bool>{true, true});
            // It scrubs again afterwards.
            f.nf.setEnabled(true);
            f.nf.setVisible(true, wb::Transition::Immediate);
            f.ctx.update(1);
            const int begun = f.rec.begun;
            f.ptr(PointerAction::Down, at(0));
            f.ptr(PointerAction::Move, at(8));
            f.ptr(PointerAction::Up, at(8));
            CHECK(f.rec.begun == begun + 1);
            CHECK_FALSE(f.nf.editing());
        }
}

TEST_CASE("beginScrub starts nothing when the end it owes disables the field") {
    Fixture f;
    f.nf.setStep(1).setValue(10);
    f.nf.onEditEnded([&f](bool) { f.nf.setEnabled(false); });
    f.ptr(PointerAction::Down, f.labelAt());
    f.ptr(PointerAction::Move, f.labelAt(8));
    f.label.setVisible(false, wb::Transition::Immediate);  // the capture goes: the end is owed
    f.nf.beginScrub();                                    // a host's own handle
    CHECK(f.rec.ended == std::vector<bool>{true});
    CHECK(f.rec.begun == 1);
    CHECK_FALSE(f.nf.editing());
}

// Nothing around a direct call makes a removal wait, so these are for the ASan run above all.
TEST_CASE("a NumberField may be removed by the handlers of an event that a host sends itself") {
    Fixture f;
    f.nf.setStep(1).setValue(10);
    bool gone = false;
    f.nf.destroyed.connect([&gone] { gone = true; });
    const auto ptr = [](PointerAction a, wb::Vec2 p) { return wb::PointerEvent{a, PointerType::Mouse, p}; };
    const auto removeAtEnd = [&f] { f.nf.onEditEnded([&f](bool) { f.nf.remove(); }); };
    SUBCASE("a step") {
        removeAtEnd();
        f.nf.focus();
        CHECK(f.nf.handleEvent(wb::KeyEvent{Key::Up, true, false, {}}));
    }
    SUBCASE("the end of a composition") {
        f.nf.focus();
        f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"5", -1, -1});
        f.ctx.update(0);
        f.nf.changed.connect([&f](const std::string&) { f.nf.remove(); });
        f.nf.handleEvent(wb::TextInputEvent{"5"});
    }
    SUBCASE("the release of a scrub") {
        removeAtEnd();
        f.nf.handleEvent(ptr(PointerAction::Down, f.at()));
        f.nf.handleEvent(ptr(PointerAction::Move, f.at(8)));
        REQUIRE(f.nf.editing());
        f.nf.handleEvent(ptr(PointerAction::Up, f.at(8)));
    }
    SUBCASE("a scrub that is cancelled") {
        f.nf.beginScrub();
        f.nf.scrubBy(100, {});
        f.nf.onValueChanged([&f](double) { f.nf.remove(); });
        f.nf.endScrub(false);
        CHECK(f.rec.ended == std::vector<bool>{false});
    }
    SUBCASE("a press that ends a lost scrub") {
        removeAtEnd();
        f.ptr(PointerAction::Down, f.at());
        f.ptr(PointerAction::Move, f.at(8));
        f.nf.setEnabled(false);  // the capture goes, and the end is owed
        f.nf.setEnabled(true);
        f.nf.handleEvent(ptr(PointerAction::Down, f.at()));
    }
    SUBCASE("a press on its label that ends a lost scrub") {
        f.nf.onEditEnded([&f](bool) {
            f.nf.remove();
            f.label.remove();
        });
        f.ptr(PointerAction::Down, f.labelAt());
        f.ptr(PointerAction::Move, f.labelAt(8));
        f.label.setEnabled(false);
        f.label.setEnabled(true);
        f.label.handleEvent(ptr(PointerAction::Down, f.labelAt()));
    }
    CHECK(gone);
}
