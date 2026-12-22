#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

// IME composition (TextEditingEvent) in TextField, and the caret rectangle Window sends through
// PlatformBackend::setTextInputArea. MonoTestFont at size 14: every code point advances 8.4.

namespace {

using wb::PointerAction;
using wb::PointerType;

constexpr float kCell = 8.4f;

// A field above a Button, in a Column at the window's top-left (as in test_text_field.cpp).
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
    void send(wb::Event e) {
        ctx.queueEvent(win.id(), std::move(e));
        ctx.update(0);
    }
    void compose(std::string s, int cursor = -1, int length = -1) {
        send(wb::TextEditingEvent{std::move(s), cursor, length});
    }
    void click(float x) {
        const float y = tf.bounds().center().y;
        send(wb::PointerEvent{PointerAction::Down, PointerType::Mouse, {x, y}});
        send(wb::PointerEvent{PointerAction::Up, PointerType::Mouse, {x, y}});
    }
    // A click at the field's right end: focus, caret at the end of short text.
    void focusByClick() { click(tf.bounds().x + tf.bounds().w - 2); }
    // Glyph quads (6 indices each) in the field's text colour, the Button's "other" included.
    int glyphQuads() {
        const wb::DrawList& dl = ctx.paintWindow(win);
        const std::uint32_t packed = tf.style().foreground.packABGR();
        int n = 0;
        for (const auto& cmd : dl.commands) {
            if (cmd.effect == wb::Effect::Solid || cmd.effect == wb::Effect::Shadow) continue;
            for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i)
                n += dl.vertices[dl.indices[i]].color == packed ? 1 : 0;
        }
        return n / 6;
    }
    // Solid rects in the selection colour (the theme's primary at alpha 0x66).
    int selectionRects() {
        wb::Color sel = tf.theme().tokens().palette.primary;
        sel.a = 0x66;
        const wb::DrawList& dl = ctx.paintWindow(win);
        const std::uint32_t packed = sel.packABGR();
        int n = 0;
        for (const auto& cmd : dl.commands) {
            if (cmd.effect != wb::Effect::Solid) continue;
            for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i)
                n += dl.vertices[dl.indices[i]].color == packed ? 1 : 0;
        }
        return n;
    }
};

constexpr int kOther = 5;  // the Button's "other"

void checkArea(const wb::test::FakePlatform::TextArea& a, wb::WindowId id, wb::Rect r, float cursor) {
    CHECK(a.id == id);
    CHECK(a.rect.x == doctest::Approx(r.x));
    CHECK(a.rect.y == doctest::Approx(r.y));
    CHECK(a.rect.w == doctest::Approx(r.w));
    CHECK(a.rect.h == doctest::Approx(r.h));
    CHECK(a.cursor == doctest::Approx(cursor));
}

// A text-input widget that counts how often its textInputArea() is asked for.
struct CountingField : wb::Widget {
    mutable int queries = 0;
    bool focusable() const override { return true; }
    bool acceptsTextInput() const override { return true; }
    wb::Size measure(wb::Size) override { return {50, 20}; }
    std::optional<wb::TextInputArea> textInputArea() const override {
        ++queries;
        return wb::TextInputArea{bounds(), 0};
    }
};

}  // namespace

TEST_CASE("a TextEditingEvent shows the preedit at the caret without changing text") {
    Fixture f("ab");
    f.focusByClick();
    REQUIRE(f.tf.hasFocus());
    REQUIRE(f.glyphQuads() == 2 + kOther);
    f.compose("xyz", 1);
    CHECK(f.glyphQuads() == 2 + 3 + kOther);
    CHECK(f.tf.text() == "ab");
    CHECK(f.tf.caret() == 2);
    CHECK(f.changes.empty());
    // A new composition replaces the old one; an empty one clears it.
    f.compose("x");
    CHECK(f.glyphQuads() == 2 + 1 + kOther);
    f.compose("");
    CHECK(f.glyphQuads() == 2 + kOther);
    CHECK(f.changes.empty());
}

TEST_CASE("the composition cursor places the caret and the caret rect inside the preedit") {
    Fixture f("ab");
    f.focusByClick();
    const float caretAtEnd = f.tf.textInputArea()->cursorX;
    CHECK(caretAtEnd == doctest::Approx(2 * kCell));
    f.compose("xyz", 1);
    CHECK(f.tf.textInputArea()->cursorX == doctest::Approx(3 * kCell));
    f.compose("xyz");  // -1: at the end of the preedit
    CHECK(f.tf.textInputArea()->cursorX == doctest::Approx(5 * kCell));
    f.compose("");
    CHECK(f.tf.textInputArea()->cursorX == doctest::Approx(caretAtEnd));
}

TEST_CASE("committing after composition inserts the text and clears the preedit") {
    Fixture f("ab");
    f.focusByClick();
    f.compose("xy");
    f.send(wb::TextInputEvent{"XY"});
    CHECK(f.tf.text() == "abXY");
    CHECK(f.changes == std::vector<std::string>{"abXY"});
    CHECK(f.glyphQuads() == 4 + kOther);  // the preedit is gone
    CHECK(f.tf.caret() == 4);
}

TEST_CASE("a composition replaces the selection only when it commits") {
    Fixture f("abcd");
    f.focusByClick();
    f.tf.setSelection(1, 3);
    f.compose("x");
    CHECK(f.tf.text() == "abcd");
    CHECK(f.glyphQuads() == 4 - 2 + 1 + kOther);  // shown in place of "bc"
    f.send(wb::TextInputEvent{"x"});
    CHECK(f.tf.text() == "axd");
}

TEST_CASE("blur clears the preedit") {
    Fixture f("ab");
    f.focusByClick();
    f.compose("xyz");
    REQUIRE(f.glyphQuads() == 2 + 3 + kOther);
    f.other.focus();
    f.ctx.update(0);
    CHECK(f.glyphQuads() == 2 + kOther);
    f.focusByClick();
    CHECK(f.glyphQuads() == 2 + kOther);
    CHECK(f.tf.text() == "ab");
    CHECK(f.changes.empty());
}

TEST_CASE("an unfocused field ignores TextEditingEvent") {
    Fixture f("ab");
    f.compose("xyz");
    CHECK(f.glyphQuads() == 2 + kOther);
}

TEST_CASE("the caret rect is sent once after layout and again when the caret moves") {
    Fixture f("ab");
    f.ctx.setUserScale(2);
    f.ctx.update(0);
    REQUIRE(f.platform.textAreas.empty());
    f.focusByClick();
    REQUIRE(f.platform.textAreas.size() == 1);
    const wb::TextInputArea area = *f.tf.textInputArea();
    const wb::Rect r = area.rect;
    checkArea(f.platform.textAreas[0], f.win.id(), {r.x * 2, r.y * 2, r.w * 2, r.h * 2}, area.cursorX * 2);
    CHECK(area.cursorX == doctest::Approx(2 * kCell));
    f.ctx.update(0);
    f.ctx.update(0.1);
    CHECK(f.platform.textAreas.size() == 1);  // unchanged: not sent again
    f.send(wb::KeyEvent{wb::Key::Left, true});
    REQUIRE(f.platform.textAreas.size() == 2);
    checkArea(f.platform.textAreas[1], f.win.id(), {r.x * 2, r.y * 2, r.w * 2, r.h * 2}, kCell * 2);
    // A composition moves the caret inside the preedit.
    f.compose("xyz");
    REQUIRE(f.platform.textAreas.size() == 3);
    CHECK(f.platform.textAreas[2].cursor == doctest::Approx(4 * kCell * 2));
}

TEST_CASE("no caret rect is sent while text input is inactive") {
    Fixture f("ab");
    f.other.focus();
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.platform.textAreas.empty());
    f.tf.focus();
    f.ctx.update(0);
    CHECK(f.platform.textAreas.size() == 1);
    // Text input stops, then starts again: the unchanged rect is sent again.
    f.other.focus();
    f.ctx.update(0);
    CHECK(f.platform.textAreas.size() == 1);
    f.tf.focus();
    f.ctx.update(0);
    CHECK(f.platform.textAreas.size() == 2);
}

TEST_CASE("setPlatform sends the caret rect to the new platform") {
    Fixture f("ab");
    f.tf.focus();
    f.ctx.update(0);
    REQUIRE(f.platform.textAreas.size() == 1);
    wb::test::FakePlatform second;
    f.ctx.setPlatform(&second);
    f.ctx.update(0);
    CHECK(second.textAreas.size() == 1);
    f.ctx.setPlatform(&f.platform);
    f.ctx.update(0);
    CHECK(f.platform.textAreas.size() == 2);
    f.ctx.setPlatform(nullptr);
}

TEST_CASE("a move of half a logical unit or less is not sent") {
    Fixture f("ab");
    f.tf.focus();
    f.ctx.update(0);
    REQUIRE(f.platform.textAreas.size() == 1);
    f.tf.layout().margin = {0.4f, 0, 0, 0};
    f.tf.invalidateLayout();
    f.ctx.update(0);
    CHECK(f.platform.textAreas.size() == 1);
    f.tf.layout().margin = {2, 0, 0, 0};
    f.tf.invalidateLayout();
    f.ctx.update(0);
    CHECK(f.platform.textAreas.size() == 2);
}

TEST_CASE("only the focused widget's textInputArea is asked for") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    ctx.setAppleModifiers(false);  // Ctrl is Primary
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    auto& row = win.root().add<wb::Row>();
    auto& a = row.add<CountingField>();
    auto& b = row.add<CountingField>();
    ctx.update(0);
    CHECK(a.queries == 0);
    CHECK(b.queries == 0);
    a.focus();
    ctx.update(0);
    CHECK(a.queries >= 1);
    CHECK(b.queries == 0);
    REQUIRE(platform.textAreas.size() == 1);
    CHECK(platform.textAreas[0].rect.x == doctest::Approx(a.bounds().x));
    ctx.setPlatform(nullptr);
}

TEST_CASE("keys that would edit or move are swallowed during a composition") {
    Fixture f("abcd");
    int submits = 0;
    f.tf.onSubmit([&](const std::string&) { ++submits; });
    f.focusByClick();
    f.tf.setSelection(1, 3);
    f.compose("x");
    for (wb::Key k : {wb::Key::Backspace, wb::Key::Delete, wb::Key::Left, wb::Key::Right, wb::Key::Home,
                      wb::Key::End, wb::Key::Up, wb::Key::Down, wb::Key::Enter})
        f.send(wb::KeyEvent{k, true});
    f.send(wb::KeyEvent{wb::Key::A, true, false, {.ctrl = true}});
    f.send(wb::KeyEvent{wb::Key::V, true, false, {.ctrl = true}});
    f.send(wb::KeyEvent{wb::Key::Z, true, false, {.ctrl = true}});
    CHECK(f.tf.text() == "abcd");
    CHECK(f.tf.anchor() == 1);
    CHECK(f.tf.caret() == 3);
    CHECK(submits == 0);
    CHECK(f.changes.empty());
    CHECK(f.tf.hasFocus());
    CHECK(f.glyphQuads() == 4 - 2 + 1 + kOther);  // still composing
}

TEST_CASE("Tab, Escape and Back still bubble during a composition") {
    Fixture f("ab");
    int backs = 0;
    f.win.backRequested.connect([&] { ++backs; });
    f.focusByClick();
    f.compose("x");
    f.send(wb::KeyEvent{wb::Key::Back, true});
    CHECK(backs == 1);
    f.send(wb::KeyEvent{wb::Key::Tab, true});
    CHECK(f.other.hasFocus());
}

TEST_CASE("blur during a composition asks the platform to drop it") {
    Fixture f("ab");
    f.focusByClick();
    f.other.focus();
    CHECK(f.platform.clearedCompositions.empty());  // nothing was composing
    f.tf.focus();
    f.compose("xyz");
    f.other.focus();
    REQUIRE(f.platform.clearedCompositions.size() == 1);
    CHECK(f.platform.clearedCompositions[0] == f.win.id());
    CHECK(f.glyphQuads() == 2 + kOther);
}

TEST_CASE("a press in the field during a composition drops it") {
    Fixture f("abcd");
    f.focusByClick();
    f.compose("xyz");
    f.click(f.tf.bounds().x + 8 + 1);  // near stop 0
    REQUIRE(f.platform.clearedCompositions.size() == 1);
    CHECK(f.glyphQuads() == 4 + kOther);
    CHECK(f.tf.text() == "abcd");
    CHECK(f.tf.caret() == 0);
}

TEST_CASE("an IME commit is its own undo step after typing") {
    Fixture f;
    f.focusByClick();
    f.send(wb::TextInputEvent{"a"});
    f.send(wb::TextInputEvent{"b"});
    f.compose("wo");
    f.compose("word");
    f.send(wb::TextInputEvent{"word"});
    REQUIRE(f.tf.text() == "abword");
    f.send(wb::KeyEvent{wb::Key::Z, true, false, {.ctrl = true}});
    CHECK(f.tf.text() == "ab");
}

TEST_CASE("cancelling a composition over a selection shows the selection again") {
    Fixture f("abcd");
    f.focusByClick();
    f.tf.setSelection(1, 3);
    f.ctx.update(0);
    CHECK(f.selectionRects() > 0);
    f.compose("x");
    CHECK(f.selectionRects() == 0);
    f.compose("");
    CHECK(f.selectionRects() > 0);
    CHECK(f.tf.text() == "abcd");
    CHECK(f.tf.selectedText() == "bc");
}

TEST_CASE("hiding a composing field drops the composition") {
    Fixture f("ab");
    f.focusByClick();
    f.compose("xyz");
    f.tf.setVisible(false);
    f.ctx.update(0);
    CHECK_FALSE(f.tf.hasFocus());
    CHECK(f.platform.clearedCompositions.size() == 1);
    f.tf.setVisible(true);
    f.tf.focus();
    f.ctx.update(0);
    CHECK(f.glyphQuads() == 2 + kOther);
}

TEST_CASE("removing a composing field drops the composition and is clean") {
    Fixture f("ab");
    f.focusByClick();
    f.compose("xyz");
    const auto before = f.platform.textAreas.size();
    f.tf.remove();
    f.ctx.update(0);
    f.ctx.update(1);
    CHECK(f.platform.clearedCompositions.size() == 1);
    CHECK(f.platform.textAreas.size() == before);  // nothing sent for a removed field
    CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("a deferred error wins over a throwing setTextInputArea") {
    struct Throwing : wb::test::FakePlatform {
        void setTextInputArea(wb::WindowId, const wb::TextInputArea&) override { throw std::logic_error("area"); }
    } p;
    wb::Context ctx;
    ctx.setPlatform(&p);
    ctx.setAppleModifiers(false);  // Ctrl is Primary
    wb::Window& main = ctx.createWindow({.size{400, 200}});
    wb::Window& extra = ctx.createWindow({.detached = true});
    auto& tf = main.root().add<wb::TextField>("ab");
    tf.focus();
    p.throwOnDestroy = true;
    ctx.post([&] { ctx.destroyWindow(extra); });  // deferred: its error is stored, then rethrown
    CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
    CHECK_THROWS_AS(ctx.update(0), std::logic_error);  // the area goes out on the next update
    ctx.setPlatform(nullptr);
}

TEST_CASE("setPlatform during a composition drops it, so keys work again") {
    Fixture f("abc");
    f.focusByClick();
    f.compose("ka");
    wb::test::FakePlatform second;
    f.ctx.setPlatform(&second);
    f.send(wb::KeyEvent{wb::Key::Home, true});
    CHECK(f.tf.caret() == 0);
    CHECK(f.tf.text() == "abc");
    CHECK(f.glyphQuads() == 3 + kOther);  // no preedit drawn
    f.ctx.setPlatform(nullptr);
}

TEST_CASE("setPlatform tells every window's text input, then rethrows the first handler's exception") {
    // A text-input widget whose TextEditingEvent handler may throw.
    struct Input : wb::Widget {
        int editing = 0;
        bool throws = false;
        std::string name;
        bool focusable() const override { return true; }
        bool acceptsTextInput() const override { return true; }
        bool handleEvent(const wb::Event& e) override {
            if (!std::holds_alternative<wb::TextEditingEvent>(e)) return false;
            ++editing;
            if (throws) throw std::runtime_error(name);
            return true;
        }
    };
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    ctx.setAppleModifiers(false);  // Ctrl is Primary
    auto& first = ctx.createWindow({.size{200, 100}});
    auto& second = ctx.createWindow({.size{200, 100}});
    auto& a = first.root().add<Input>();
    auto& b = second.root().add<Input>();
    a.throws = b.throws = true;
    a.name = "first";
    b.name = "second";
    ctx.update(0);
    a.focus();
    b.focus();
    REQUIRE(first.focusedWidget() == &a);
    REQUIRE(second.focusedWidget() == &b);
    wb::test::FakePlatform other;
    CHECK_THROWS_WITH_AS(ctx.setPlatform(&other), "first", std::runtime_error);
    CHECK(a.editing == 1);
    CHECK(b.editing == 1);  // the second window was told too
    CHECK(ctx.platform() == &other);
    a.throws = b.throws = false;
    ctx.setPlatform(nullptr);
}

TEST_CASE("Escape, PageUp and PageDown bubble during a composition") {
    struct Sink : wb::Column {
        std::vector<wb::Key> keys;
        bool handleEvent(const wb::Event& e) override {
            if (auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down) keys.push_back(k->key);
            return false;
        }
    };
    wb::test::FakePlatform platform;
    wb::Context ctx;
    ctx.setPlatform(&platform);
    ctx.setAppleModifiers(false);  // Ctrl is Primary
    auto& win = ctx.createWindow({.size{400, 200}});
    auto& sink = win.root().add<Sink>();
    auto& tf = sink.add<wb::TextField>("ab");
    ctx.update(0);
    tf.focus();
    ctx.queueEvent(win.id(), wb::TextEditingEvent{"x", -1, -1});
    for (wb::Key k : {wb::Key::Escape, wb::Key::PageUp, wb::Key::PageDown, wb::Key::Home})
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true});
    ctx.update(0);
    CHECK(sink.keys == std::vector<wb::Key>{wb::Key::Escape, wb::Key::PageUp, wb::Key::PageDown});
    ctx.setPlatform(nullptr);
}
