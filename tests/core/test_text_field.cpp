#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <variant>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

// MonoTestFont at the theme's size 14: every code point advances 8.4 and a line is 16.8 high.
// The field's padding is {8, 6, 8, 6}, so a field at the window's top-left has its content box
// at {8, 6, 160, 16.8}.

namespace {

using wb::Key;
using wb::PointerAction;
using wb::PointerType;

constexpr float kCell = 8.4f;
constexpr float kContentX = 8;

wb::Modifiers ctrl() { return {.ctrl = true}; }

// A field (content width 160) above a Button, in a Column at the window's top-left.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextField& tf = col.add<wb::TextField>();
    wb::Button& other = col.add<wb::Button>("other");
    std::vector<std::string> changes;

    explicit Fixture(std::string text = {}) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        tf.setText(std::move(text));
        tf.layout().crossAlign = wb::Align::Start;
        other.layout().crossAlign = wb::Align::Start;
        tf.onChange([this](const std::string& s) { changes.push_back(s); });
        ctx.update(0);
    }
    float midY() const { return tf.bounds().center().y; }

    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p, PointerType t = PointerType::Mouse, std::uint64_t id = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, id});
        ctx.update(0);
    }
    void click(float x) {
        ptr(PointerAction::Down, {x, midY()});
        ptr(PointerAction::Up, {x, midY()});
    }
    // Focuses the field by a click at its right end (caret at the end of short text).
    void focusByClick() { click(tf.bounds().x + tf.bounds().w - 2); }
};

// Solid axis-aligned rects of colour c in the draw list, read back from the two triangles
// Painter::fillRect emits (a, b, c then a, c, d).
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

// The caret's quad (physical pixels), if the field paints one.
std::optional<wb::Rect> caretQuad(Fixture& f) {
    const float scale = f.ctx.userScale() * f.win.dpiScale();
    const auto rects = solidRects(f.ctx.paintWindow(f.win), f.tf.style().foreground);
    for (const wb::Rect& r : rects)
        if (r.w <= std::max(1.f, std::round(scale)) + 0.01f) return r;
    return std::nullopt;
}

// Vertices of colour c in textured (glyph) commands.
int glyphVertices(const wb::DrawList& dl, wb::Color c) {
    const std::uint32_t packed = c.packABGR();
    int n = 0;
    for (const auto& cmd : dl.commands) {
        if (cmd.effect == wb::Effect::Solid || cmd.effect == wb::Effect::Shadow) continue;
        for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i)
            n += dl.vertices[dl.indices[i]].color == packed ? 1 : 0;
    }
    return n;
}

// A container that records the keys bubbling to it and consumes none.
struct KeySink : wb::Column {
    std::vector<Key> keys;
    bool handleEvent(const wb::Event& e) override {
        if (auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down) keys.push_back(k->key);
        return false;
    }
};

// A 200 x 100 ScrollArea at the window's top-left holding a TextField and a 300-high block.
struct ScrollFixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::ScrollArea& sa = col.add<wb::ScrollArea>();
    wb::TextField& tf = sa.add<wb::TextField>("hello world");

    ScrollFixture() {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        sa.layout().preferred = wb::Size{200, 100};
        sa.layout().crossAlign = wb::Align::Start;
        tf.layout().crossAlign = wb::Align::Start;
        sa.add<wb::Widget>().layout().preferred.h = 300;
        ctx.update(0);
    }
    void ptr(PointerAction a, wb::Vec2 p, PointerType t = PointerType::Touch, std::uint64_t id = 1) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, id});
        ctx.update(0);
    }
    void tap(wb::Vec2 p) {
        ptr(PointerAction::Down, p);
        ptr(PointerAction::Up, p);
    }
};

}  // namespace

TEST_CASE("TextField measures a 160-wide content box plus padding") {
    Fixture f;
    CHECK(f.tf.bounds().w == doctest::Approx(176));
    CHECK(f.tf.bounds().h == doctest::Approx(16.8 + 12));
    CHECK(f.tf.typeName() == "TextField");
    CHECK(f.tf.role() == wb::Role::TextField);
    CHECK(f.tf.focusable());
    CHECK(f.tf.cursor() == wb::PlatformBackend::Cursor::IBeam);
    const auto area = f.tf.textInputArea();
    REQUIRE(area);
    CHECK(area->rect.x == doctest::Approx(8));
    CHECK(area->rect.y == doctest::Approx(6));
    CHECK(area->rect.w == doctest::Approx(160));
    CHECK(area->rect.h == doctest::Approx(16.8));
    CHECK_FALSE(f.other.textInputArea());
    CHECK(f.other.cursor() == wb::PlatformBackend::Cursor::Arrow);
}

TEST_CASE("typing inserts at the caret and emits changed") {
    Fixture f("ac");
    f.focusByClick();
    f.tf.setSelection(1, 1);
    f.type("b");
    CHECK(f.tf.text() == "abc");
    CHECK(f.tf.caret() == 2);
    CHECK(f.tf.anchor() == 2);
    REQUIRE(f.changes.size() == 1);
    CHECK(f.changes[0] == "abc");
}

TEST_CASE("typing replaces the selection") {
    Fixture f("hello");
    f.focusByClick();
    f.tf.setSelection(1, 4);
    CHECK(f.tf.selectedText() == "ell");
    f.type("i");
    CHECK(f.tf.text() == "hio");
    CHECK(f.tf.caret() == 2);
    CHECK(f.tf.selectedText().empty());
}

TEST_CASE("Backspace and Delete remove one caret stop or the selection") {
    Fixture f("abcdef");
    f.focusByClick();
    f.tf.setSelection(3, 3);
    f.key(Key::Backspace);
    CHECK(f.tf.text() == "abdef");
    CHECK(f.tf.caret() == 2);
    f.key(Key::Delete);
    CHECK(f.tf.text() == "abef");
    CHECK(f.tf.caret() == 2);
    f.tf.setSelection(3, 1);
    f.key(Key::Delete);
    CHECK(f.tf.text() == "af");
    CHECK(f.tf.caret() == 1);
    f.tf.setSelection(0, 2);
    f.key(Key::Backspace);
    CHECK(f.tf.text() == "");
    // At the ends there is nothing to remove: no change is emitted.
    const auto emitted = f.changes.size();
    f.key(Key::Backspace);
    f.key(Key::Delete);
    CHECK(f.changes.size() == emitted);
}

TEST_CASE("a multi-byte character is deleted whole") {
    Fixture f("a\xC3\xA9");
    f.focusByClick();
    CHECK(f.tf.caret() == 3);
    f.key(Key::Backspace);
    CHECK(f.tf.text() == "a");
    f.tf.setText("\xC3\xA9z");
    f.tf.setSelection(0, 0);
    f.key(Key::Delete);
    CHECK(f.tf.text() == "z");
}

TEST_CASE("Left and Right move by stop, Shift extends, Home and End jump") {
    Fixture f("a\xC3\xA9z");  // stops 0, 1, 3, 4
    f.focusByClick();
    CHECK(f.tf.caret() == 4);
    f.key(Key::Left);
    CHECK(f.tf.caret() == 3);
    f.key(Key::Left);
    CHECK(f.tf.caret() == 1);
    f.key(Key::Right, {.shift = true});
    CHECK(f.tf.anchor() == 1);
    CHECK(f.tf.caret() == 3);
    CHECK(f.tf.selectedText() == "\xC3\xA9");
    // Without Shift, a selection collapses to its start (Left) or end (Right).
    f.key(Key::Left);
    CHECK(f.tf.caret() == 1);
    CHECK(f.tf.anchor() == 1);
    f.key(Key::End, {.shift = true});
    CHECK(f.tf.selectedText() == "\xC3\xA9z");
    f.key(Key::Right);
    CHECK(f.tf.caret() == 4);
    CHECK(f.tf.selectedText().empty());
    f.key(Key::Home);
    CHECK(f.tf.caret() == 0);
    f.key(Key::Left);  // stays at the start, still consumed (focus does not move)
    CHECK(f.tf.caret() == 0);
    CHECK(f.tf.hasFocus());
    f.key(Key::End);
    CHECK(f.tf.caret() == 4);
    // setSelection snaps each end to the stop at or before it.
    f.tf.setSelection(2, 99);
    CHECK(f.tf.anchor() == 1);
    CHECK(f.tf.caret() == 4);
}

TEST_CASE("shortcut Left, Right and Backspace work on words") {
    // Primary: Ctrl, or Cmd with Apple modifiers.
    for (const bool apple : {false, true}) {
        CAPTURE(apple);
        const wb::Modifiers m = apple ? wb::Modifiers{.super = true} : wb::Modifiers{.ctrl = true};
        Fixture f("hello big, world");
        f.ctx.setAppleModifiers(apple);
        f.focusByClick();
        CHECK(f.tf.caret() == 16);
        f.key(Key::Left, m);
        CHECK(f.tf.caret() == 11);  // before "world"
        f.key(Key::Left, m);
        CHECK(f.tf.caret() == 9);   // before ","
        f.key(Key::Left, m);
        CHECK(f.tf.caret() == 6);   // before "big"
        f.key(Key::Right, m);
        CHECK(f.tf.caret() == 9);   // after "big"
        wb::Modifiers ms = m;
        ms.shift = true;
        f.key(Key::Right, ms);
        CHECK(f.tf.selectedText() == ",");
        f.key(Key::End);
        f.key(Key::Backspace, m);
        CHECK(f.tf.text() == "hello big, ");
        f.tf.setSelection(0, 0);
        f.key(Key::Delete, m);
        CHECK(f.tf.text() == " big, ");
    }
}

TEST_CASE("select all, copy, cut and paste use the platform clipboard") {
    Fixture f("hello");
    f.focusByClick();
    f.key(Key::A, ctrl());
    CHECK(f.tf.selectedText() == "hello");
    f.key(Key::C, ctrl());
    CHECK(f.platform.clipboard == "hello");
    CHECK(f.tf.text() == "hello");
    f.key(Key::Right);
    f.key(Key::V, ctrl());
    CHECK(f.tf.text() == "hellohello");
    CHECK(f.tf.caret() == 10);
    f.tf.setSelection(0, 5);
    f.ctx.setAppleModifiers(true);  // Cmd is Primary
    f.key(Key::X, {.super = true});
    f.ctx.setAppleModifiers(false);
    CHECK(f.platform.clipboard == "hello");
    CHECK(f.tf.text() == "hello");
    CHECK(f.tf.caret() == 0);
    // Copy with nothing selected leaves the clipboard alone.
    f.platform.clipboard = "keep";
    f.key(Key::C, ctrl());
    CHECK(f.platform.clipboard == "keep");
    CHECK(f.changes == std::vector<std::string>{"hellohello", "hello"});
}

TEST_CASE("pasted newlines become spaces and invalid UTF-8 becomes U+FFFD") {
    Fixture f;
    f.focusByClick();
    f.platform.clipboard = "a\r\nb";
    f.key(Key::V, ctrl());
    CHECK(f.tf.text() == "a  b");
    f.type("\n\xC3");
    CHECK(f.tf.text() == "a  b \xEF\xBF\xBD");
    f.tf.setText("x\xFFy");
    CHECK(f.tf.text() == "x\xEF\xBF\xBDy");
    CHECK(f.tf.caret() == 5);
    CHECK(f.tf.selectedText().empty());
}

TEST_CASE("undo reverts a run of typing in one step and redo restores it") {
    Fixture f("x");
    f.focusByClick();
    f.type("a");
    f.type("b");
    f.type("c");
    CHECK(f.tf.text() == "xabc");
    f.key(Key::Left);  // moving the caret ends the run
    f.type("d");
    CHECK(f.tf.text() == "xabdc");
    f.key(Key::Z, ctrl());
    CHECK(f.tf.text() == "xabc");
    CHECK(f.tf.caret() == 3);  // the selection from before the edit
    f.key(Key::Z, ctrl());
    CHECK(f.tf.text() == "x");
    CHECK(f.tf.caret() == 1);
    f.key(Key::Z, ctrl());  // nothing left to undo
    CHECK(f.tf.text() == "x");
    f.key(Key::Z, {.shift = true, .ctrl = true});
    CHECK(f.tf.text() == "xabc");
    f.ctx.setAppleModifiers(true);  // Cmd is Primary
    f.key(Key::Z, {.shift = true, .super = true});
    f.ctx.setAppleModifiers(false);
    CHECK(f.tf.text() == "xabdc");
    CHECK(f.changes == std::vector<std::string>{"xa", "xab", "xabc", "xabdc", "xabc", "x", "xabc", "xabdc"});
    // A new edit clears redo; setText clears the whole history.
    f.key(Key::Z, ctrl());
    f.type("q");
    f.key(Key::Z, {.shift = true, .ctrl = true});
    CHECK(f.tf.text() == "xabqc");
    f.tf.setText("new");
    f.key(Key::Z, ctrl());
    CHECK(f.tf.text() == "new");
}

TEST_CASE("an IME commit is its own undo step before and after typing") {
    Fixture f("x");
    f.focusByClick();
    f.type("a");
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"ka", -1, -1});
    f.ctx.update(0);
    f.type("K");  // the commit
    f.type("b");  // plain typing after the commit starts a run of its own
    f.type("c");
    CHECK(f.tf.text() == "xaKbc");
    f.key(Key::Z, ctrl());
    CHECK(f.tf.text() == "xaK");
    f.key(Key::Z, ctrl());
    CHECK(f.tf.text() == "xa");
    f.key(Key::Z, ctrl());
    CHECK(f.tf.text() == "x");
}

TEST_CASE("an IME commit right after an empty composition is still its own undo step") {
    Fixture f("x");
    f.focusByClick();
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"ka", -1, -1});
    f.ctx.update(0);
    // The composition ends with an empty preedit, and the commit follows in the next event.
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"", -1, -1});
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"K"});
    f.ctx.update(0);
    f.type("b");
    CHECK(f.tf.text() == "xKb");
    f.key(Key::Z, ctrl());
    CHECK(f.tf.text() == "xK");
    f.key(Key::Z, ctrl());
    CHECK(f.tf.text() == "x");
}

TEST_CASE("typing after an ended composition and an unrelated key merges as usual") {
    Fixture f("x");
    f.focusByClick();
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"ka", -1, -1});
    f.ctx.update(0);
    // The composition ends with nothing committed; a key with no binding comes next, so the
    // "commit follows" flag lasts no longer than that event.
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"", -1, -1});
    f.ctx.update(0);
    f.key(Key::F9);
    f.type("a");
    f.type("b");
    CHECK(f.tf.text() == "xab");
    f.key(Key::Z, ctrl());
    CHECK(f.tf.text() == "x");
}

TEST_CASE("undo keeps at most 64 steps") {
    Fixture f;
    f.focusByClick();
    for (int i = 0; i < 70; ++i) {
        f.type("a");
        f.key(Key::Home);  // each insertion is its own step
        f.key(Key::End);
    }
    for (int i = 0; i < 80; ++i) f.key(Key::Z, ctrl());
    CHECK(f.tf.text() == std::string(6, 'a'));
}

TEST_CASE("Enter emits submitted and inserts nothing") {
    Fixture f("go");
    std::vector<std::string> submitted;
    f.tf.onSubmit([&](const std::string& s) { submitted.push_back(s); });
    f.focusByClick();
    f.key(Key::Enter);
    CHECK(submitted == std::vector<std::string>{"go"});
    CHECK(f.tf.text() == "go");
    CHECK(f.changes.empty());
}

TEST_CASE("clicking places the caret at the nearest stop and dragging selects") {
    Fixture f("abcdefgh");
    const float y = f.midY();
    f.click(kContentX + kCell * 2 + 3);
    CHECK(f.tf.hasFocus());
    CHECK(f.tf.caret() == 2);
    CHECK(f.tf.selectedText().empty());
    f.ctx.update(1);  // no double-click
    f.click(kContentX + kCell * 2 + 5);
    CHECK(f.tf.caret() == 3);
    f.ctx.update(1);
    f.ptr(PointerAction::Down, {kContentX + kCell * 1, y});
    f.ptr(PointerAction::Move, {kContentX + kCell * 4, y + 30});  // captured: off the field too
    CHECK(f.tf.anchor() == 1);
    CHECK(f.tf.caret() == 4);
    f.ptr(PointerAction::Up, {kContentX + kCell * 4, y + 30});
    CHECK(f.tf.selectedText() == "bcd");
    // A Move after the Up does not extend.
    f.ptr(PointerAction::Move, {kContentX + kCell * 6, y});
    CHECK(f.tf.selectedText() == "bcd");
}

TEST_CASE("double-click selects a word") {
    Fixture f("hello big world");
    const float onBig = kContentX + kCell * 7 + 1;
    f.click(onBig);
    f.click(onBig + 2);
    CHECK(f.tf.selectedText() == "big");
    // Too slow: the second click only places the caret.
    f.ctx.update(1);
    f.click(onBig);
    f.ctx.update(0.5);
    f.click(onBig);
    CHECK(f.tf.selectedText().empty());
    // Too far apart (more than 4 units).
    f.ctx.update(1);
    f.click(kContentX + kCell * 12);
    f.click(kContentX + kCell * 12 + 5);
    CHECK(f.tf.selectedText().empty());
}

TEST_CASE("a TextField's double click is the event's click count") {
    Fixture f("hello big world");
    const wb::Vec2 onBig{kContentX + kCell * 7 + 1, f.midY()};
    const auto press = [&](int clicks, PointerType t = PointerType::Mouse) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, t, onBig, 0, 0, clicks});
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, t, onBig});
        f.ctx.update(0);
    };
    SUBCASE("two single clicks at one instant select nothing") {
        for (const PointerType t : {PointerType::Mouse, PointerType::Pen}) {
            press(1, t);
            press(1, t);
            CHECK(f.tf.hasFocus());
            CHECK(f.tf.selectedText().empty());
            CHECK(f.tf.caret() == 7);
        }
    }
    SUBCASE("uncounted presses follow the Context's interval") {
        press(0);
        f.ctx.update(0.45);
        press(0);
        CHECK(f.tf.selectedText() == "big");
        f.ctx.setDoubleClickInterval(0.2);
        f.ctx.update(1);
        press(0);
        f.ctx.update(0.3);
        press(0);
        CHECK(f.tf.selectedText().empty());
    }
    SUBCASE("a platform's count is kept, however slow") {
        press(1);
        f.ctx.update(2);
        press(2);
        CHECK(f.tf.selectedText() == "big");
    }
    SUBCASE("a third click places the caret and a fourth selects the word again") {
        for (const int clicks : {1, 2, 3, 4}) {
            press(clicks);
            CHECK(f.tf.selectedText() == (clicks % 2 == 0 ? "big" : ""));
        }
    }
    SUBCASE("a pen's double click") {
        press(1, PointerType::Pen);
        press(2, PointerType::Pen);
        CHECK(f.tf.selectedText() == "big");
    }
    SUBCASE("a touch double tap places the caret") {
        press(1);  // focused
        press(1, PointerType::Touch);
        press(2, PointerType::Touch);
        CHECK(f.tf.selectedText().empty());
        CHECK(f.tf.caret() == 7);
    }
    SUBCASE("a drag that begins with a double click keeps the word") {
        press(1);
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, onBig, 0, 0, 2});
        f.ptr(PointerAction::Move, {kContentX + kCell * 14, onBig.y});
        CHECK(f.tf.selectedText() == "big");
        CHECK_FALSE(f.ctx.dragActive());
        f.ptr(PointerAction::Up, {kContentX + kCell * 14, onBig.y});
        CHECK(f.tf.selectedText() == "big");
    }
}

TEST_CASE("a TextField's double click is two presses in it, near each other") {
    Fixture f("hello big world");
    auto& next = f.col.add<wb::TextField>();
    next.setText("other text here");
    next.layout().crossAlign = wb::Align::Start;
    f.ctx.update(0);
    const float x = kContentX + kCell * 7 + 1;
    // Counted by a platform (0: by the window).
    const auto press = [&](wb::Widget& in, float at, int clicks) {
        const wb::Vec2 p{at, in.bounds().center().y};
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, 0, 0, clicks});
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p});
        f.ctx.update(0);
    };
    SUBCASE("the first press in a field after one in its neighbour") {
        press(f.tf, x, 1);
        press(next, x, 2);
        CHECK(next.hasFocus());
        CHECK(next.selectedText().empty());
        CHECK(next.caret() == 7);
        press(next, x, 3);  // the second one here
        CHECK(next.selectedText() == "text");
        press(f.tf, x, 4);
        CHECK(f.tf.selectedText().empty());
    }
    SUBCASE("a neighbour's press between two") {
        f.tf.focus();
        press(f.tf, x, 1);
        press(f.other, x, 2);
        press(f.tf, x, 3);
        CHECK(f.tf.selectedText().empty());
        CHECK(f.tf.caret() == 7);
    }
    SUBCASE("two quick presses far apart") {
        press(f.tf, kContentX + kCell * 2, 1);
        press(f.tf, x, 2);
        CHECK(f.tf.selectedText().empty());
        CHECK(f.tf.caret() == 7);
        press(f.tf, x, 3);
        CHECK(f.tf.selectedText() == "big");
    }
    SUBCASE("two presses a little apart") {
        press(f.tf, x, 1);
        press(f.tf, x + 3, 2);
        CHECK(f.tf.selectedText() == "big");
    }
}

TEST_CASE("Tab focus selects all and a click does not") {
    Fixture f("hello");
    f.other.focus();
    f.key(Key::Tab, {.shift = true});
    REQUIRE(f.tf.hasFocus());
    CHECK(f.tf.selectedText() == "hello");
    f.other.focus();
    f.ctx.update(1);
    f.click(kContentX + kCell * 2);
    CHECK(f.tf.hasFocus());
    CHECK(f.tf.selectedText().empty());
    CHECK(f.tf.caret() == 2);
}

TEST_CASE("the text scrolls to keep the caret visible") {
    Fixture f(std::string(100, 'a'));
    f.focusByClick();
    auto area = f.tf.textInputArea();
    REQUIRE(area);
    CHECK(area->rect.w == doctest::Approx(160));
    CHECK(f.tf.caret() == 100);
    CHECK(area->cursorX >= 0);
    CHECK(area->cursorX <= area->rect.w);
    CHECK(area->cursorX == doctest::Approx(159));  // the 1-wide caret's right edge on the box's
    f.key(Key::Home);
    area = f.tf.textInputArea();
    CHECK(area->cursorX == doctest::Approx(0));
    // Scrolled back to 0: a click maps to the stops from the start again.
    f.ctx.update(1);
    f.click(kContentX + kCell * 3);
    CHECK(f.tf.caret() == 3);
    // Deleting the text scrolls back too.
    f.key(Key::End);
    f.key(Key::A, ctrl());
    f.key(Key::Backspace);
    CHECK(f.tf.textInputArea()->cursorX == doctest::Approx(0));
}

TEST_CASE("the caret blinks every 0.53 s while focused and shows again on input") {
    Fixture f("ab");
    CHECK_FALSE(caretQuad(f));  // not focused: no caret
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    f.focusByClick();
    CHECK(caretQuad(f));
    CHECK(*f.ctx.timeUntilNextTimer() == doctest::Approx(0.53));
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(0.53);
    CHECK(f.ctx.needsRedraw());
    CHECK_FALSE(caretQuad(f));
    f.ctx.update(0.53);
    CHECK(caretQuad(f));
    f.ctx.update(0.53);
    CHECK_FALSE(caretQuad(f));
    f.type("c");
    CHECK(caretQuad(f));
    CHECK(*f.ctx.timeUntilNextTimer() == doctest::Approx(0.53));
    f.ctx.update(0.53);
    CHECK_FALSE(caretQuad(f));
    f.key(Key::Left);  // caret movement shows it too
    CHECK(caretQuad(f));
    // Blurring stops the blink.
    f.other.focus();
    CHECK_FALSE(caretQuad(f));
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
}

TEST_CASE("the caret quad is snapped to physical pixels") {
    Fixture f("ab");
    f.ctx.setUserScale(1.3f);
    f.ctx.update(0);
    f.focusByClick();
    f.key(Key::Left);
    REQUIRE(f.tf.caret() == 1);
    const auto q = caretQuad(f);
    REQUIRE(q);
    // The text origin (content x 8) snaps to round(10.4) = 10 px and the stop (8.4) is offset by
    // round(10.92) = 11 px, as Painter::glyphRun places glyphs. Unsnapped it would be 21.32.
    CHECK(q->x == doctest::Approx(21).epsilon(1e-5));
    CHECK(q->w == doctest::Approx(1).epsilon(1e-5));
    CHECK(std::abs(q->y - std::round(q->y)) < 1e-3f);
    CHECK(std::abs(q->h - std::round(q->h)) < 1e-3f);
}

TEST_CASE("a password TextField asks the platform for a password keyboard, also when switched while focused") {
    using wb::TextInputKind;
    using wb::TextInputOptions;
    Fixture f("t");
    auto& secret = f.col.add<wb::TextField>();
    secret.setPassword(true);
    CHECK(secret.textInputOptions() == TextInputOptions{.kind = TextInputKind::Password, .autocorrect = false});
    CHECK(f.tf.textInputOptions() == TextInputOptions{});
    f.ctx.update(0);
    f.tf.focus();
    REQUIRE(f.platform.textInputOptions.size() == 1);
    CHECK(f.platform.textInputOptions.back() == TextInputOptions{});
    // Between two text-input widgets with other options: the new options are sent.
    secret.focus();
    REQUIRE(f.platform.textInputOptions.size() == 2);
    CHECK(f.platform.textInputOptions.back() == secret.textInputOptions());
    // The same options again send nothing.
    secret.setPassword(true);
    CHECK(f.platform.textInputOptions.size() == 2);
    // Switched while focused: sent at once.
    secret.setPassword(false);
    REQUIRE(f.platform.textInputOptions.size() == 3);
    CHECK(f.platform.textInputOptions.back() == TextInputOptions{});
    // Unfocused: nothing is sent; leaving text input stops it.
    f.tf.setPassword(true);
    CHECK(f.platform.textInputOptions.size() == 3);
    f.other.focus();
    REQUIRE(f.platform.textInputOptions.size() == 4);
    CHECK_FALSE(f.platform.textInputOptions.back());
}

TEST_CASE("focusing a TextField starts text input and a disabled one ignores text") {
    Fixture f("t");
    f.focusByClick();
    using Calls = std::vector<std::pair<wb::WindowId, bool>>;
    CHECK(f.platform.textInput == Calls{{f.win.id(), true}});
    CHECK(f.tf.acceptsTextInput());
    f.tf.setEnabled(false);
    CHECK_FALSE(f.tf.acceptsTextInput());
    CHECK_FALSE(f.tf.hasFocus());
    CHECK(f.platform.textInput == Calls{{f.win.id(), true}, {f.win.id(), false}});
    f.focusByClick();
    CHECK_FALSE(f.tf.hasFocus());
    f.type("x");
    f.key(Key::Backspace);
    CHECK(f.tf.text() == "t");
    CHECK(f.changes.empty());
    CHECK(f.platform.textInput.size() == 2);
}

TEST_CASE("hovering a TextField sets the IBeam cursor and leaving restores Arrow") {
    Fixture f("t");
    using C = wb::PlatformBackend::Cursor;
    f.ptr(PointerAction::Move, {20, f.midY()});
    CHECK(f.platform.cursor == C::IBeam);
    f.ptr(PointerAction::Move, {20, f.other.bounds().center().y});
    CHECK(f.platform.cursor == C::Arrow);
    f.ptr(PointerAction::Move, {20, f.midY()});
    CHECK(f.platform.cursor == C::IBeam);
    f.ptr(PointerAction::Leave, {20, f.midY()});
    CHECK(f.platform.cursor == C::Arrow);
    // Touch never sets the cursor.
    f.ptr(PointerAction::Down, {20, f.midY()}, PointerType::Touch, 3);
    CHECK(f.platform.cursor == C::Arrow);
    f.ptr(PointerAction::Up, {20, f.midY()}, PointerType::Touch, 3);
    // Hiding the hovered field restores Arrow.
    f.ptr(PointerAction::Move, {20, f.midY()});
    REQUIRE(f.platform.cursor == C::IBeam);
    f.tf.setVisible(false);
    CHECK(f.platform.cursor == C::Arrow);
}

TEST_CASE("Escape, Tab, Up and Down are not consumed") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    ctx.setAppleModifiers(false);  // Ctrl is Primary
    auto& win = ctx.createWindow({.size{400, 200}});
    auto& sink = win.root().add<KeySink>();
    auto& tf = sink.add<wb::TextField>("abc");
    auto& next = sink.add<wb::Button>("next");
    ctx.update(0);
    // Refocused before each key: an unconsumed Up or Down moves focus spatially.
    auto key = [&](Key k) {
        tf.focus();
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true});
        ctx.update(0);
    };
    for (Key k : {Key::Escape, Key::Up, Key::Down, Key::PageUp, Key::PageDown, Key::Left, Key::Right,
                  Key::Home, Key::End, Key::Backspace, Key::Delete, Key::Enter, Key::Space})
        key(k);
    CHECK(sink.keys == std::vector<Key>{Key::Escape, Key::Up, Key::Down, Key::PageUp, Key::PageDown});
    key(Key::Tab);
    CHECK(sink.keys.back() == Key::Tab);
    CHECK(next.hasFocus());
}

TEST_CASE("destroying a focused TextField cancels its caret timer") {
    Fixture f("abc");
    f.focusByClick();
    REQUIRE(f.ctx.timeUntilNextTimer());
    f.tf.remove();
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    f.ctx.update(1);  // a stale timer would run on the freed field (ASan)
    f.ctx.update(1);
}

TEST_CASE("destroying a focused TextField from its own changed handler cancels its caret timer") {
    Fixture f("abc");
    f.tf.onChange([&](const std::string&) { f.tf.remove(); });
    f.focusByClick();
    f.type("d");  // the removal is deferred to the end of the event
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    f.ctx.update(1);
}

TEST_CASE("hiding, disabling or blurring a focused TextField cancels its caret timer") {
    Fixture f("abc");
    f.focusByClick();
    REQUIRE(f.ctx.timeUntilNextTimer());
    f.col.setVisible(false);  // an ancestor
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    f.col.setVisible(true);
    f.ctx.update(1);
    f.focusByClick();
    REQUIRE(f.ctx.timeUntilNextTimer());
    f.tf.setEnabled(false);
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    f.tf.setEnabled(true);
    f.focusByClick();
    REQUIRE(f.ctx.timeUntilNextTimer());
    f.tf.blurred.clear();  // the public signal plays no part
    f.tf.focused.clear();
    f.other.focus();
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    f.ctx.update(1);
}

TEST_CASE("destroying the window with a focused TextField leaves no timer") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 200}});
    auto& tf = win.root().add<wb::TextField>("abc");
    ctx.update(0);
    tf.focus();
    REQUIRE(ctx.timeUntilNextTimer());
    ctx.destroyWindow(win);
    CHECK_FALSE(ctx.timeUntilNextTimer());
    ctx.update(1);
}

TEST_CASE("a touch drag on an unfocused TextField in a ScrollArea pans") {
    ScrollFixture f;
    const float y = f.tf.bounds().center().y;
    f.ptr(PointerAction::Down, {20, y});
    CHECK(f.tf.hasFocus());  // focused on Down (the keyboard shows: Layer 4 keyboard avoidance)
    f.ptr(PointerAction::Move, {60, y - 4});
    f.ptr(PointerAction::Move, {100, y - 30});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(30));
    CHECK(f.tf.selectedText().empty());
    f.ptr(PointerAction::Up, {100, y - 30});
    CHECK(f.tf.selectedText().empty());
}

TEST_CASE("a touch drag on a focused TextField moves the caret without selecting or panning") {
    ScrollFixture f;
    const float y = f.tf.bounds().center().y;
    f.tap({20, y});
    REQUIRE(f.tf.hasFocus());
    // The tap that focused it placed the caret on release: x 20 is 12 into the content box.
    CHECK(f.tf.caret() == 1);
    f.ctx.update(1);
    f.ptr(PointerAction::Down, {kContentX + kCell * 2, y});
    CHECK(f.tf.caret() == 2);
    f.ptr(PointerAction::Move, {kContentX + kCell * 5, y - 30});
    CHECK(f.tf.caret() == 5);
    CHECK(f.tf.anchor() == 5);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    f.ptr(PointerAction::Move, {kContentX + kCell * 7, y - 60});
    CHECK(f.tf.caret() == 7);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    f.ptr(PointerAction::Up, {kContentX + kCell * 7, y - 60});
    CHECK(f.tf.selectedText().empty());
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    // The next touch drag starting off the field pans again.
    f.ptr(PointerAction::Down, {20, 80});
    f.ptr(PointerAction::Move, {20, 50});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(30));
    f.ptr(PointerAction::Up, {20, 50});
}

// Ruling N4: Tab focus (focus visible) does not arm the "this Down focused me" flag, so the field
// counts as focused before the touch, and the drag moves the caret.
TEST_CASE("after Tab focus a touch drag on the TextField moves the caret and does not pan") {
    ScrollFixture f;
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Tab, true});
    f.ctx.update(0);
    REQUIRE(f.tf.hasFocus());
    REQUIRE(f.tf.selectedText() == "hello world");
    const float y = f.tf.bounds().center().y;
    f.ptr(PointerAction::Down, {kContentX + kCell * 3, y});
    f.ptr(PointerAction::Move, {kContentX + kCell * 6, y - 30});
    CHECK(f.tf.caret() == 6);
    CHECK(f.tf.selectedText().empty());
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    f.ptr(PointerAction::Up, {kContentX + kCell * 6, y - 30});
}

TEST_CASE("a programmatically focused TextField pans on the first touch drag and is not stale after") {
    ScrollFixture f;
    f.tf.focus();  // focus not visible: treated like a focus given by this Down
    const float y = f.tf.bounds().center().y;
    f.ptr(PointerAction::Down, {20, y});
    f.ptr(PointerAction::Move, {20, y - 30});
    CHECK(f.sa.scrollOffset().y == doctest::Approx(30));
    f.ptr(PointerAction::Up, {20, y - 30});
    // Cleared on that Down: the next drag on the still-focused field moves the caret.
    f.sa.setScrollOffset({0, 0});
    f.ctx.update(0);
    const float y2 = f.tf.bounds().center().y;
    f.ptr(PointerAction::Down, {kContentX + kCell * 2, y2});
    f.ptr(PointerAction::Move, {kContentX + kCell * 4, y2 - 30});
    CHECK(f.tf.caret() == 4);
    CHECK(f.sa.scrollOffset().y == doctest::Approx(0));
    f.ptr(PointerAction::Up, {kContentX + kCell * 4, y2 - 30});
}

TEST_CASE("TextField built-in style follows hover, focus and disabled") {
    Fixture f("t");
    const auto& p = f.tf.theme().tokens().palette;
    CHECK(f.tf.style().background == p.background);
    CHECK(f.tf.style().border == p.border);
    CHECK(f.tf.style().borderWidth == 1.f);
    f.focusByClick();
    f.ctx.update(1);  // past the transition
    CHECK(f.tf.style().border == p.primary);
    f.tf.setEnabled(false);
    f.ctx.update(1);
    CHECK(f.tf.style().foreground == p.textMuted);
}

TEST_CASE("the placeholder shows in textMuted while the text is empty") {
    Fixture f;
    f.tf.setPlaceholder("Search");
    f.ctx.update(0);
    const wb::Color muted = f.tf.theme().tokens().palette.textMuted;
    CHECK(glyphVertices(f.ctx.paintWindow(f.win), muted) == 6 * 6);  // six glyph quads, 6 indices each
    f.type("x");  // not focused: ignored
    CHECK(f.tf.text().empty());
    f.focusByClick();
    CHECK(glyphVertices(f.ctx.paintWindow(f.win), muted) == 6 * 6);  // still empty while focused
    f.type("x");
    CHECK(glyphVertices(f.ctx.paintWindow(f.win), muted) == 0);
    // "x", plus the Button's "other" in the same text colour.
    CHECK(glyphVertices(f.ctx.paintWindow(f.win), f.tf.style().foreground) == (1 + 5) * 6);
}

TEST_CASE("the selection and placeholder colours come from the parts selection and placeholder") {
    Fixture f;
    auto th = std::make_shared<wb::Theme>(*wb::themes::dark());
    const wb::Color kSel{10, 200, 30, 255}, kHint{200, 20, 120, 255};
    th->rule({"TextField", "", {}, "selection"}, {.background = kSel});
    th->rule({"TextField", "", {}, "placeholder"}, {.foreground = kHint});
    f.ctx.setTheme(th);
    f.tf.setPlaceholder("Search");
    f.ctx.update(0);
    CHECK(glyphVertices(f.ctx.paintWindow(f.win), kHint) == 6 * 6);
    f.tf.setText("abc");
    f.tf.setSelection(0, 2);
    f.ctx.update(0);
    const auto sel = solidRects(f.ctx.paintWindow(f.win), kSel);
    REQUIRE(sel.size() == 1);
    CHECK(sel[0].w == doctest::Approx(2 * kCell));
}

TEST_CASE("without a platform, copy, cut and paste change nothing") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 200}});
    auto& tf = win.root().add<wb::TextField>("hello");
    std::vector<std::string> changes;
    tf.onChange([&](const std::string& s) { changes.push_back(s); });
    ctx.update(0);
    tf.focus();
    tf.selectAll();
    for (Key k : {Key::C, Key::X, Key::V}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, ctrl()});
        ctx.update(0);
    }
    CHECK(tf.text() == "hello");
    CHECK(tf.selectedText() == "hello");
    CHECK(changes.empty());
}

TEST_CASE("tabs become spaces and other control characters are dropped") {
    Fixture f;
    f.tf.setText("a\tb\x01" "c\x7F" "d\xC2\x85" "e");
    CHECK(f.tf.text() == "a bcde");
    f.focusByClick();
    f.platform.clipboard = "\t\x1B[x";
    f.key(Key::V, ctrl());
    CHECK(f.tf.text() == "a bcde [x");
    f.type("\x07y");
    CHECK(f.tf.text() == "a bcde [xy");
}

TEST_CASE("typing in a click-focused field does not show the focus ring") {
    Fixture f("ab");
    f.focusByClick();
    REQUIRE(f.tf.hasFocus());
    for (Key k : {Key::Space, Key::Left, Key::Right, Key::Enter}) {
        f.key(k);
        CHECK_FALSE(f.win.focusVisible());
    }
    f.key(Key::Tab);  // navigation still shows it
    CHECK(f.other.hasFocus());
    CHECK(f.win.focusVisible());
}

TEST_CASE("pasting nothing or the selected text itself is no edit") {
    Fixture f("abc");
    f.focusByClick();
    f.tf.setSelection(0, 2);
    f.platform.clipboard = "";
    f.key(Key::V, ctrl());
    CHECK(f.tf.text() == "abc");
    CHECK(f.tf.selectedText() == "ab");
    f.platform.clipboard = "ab";
    f.key(Key::V, ctrl());
    CHECK(f.tf.text() == "abc");
    CHECK(f.tf.caret() == 2);
    CHECK(f.tf.anchor() == 2);
    CHECK(f.changes.empty());
    f.key(Key::Z, ctrl());  // nothing to undo
    CHECK(f.tf.text() == "abc");
}

TEST_CASE("a repeated Enter does not submit again") {
    Fixture f("go");
    int submits = 0;
    f.tf.onSubmit([&](const std::string&) { ++submits; });
    f.focusByClick();
    f.key(Key::Enter);
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Enter, true, true});
    f.ctx.update(0);
    CHECK(submits == 1);
}

TEST_CASE("shortcuts with Alt held (AltGr) do nothing") {
    Fixture f("abc");
    f.focusByClick();
    f.platform.clipboard = "zz";
    const wb::Modifiers altGr{.ctrl = true, .alt = true};
    for (Key k : {Key::A, Key::V, Key::X, Key::Z}) f.key(k, altGr);
    CHECK(f.tf.text() == "abc");
    CHECK(f.tf.selectedText().empty());
    CHECK(f.changes.empty());
}

namespace {
// Caret stops at every code point except before U+1161 (a Hangul vowel jamo) that follows a
// leading consonant U+1100: the two form one cluster.
struct JamoFont : wb::MonoTestFont {
    std::vector<wb::CaretStop> caretStops(std::string_view s, std::string_view family, float size,
                                          float scale) override {
        auto all = MonoTestFont::caretStops(s, family, size, scale);
        std::vector<wb::CaretStop> out;
        for (const auto& st : all)
            if (!(st.byte >= 3 && s.substr(st.byte, 3) == "\xE1\x85\xA1" &&
                  s.substr(st.byte - 3, 3) == "\xE1\x84\x80"))
                out.push_back(st);
        return out;
    }
};
}  // namespace

TEST_CASE("the caret is snapped to a stop after a deletion joins two clusters") {
    Fixture f;
    f.ctx.setFontProvider(std::make_unique<JamoFont>());
    f.tf.setText("\xE1\x84\x80" "a" "\xE1\x85\xA1");  // L, a, V: four stops
    f.focusByClick();
    f.tf.setSelection(3, 3);  // after L
    f.key(Key::Delete);       // L V: one cluster, stops 0 and 6
    CHECK(f.tf.text() == "\xE1\x84\x80\xE1\x85\xA1");
    CHECK(f.tf.caret() == 0);
    CHECK(f.tf.anchor() == 0);
}

TEST_CASE("the text is clipped to the content box") {
    Fixture f(std::string(40, 'w'));
    f.ctx.update(0);
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    const float s = f.ctx.userScale() * f.win.dpiScale();
    const wb::Rect content = f.tf.bounds().inset(f.tf.style().padding);
    const std::uint32_t fg = f.tf.style().foreground.packABGR();
    bool sawText = false;
    for (const auto& cmd : dl.commands) {
        if (cmd.effect == wb::Effect::Solid || cmd.effect == wb::Effect::Shadow) continue;
        bool ours = false;
        for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i)
            ours |= dl.vertices[dl.indices[i]].color == fg && dl.vertices[dl.indices[i]].pos.y < (content.y + content.h) * s;
        if (!ours) continue;
        sawText = true;
        CHECK(cmd.clip.x >= content.x * s - 0.01f);
        CHECK(cmd.clip.x + cmd.clip.w <= (content.x + content.w) * s + 0.01f);
    }
    CHECK(sawText);
}

TEST_CASE("a tap on a second text field asks the platform for text input again") {
    Fixture f;
    auto& second = f.col.add<wb::TextField>();
    second.layout().crossAlign = wb::Align::Start;
    f.ctx.update(0);
    f.focusByClick();
    REQUIRE(f.platform.textInput.size() == 1);
    const wb::Vec2 at = second.bounds().center();
    f.ptr(PointerAction::Down, at);
    f.ptr(PointerAction::Up, at);
    REQUIRE(second.hasFocus());
    CHECK(f.platform.textInput.size() == 2);
    CHECK(f.platform.textInput.back().second);
}

namespace {
// Reserves 20 on the left and 30 on the right inside the padding (a prefix and an arrow).
struct ReservingField : wb::TextField {
    using wb::TextField::TextField;

protected:
    wb::Insets reservedInsets() const override { return {20, 0, 30, 0}; }
};

// Records every string it shapes.
struct RecordingFont : wb::MonoTestFont {
    std::vector<std::string>* shaped = nullptr;
    wb::GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                       const wb::TextOptions& opts) override {
        if (shaped) shaped->emplace_back(utf8);
        return MonoTestFont::shape(utf8, family, size, scale, opts);
    }
};

const std::string kBullet = "\xE2\x80\xA2";  // U+2022
}  // namespace

TEST_CASE("reservedInsets narrows the text box") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    ctx.setAppleModifiers(false);  // Ctrl is Primary
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::TextField& plain = col.add<wb::TextField>("abcdef");
    ReservingField& tf = col.add<ReservingField>("abcdef");
    plain.layout().crossAlign = wb::Align::Start;
    tf.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(tf.measure({400, 200}).w == doctest::Approx(plain.measure({400, 200}).w + 50));
    CHECK(tf.bounds().w == doctest::Approx(plain.bounds().w + 50));
    const float y = tf.bounds().center().y;
    auto click = [&](float x) {
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, {x, y}, 0, 0});
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, {x, y}, 0, 0});
        ctx.update(1);  // never a double click
    };
    // The caret starts at the end; a click 5 units inside the left border puts it at 0.
    click(tf.bounds().x + 5);
    REQUIRE(tf.hasFocus());
    CHECK(tf.caret() == 0);
    // Hit-testing measures from the reduced box: 2 cells past its left edge is stop 2.
    click(tf.bounds().x + kContentX + 20 + kCell * 2 + 1);
    CHECK(tf.caret() == 2);
    const auto area = tf.textInputArea();
    REQUIRE(area);
    CHECK(area->rect.x == doctest::Approx(tf.bounds().x + kContentX + 20));
    CHECK(area->rect.w == doctest::Approx(160));
    const auto plainArea = plain.textInputArea();
    REQUIRE(plainArea);
    CHECK(area->rect.x == doctest::Approx(plainArea->rect.x + 20));
}

TEST_CASE("a password field shows bullets and copies nothing") {
    Fixture f("abc");
    std::vector<std::string> shaped;
    auto font = std::make_unique<RecordingFont>();
    font->shaped = &shaped;
    f.ctx.setFontProvider(std::move(font));
    CHECK(!f.tf.password());
    f.tf.setPassword(true);
    CHECK(f.tf.password());
    f.ctx.update(0);
    f.ctx.paintWindow(f.win);
    CHECK(std::find(shaped.begin(), shaped.end(), kBullet + kBullet + kBullet) != shaped.end());
    CHECK(std::find(shaped.begin(), shaped.end(), "abc") == shaped.end());
    f.focusByClick();
    f.tf.selectAll();
    CHECK(f.tf.selectedText() == "abc");  // the real text
    // Shortcut+C copies nothing; Shortcut+X removes nothing (consumed: next test case).
    f.key(Key::C, ctrl());
    CHECK(f.platform.clipboard.empty());
    f.key(Key::X, ctrl());
    CHECK(f.platform.clipboard.empty());
    CHECK(f.tf.text() == "abc");
    CHECK(f.changes.empty());
    // Hit-testing uses the bullets (one cell each in the test font).
    f.ctx.update(1);
    f.click(kContentX + kCell * 2 + 1);
    CHECK(f.tf.caret() == 2);
}

TEST_CASE("a password field consumes Shortcut+C and Shortcut+X") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    ctx.setAppleModifiers(false);  // Ctrl is Primary
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    KeySink& sink = win.root().add<KeySink>();
    wb::TextField& tf = sink.add<wb::TextField>("abc");
    tf.setPassword(true);
    ctx.update(0);
    tf.focus();
    tf.selectAll();
    for (Key k : {Key::C, Key::X}) ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, ctrl()});
    ctx.update(0);
    CHECK(sink.keys.empty());
    CHECK(platform.clipboard.empty());
    CHECK(tf.text() == "abc");
    // Undo is kept: typing then Shortcut+Z restores the text.
    ctx.queueEvent(win.id(), wb::TextInputEvent{"d"});
    ctx.update(0);
    CHECK(tf.text() == "d");
    ctx.queueEvent(win.id(), wb::KeyEvent{Key::Z, true, false, ctrl()});
    ctx.update(0);
    CHECK(tf.text() == "abc");
}

TEST_CASE("a password field masks the preedit too") {
    Fixture f("ab");
    std::vector<std::string> shaped;
    auto font = std::make_unique<RecordingFont>();
    font->shaped = &shaped;
    f.ctx.setFontProvider(std::move(font));
    f.tf.setPassword(true);
    f.focusByClick();
    f.ctx.queueEvent(f.win.id(), wb::TextEditingEvent{"xyz", -1, -1});
    f.ctx.update(0);
    shaped.clear();
    f.ctx.paintWindow(f.win);
    std::string five;
    for (int i = 0; i < 5; ++i) five += kBullet;
    CHECK(std::find(shaped.begin(), shaped.end(), five) != shaped.end());
    for (const std::string& s : shaped) CHECK(s.find_first_of("abxyz") == std::string::npos);
    // The caret rect sits after the five bullets.
    const auto area = f.tf.textInputArea();
    REQUIRE(area);
    CHECK(area->cursorX == doctest::Approx(kCell * 5));
}

TEST_CASE("a password field's double click selects all") {
    Fixture f("hello big world");
    f.tf.setPassword(true);
    f.ctx.update(0);
    const float onBig = kContentX + kCell * 7 + 1;
    f.click(onBig);
    f.click(onBig + 2);
    CHECK(f.tf.selectedText() == "hello big world");
    // Word movement does not reveal the words either: it goes to the ends.
    f.key(Key::Left, {});
    f.key(Key::Right, ctrl());
    CHECK(f.tf.caret() == f.tf.text().size());
    f.key(Key::Left, ctrl());
    CHECK(f.tf.caret() == 0);
    // Word deletion deletes to the ends.
    f.tf.setSelection(9, 9);  // after "hello big"
    f.key(Key::Delete, ctrl());
    CHECK(f.tf.text() == "hello big");
    f.tf.setSelection(5, 5);
    f.key(Key::Backspace, ctrl());
    CHECK(f.tf.text() == " big");
    CHECK(f.tf.caret() == 0);
    f.tf.setText("hello big world");
    // Turning it off restores the real text's word selection.
    f.tf.setPassword(false);
    f.ctx.update(1);
    f.click(onBig);
    f.click(onBig + 2);
    CHECK(f.tf.selectedText() == "big");
}

// ---- committed ---------------------------------------------------------------------------------

namespace {

// Fixture, recording what it commits and submits, in order.
struct CommitFixture : Fixture {
    std::vector<std::string> log;

    explicit CommitFixture(std::string text = {}) : Fixture(std::move(text)) {
        tf.onCommit([this](const std::string& s) { log.push_back("commit:" + s); })
            .onSubmit([this](const std::string& s) { log.push_back("submit:" + s); });
    }
    void focusField() {
        tf.focus();
        tf.setSelection(tf.text().size(), tf.text().size());
        ctx.update(0);
        REQUIRE(tf.hasFocus());
    }
    void leave() {
        other.focus();
        ctx.update(0);
    }
};

using Log = std::vector<std::string>;

}  // namespace

TEST_CASE("Enter emits committed, when the text differs, and then submitted") {
    CommitFixture f("a");
    f.focusField();
    f.key(Key::Enter);
    CHECK(f.log == Log{"submit:a"});
    f.type("b");
    CHECK(f.log.size() == 1);
    f.key(Key::Enter);
    f.key(Key::Enter);
    CHECK(f.log == Log{"submit:a", "commit:ab", "submit:ab", "submit:ab"});
}

TEST_CASE("Enter then blur commits once") {
    CommitFixture f;
    f.focusField();
    f.type("x");
    SUBCASE("the focus moved by the app") {
        f.key(Key::Enter);
        f.leave();
    }
    SUBCASE("ReturnAction::Next") {
        f.tf.setReturnAction(wb::ReturnAction::Next);
        f.key(Key::Enter);
    }
    SUBCASE("ReturnAction::Done") {
        f.tf.setReturnAction(wb::ReturnAction::Done);
        f.key(Key::Enter);
    }
    CHECK_FALSE(f.tf.hasFocus());
    CHECK(f.log == Log{"commit:x", "submit:x"});
}

TEST_CASE("a blur commits in the update it happens in, and only once") {
    CommitFixture f;
    f.focusField();
    f.type("x");
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Tab, true, false, {}});
    f.ctx.update(0);
    CHECK_FALSE(f.tf.hasFocus());
    CHECK(f.log == Log{"commit:x"});
    f.focusField();
    f.leave();
    CHECK(f.log.size() == 1);
    // No user code inside the focus change itself.
    f.focusField();
    f.type("y");
    f.other.focus();
    CHECK(f.log.size() == 1);
    f.ctx.update(0);
    CHECK(f.log == Log{"commit:x", "commit:xy"});
}

TEST_CASE("the focus back before the layout goes on with the edit") {
    CommitFixture f;
    f.focusField();
    f.type("x");
    f.other.focus();
    f.tf.focus();
    f.ctx.update(0);
    CHECK(f.log.empty());
    f.leave();
    CHECK(f.log == Log{"commit:x"});
}

TEST_CASE("an edit undone back to the last commit commits nothing") {
    CommitFixture f("a");
    f.focusField();
    f.type("b");
    SUBCASE("undo") { f.key(Key::Z, ctrl()); }
    SUBCASE("Backspace") { f.key(Key::Backspace); }
    REQUIRE(f.tf.text() == "a");
    f.leave();
    CHECK(f.log.empty());
    f.focusField();
    f.key(Key::Enter);
    CHECK(f.log == Log{"submit:a"});
}

TEST_CASE("text set from code is no edit to commit") {
    CommitFixture f("a");
    f.focusField();
    f.type("b");
    f.tf.setText("c");
    f.leave();
    CHECK(f.log.empty());
    f.focusField();
    f.type("d");
    f.other.focus();
    f.tf.setText("e");  // before the blur's commit
    f.ctx.update(0);
    CHECK(f.log.empty());
    f.focusField();
    f.key(Key::Backspace);
    f.leave();
    CHECK(f.log == Log{"commit:"});
}

TEST_CASE("a read-only field commits nothing") {
    CommitFixture f;
    f.focusField();
    f.type("x");
    f.tf.setReadOnly(true);
    f.key(Key::Enter);
    f.leave();
    CHECK(f.log == Log{"submit:x"});
    CHECK(f.tf.text() == "x");
}

TEST_CASE("setText inside committed is the new baseline") {
    CommitFixture f;
    f.tf.onCommit([&](const std::string& s) { f.tf.setText("[" + s + "]"); });
    f.focusField();
    f.type("x");
    SUBCASE("Enter, and submitted has the new text") {
        f.key(Key::Enter);
        CHECK(f.log == Log{"commit:x", "submit:[x]"});
        f.leave();
        CHECK(f.log.size() == 2);
    }
    SUBCASE("blur") {
        f.leave();
        f.focusField();
        f.leave();
        CHECK(f.log == Log{"commit:x"});
    }
    CHECK(f.tf.text() == "[x]");
}

TEST_CASE("committed may remove the field, and submitted then doesn't fire") {
    enum class End { Enter, DirectEnter, Blur };
    for (const bool parent : {false, true})
        for (const End end : {End::Enter, End::DirectEnter, End::Blur}) {
            CAPTURE(parent);
            CAPTURE(static_cast<int>(end));
            CommitFixture f;
            bool gone = false;
            f.tf.destroyed.connect([&] { gone = true; });
            f.tf.onCommit([&](const std::string&) {
                if (parent) f.col.remove();
                else f.tf.remove();
            });
            f.focusField();
            f.type("x");
            switch (end) {
            case End::Enter: f.key(Key::Enter); break;
            case End::DirectEnter: f.tf.handleEvent(wb::KeyEvent{Key::Enter, true, false, {}}); break;
            case End::Blur:
                f.win.clearFocus();
                f.ctx.update(0);
                break;
            }
            CHECK(gone);
            CHECK(f.log == Log{"commit:x"});
            f.ctx.update(0);
        }
}

TEST_CASE("committed may hide or disable the field") {
    CommitFixture f;
    SUBCASE("hide") {
        f.tf.onCommit([&](const std::string&) { f.tf.setVisible(false); });
    }
    SUBCASE("disable") {
        f.tf.onCommit([&](const std::string&) { f.tf.setEnabled(false); });
    }
    f.focusField();
    f.type("x");
    f.key(Key::Enter);
    f.ctx.update(0);
    CHECK_FALSE(f.tf.hasFocus());
    CHECK(f.log == Log{"commit:x", "submit:x"});
}

TEST_CASE("a field that is removed while focused commits nothing") {
    CommitFixture f;
    f.focusField();
    f.type("x");
    f.tf.remove();
    f.ctx.update(0);
    CHECK(f.log.empty());
}

TEST_CASE("an edit without the focus commits in the next update") {
    CommitFixture f("a");
    f.platform.clipboard = "b";
    f.tf.paste();
    CHECK(f.log.empty());
    f.ctx.update(0);
    CHECK(f.log == Log{"commit:ab"});
    f.tf.undo();
    f.tf.redo();
    f.ctx.update(0);
    CHECK(f.log.size() == 1);
}

TEST_CASE("setText inside changed is part of the edit, and the tidied text commits") {
    CommitFixture f;
    f.tf.onChange([&](const std::string& s) {
        std::string upper = s;
        for (char& c : upper)
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        f.tf.setText(upper);
    });
    SUBCASE("Enter, then blur") {
        f.focusField();
        f.type("ab");
        f.type("c");
        f.key(Key::Enter);
        f.leave();
        CHECK(f.log == Log{"commit:ABC", "submit:ABC"});
    }
    SUBCASE("blur") {
        f.focusField();
        f.type("ab");
        f.leave();
        CHECK(f.log == Log{"commit:AB"});
    }
    SUBCASE("tidied back to the last commit") {
        f.tf.setText("A");
        f.focusField();
        f.key(Key::Backspace);
        f.type("a");
        REQUIRE(f.tf.text() == "A");
        f.leave();
        CHECK(f.log.empty());
    }
    SUBCASE("without the focus") {
        f.platform.clipboard = "ab";
        f.tf.paste();
        f.ctx.update(0);
        CHECK(f.log == Log{"commit:AB"});
    }
    SUBCASE("setText afterwards is the baseline again") {
        f.focusField();
        f.type("ab");
        f.tf.setText("X");
        f.leave();
        CHECK(f.log.empty());
    }
}

TEST_CASE("setText inside changed after the handler took the focus away still commits") {
    CommitFixture f("A");
    f.focusField();
    f.key(Key::Backspace);
    f.tf.onChange([&](const std::string&) {
        f.win.clearFocus();  // the text is the baseline here
        f.tf.setText("B");
    });
    f.type("A");
    f.ctx.update(0);
    CHECK(f.log == Log{"commit:B"});
}

TEST_CASE("setText inside changed: an edit command in the handler, which emits changed again") {
    CommitFixture f("a");
    f.platform.clipboard = "!";
    bool nested = false;
    bool undoes = false;
    SUBCASE("paste") {}
    SUBCASE("undo") { undoes = true; }
    f.tf.onChange([&](const std::string&) {
        if (nested) return;
        nested = true;
        if (undoes) f.tf.undo();
        else f.tf.paste();
        f.tf.setText("tidy");  // after the inner changed, still in the outer one
    });
    f.focusField();
    f.type("b");
    CHECK(f.changes.size() == 2);
    f.key(Key::Enter);
    CHECK(f.log == Log{"commit:tidy", "submit:tidy"});
    f.tf.setText("z");  // outside: the baseline
    f.leave();
    CHECK(f.log.size() == 2);
}

TEST_CASE("setText inside a committed or submitted that a changed handler causes is the baseline") {
    CommitFixture f;
    bool inSubmit = false;
    SUBCASE("committed") {}
    SUBCASE("submitted") { inSubmit = true; }
    bool entered = false;
    f.tf.onChange([&](const std::string&) {
        if (!std::exchange(entered, true)) f.tf.handleEvent(wb::KeyEvent{Key::Enter, true, false, {}});
    });
    const auto clear = [&](const std::string&) { f.tf.setText("done"); };
    if (inSubmit) f.tf.onSubmit(clear);
    else f.tf.onCommit(clear);
    f.focusField();
    f.type("x");
    REQUIRE(f.tf.text() == "done");
    const std::size_t before = f.log.size();
    f.leave();
    CHECK(f.log.size() == before);
}

TEST_CASE("a changed handler that throws leaves setText the baseline afterwards") {
    CommitFixture f;
    bool throws = true;
    f.tf.onChange([&](const std::string&) {
        if (throws) throw std::runtime_error("changed");
    });
    f.focusField();
    CHECK_THROWS_AS(f.tf.handleEvent(wb::TextInputEvent{"x"}), std::runtime_error);
    throws = false;
    f.tf.setText("code");
    f.leave();
    CHECK(f.log.empty());
}

TEST_CASE("a changed handler may set the text and remove the field") {
    for (const bool direct : {false, true}) {
        CAPTURE(direct);
        CommitFixture f;
        bool gone = false;
        f.tf.destroyed.connect([&] { gone = true; });
        f.tf.onChange([&](const std::string&) {
            f.tf.setText("tidy");
            f.tf.remove();
        });
        f.focusField();
        if (direct) f.tf.handleEvent(wb::TextInputEvent{"x"});
        else f.type("x");
        f.ctx.update(0);
        CHECK(gone);
        CHECK(f.log.empty());
    }
}

TEST_CASE("another field's setText inside changed is that field's baseline") {
    CommitFixture f;
    auto& copy = f.col.add<wb::TextField>();
    int commits = 0;
    copy.onCommit([&](const std::string&) { ++commits; });
    f.tf.onChange([&](const std::string& s) { copy.setText(s); });
    f.focusField();
    f.type("x");
    copy.focus();
    f.ctx.update(0);
    f.leave();
    CHECK(copy.text() == "x");
    CHECK(commits == 0);
    CHECK(f.log == Log{"commit:x"});
}

TEST_CASE("setText inside rejected keeps an edit that is not committed, and is the baseline without one") {
    CommitFixture f("a");
    f.tf.setMaxLength(3);
    std::string tidy = "tidy";
    f.tf.rejected.connect([&] { f.tf.setText(tidy); });
    f.focusField();
    Log want;
    SUBCASE("a trimmed paste") {
        f.platform.clipboard = "bcd";
        f.key(Key::V, ctrl());
        REQUIRE(f.changes == Log{"abc"});
        want = {"commit:tidy"};
    }
    SUBCASE("refused, after typing that is not committed") {
        f.type("b");
        f.type("c");
        f.type("d");
        want = {"commit:tidy"};
    }
    SUBCASE("tidied back to the last commit") {
        tidy = "a";
        f.type("b");
        f.type("c");
        f.type("d");
    }
    SUBCASE("refused on a field the user has not changed") {
        f.tf.setText("abc");
        f.type("d");
    }
    SUBCASE("refused after a commit") {
        f.type("b");
        f.type("c");
        f.key(Key::Enter);
        f.log.clear();
        f.type("d");
    }
    REQUIRE(f.tf.text() == tidy);
    f.leave();
    CHECK(f.log == want);
}

TEST_CASE("setText inside rejected, for an edit without the focus") {
    CommitFixture f("abc");
    f.tf.setMaxLength(3);
    f.tf.rejected.connect([&] { f.tf.setText("tidy"); });
    SUBCASE("refused: nothing of the user's") {
        f.platform.clipboard = "d";
        f.tf.paste();
        f.ctx.update(0);
        CHECK(f.log.empty());
    }
    SUBCASE("trimmed") {
        f.platform.clipboard = "xyzw";
        f.tf.selectAll();
        f.tf.paste();
        f.ctx.update(0);
        CHECK(f.log == Log{"commit:tidy"});
    }
    CHECK(f.tf.text() == "tidy");
}

TEST_CASE("setText in the feedback before rejected is the baseline") {
    CommitFixture f("a");
    f.tf.setMaxLength(2);
    const wb::ScopedConnection c = f.ctx.feedback.connect([&](wb::UiFeedback kind, wb::Widget*) {
        if (kind == wb::UiFeedback::Error) f.tf.setText("x");
    });
    f.focusField();
    f.type("b");
    f.type("c");
    REQUIRE(f.tf.text() == "x");
    f.leave();
    CHECK(f.log.empty());
}

TEST_CASE("a rejected edit inside changed: setText is still part of the outer edit") {
    CommitFixture f("a");
    f.tf.setMaxLength(2);
    f.platform.clipboard = "zzz";
    bool once = false;
    f.tf.onChange([&](const std::string&) {
        if (std::exchange(once, true)) return;
        f.tf.handleEvent(wb::KeyEvent{Key::Enter, true, false, {}});  // now nothing is uncommitted
        f.tf.paste();                                                 // full: refused
    });
    f.tf.rejected.connect([&] { f.tf.setText("q"); });
    f.focusField();
    f.type("b");
    REQUIRE(f.tf.text() == "q");
    f.leave();
    CHECK(f.log == Log{"commit:ab", "submit:ab", "commit:q"});
}

TEST_CASE("a rejected handler that throws leaves setText the baseline afterwards") {
    CommitFixture f("a");
    f.tf.setMaxLength(2);
    bool throws = true;
    f.tf.rejected.connect([&] {
        if (throws) throw std::runtime_error("rejected");
    });
    f.focusField();
    f.type("b");
    CHECK_THROWS_AS(f.tf.handleEvent(wb::TextInputEvent{"c"}), std::runtime_error);
    throws = false;
    f.tf.setText("x");
    f.leave();
    CHECK(f.log.empty());
}

TEST_CASE("a rejected handler may set the text and remove the field") {
    for (const bool direct : {false, true}) {
        CAPTURE(direct);
        CommitFixture f("a");
        f.tf.setMaxLength(2);
        bool gone = false;
        f.tf.destroyed.connect([&] { gone = true; });
        f.tf.rejected.connect([&] {
            f.tf.setText("x");
            f.tf.remove();
        });
        f.focusField();
        f.type("b");
        if (direct) f.tf.handleEvent(wb::TextInputEvent{"c"});
        else f.type("c");
        f.ctx.update(0);
        CHECK(gone);
        CHECK(f.log.empty());
    }
}
