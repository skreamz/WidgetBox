#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, p});
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, p});
    c.update(0);
}

wb::Vec2 centre(const wb::Widget& w) {
    const wb::Rect b = w.bounds();
    return {b.x + b.w * 0.5f, b.y + b.h * 0.5f};
}

struct PartCheckbox : wb::Checkbox {
    using wb::Checkbox::Checkbox;
    using wb::Checkbox::partStyle;
};

struct PartSwitch : wb::Switch {
    using wb::Switch::Switch;
    using wb::Switch::partStyle;
    using wb::Switch::styleParts;
};

// The track's rect: 36 x 20 at the content's left, centred down.
wb::Rect trackOf(const wb::Switch& s) {
    const wb::Rect c = s.bounds().inset(s.style().padding);
    return {c.x, c.y + (c.h - 20) * 0.5f, 36, 20};
}

// --- wrapped text ---

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr wb::Color kBoxColor{9, 99, 199, 255}, kTextColor{201, 11, 21, 255};

// The size of what stands before the text, and its part.
template <class T>
constexpr wb::Size kMark{16, 16};
template <>
constexpr wb::Size kMark<wb::Switch>{36, 20};
template <class T>
constexpr const char* kMarkPart = "indicator";
template <>
constexpr const char* kMarkPart<wb::Switch> = "track";

// One T at the window's top left, `size` large (0: its own size on that axis), with a text of 6 x 12
// cells at font size 10 (a line is shorter than the box), 12 x 24 at 20, and no padding.
template <class T>
struct Wrapped {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    T& w;
    Wrapped(const std::string& text, wb::Size size, float fontSize = 20, bool wrap = true)
        : w(win.root().template add<wb::Canvas>().template add<T>(text)) {
        ctx.setFontProvider(std::make_unique<wb::MonoTestFont>());
        w.setWrap(wrap);
        if (size.w > 0) w.layout().preferred.w = size.w;
        if (size.h > 0) w.layout().preferred.h = size.h;
        w.setStylePatch(wb::StylePatch{.foreground = kTextColor, .padding = wb::Insets{}, .fontSize = fontSize});
        w.setStylePatch(kMarkPart<T>, {}, wb::StylePatch{.background = kBoxColor, .borderWidth = 0.f, .radius = 0.f});
        ctx.update(1);
    }
    // The box around everything drawn in `c`.
    std::optional<wb::Rect> painted(wb::Color c) {
        ctx.update(1);
        float x0 = HUGE_VALF, y0 = HUGE_VALF, x1 = -HUGE_VALF, y1 = -HUGE_VALF;
        for (const auto& v : ctx.paintWindow(win).vertices) {
            if (v.color != c.packABGR()) continue;
            x0 = std::min(x0, v.pos.x);
            y0 = std::min(y0, v.pos.y);
            x1 = std::max(x1, v.pos.x);
            y1 = std::max(y1, v.pos.y);
        }
        if (x0 > x1) return std::nullopt;
        return wb::Rect{x0, y0, x1 - x0, y1 - y0};
    }
};

void checkSameDrawList(const wb::DrawList& a, const wb::DrawList& b) {
    REQUIRE(a.vertices.size() == b.vertices.size());
    REQUIRE(a.commands.size() == b.commands.size());
    CHECK(a.indices == b.indices);
    bool same = true;
    for (std::size_t i = 0; i < a.vertices.size(); ++i)
        same = same && a.vertices[i].pos == b.vertices[i].pos && a.vertices[i].uv == b.vertices[i].uv &&
               a.vertices[i].color == b.vertices[i].color;
    CHECK(same);
    for (std::size_t i = 0; i < a.commands.size(); ++i) {
        CHECK(a.commands[i].clip == b.commands[i].clip);
        CHECK(a.commands[i].effect == b.commands[i].effect);
        CHECK(a.commands[i].indexOffset == b.commands[i].indexOffset);
        CHECK(a.commands[i].indexCount == b.commands[i].indexCount);
    }
}

}  // namespace

TEST_CASE("clicking a Checkbox toggles it and emits toggled with the new value") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& cb = w.root().add<wb::Row>().add<wb::Checkbox>("Agree");
    std::vector<bool> seen;
    cb.onToggle([&](bool v) { seen.push_back(v); });
    ctx.update(0);
    click(ctx, w, centre(cb));
    CHECK(cb.checked());
    click(ctx, w, centre(cb));
    CHECK(!cb.checked());
    CHECK(seen == std::vector<bool>{true, false});
}

TEST_CASE("Checkbox measures its indicator, gap and text") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& cb = w.root().add<wb::Row>().add<wb::Checkbox>("Agree");
    ctx.update(0);
    const wb::Size s = cb.measure({300, 100});
    CHECK(s.w > 16 + 8);
    CHECK(s.h >= 16 + 4);
    CHECK(cb.typeName() == "Checkbox");
    CHECK(cb.role() == wb::Role::Checkbox);
}

TEST_CASE("Space and gamepad A toggle a focused Checkbox") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& cb = w.root().add<wb::Row>().add<wb::Checkbox>("Agree");
    int n = 0;
    cb.onToggle([&](bool) { ++n; });
    ctx.update(0);
    cb.focus();
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Space, true, false, {}});
    ctx.update(0);
    CHECK(cb.checked());
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::A, true});
    ctx.update(0);
    CHECK(!cb.checked());
    CHECK(n == 2);
}

TEST_CASE("setChecked sets the Checked state without emitting") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& cb = w.root().add<wb::Row>().add<wb::Checkbox>("Agree");
    int n = 0;
    cb.onToggle([&](bool) { ++n; });
    cb.setChecked(true);
    CHECK(cb.checked());
    CHECK(cb.state().has(wb::WidgetState::Checked));
    CHECK(n == 0);
    wb::Checkbox start("x", true);
    CHECK(start.checked());
}

TEST_CASE("the indicator part follows the checked state") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& cb = w.root().add<wb::Row>().add<PartCheckbox>("Agree");
    ctx.update(0);
    const auto& p = cb.theme().tokens().palette;
    CHECK(cb.partStyle(0).background == p.background);
    cb.setChecked(true);
    ctx.update(1.f);
    CHECK(cb.partStyle(0).background == p.primary);
    CHECK(cb.partStyle(0).foreground == p.onPrimary);
}

TEST_CASE("Checkbox paints a check mark only while checked") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& cb = w.root().add<wb::Row>().add<wb::Checkbox>("Agree");
    ctx.update(1.f);
    const auto before = ctx.paintWindow(w).vertices.size();
    cb.setChecked(true);
    ctx.update(1.f);
    CHECK(ctx.paintWindow(w).vertices.size() > before);
}

TEST_CASE("Radio paints a dot only while checked") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& r = w.root().add<wb::Row>().add<wb::Radio>("One");
    ctx.update(1.f);
    const auto before = ctx.paintWindow(w).vertices.size();
    r.setChecked(true);
    ctx.update(1.f);
    CHECK(ctx.paintWindow(w).vertices.size() > before);
    CHECK(r.typeName() == "Radio");
    CHECK(r.role() == wb::Role::Radio);
}

TEST_CASE("checking a Radio unchecks only its siblings") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 300}});
    auto& row = w.root().add<wb::Row>();
    auto& col1 = row.add<wb::Column>();
    auto& col2 = row.add<wb::Column>();
    auto& a = col1.add<wb::Radio>("a");
    auto& b = col1.add<wb::Radio>("b");
    auto& c = col2.add<wb::Radio>("c");
    std::vector<int> seen;
    a.onToggle([&](bool v) { seen.push_back(v ? 10 : 11); });
    b.onToggle([&](bool v) { seen.push_back(v ? 20 : 21); });
    ctx.update(0);
    c.setChecked(true);
    a.setChecked(true);
    CHECK(c.checked());
    CHECK(seen.empty());
    b.setChecked(true);  // no signals
    CHECK(!a.checked());
    CHECK(b.checked());
    CHECK(seen.empty());
    click(ctx, w, centre(a));
    CHECK(a.checked());
    CHECK(!b.checked());
    CHECK(c.checked());
    CHECK(seen == std::vector<int>{21, 10});
}

TEST_CASE("activating a checked Radio does nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& r = w.root().add<wb::Row>().add<wb::Radio>("a", true);
    int n = 0;
    r.onToggle([&](bool) { ++n; });
    ctx.update(0);
    click(ctx, w, centre(r));
    CHECK(r.checked());
    CHECK(n == 0);
}

TEST_CASE("a Checkbox that removes its panel from toggled is safe") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& panel = w.root().add<wb::Panel>();
    auto& cb = panel.add<wb::Checkbox>("Agree");
    bool destroyed = false;
    cb.destroyed.connect([&] { destroyed = true; });
    cb.onToggle([&](bool) { panel.remove(); });
    ctx.update(0);
    click(ctx, w, centre(cb));
    CHECK(destroyed);
    ctx.update(0);
    (void)ctx.paintWindow(w);
}

TEST_CASE("Enter toggles a focused Checkbox and checks a focused Radio") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& row = w.root().add<wb::Row>();
    auto& cb = row.add<wb::Checkbox>("c");
    auto& r = row.add<wb::Radio>("r");
    ctx.update(0);
    auto enter = [&] {
        ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Enter, true});
        ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Enter, false});
        ctx.update(0);
    };
    cb.focus();
    enter();
    CHECK(cb.checked());
    r.focus();
    enter();
    CHECK(r.checked());
}

TEST_CASE("checking a Radio unchecks every checked sibling, constructor-checked ones included") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Radio>("a", true);
    auto& b = row.add<wb::Radio>("b", true);  // the constructor cannot see `a`: two are checked
    auto& c = row.add<wb::Radio>("c");
    std::vector<char> off;
    a.onToggle([&](bool v) { if (!v) off.push_back('a'); });
    b.onToggle([&](bool v) { if (!v) off.push_back('b'); });
    ctx.update(0);
    REQUIRE(a.checked());
    REQUIRE(b.checked());
    click(ctx, w, centre(c));
    CHECK(c.checked());
    CHECK_FALSE(a.checked());
    CHECK_FALSE(b.checked());
    CHECK(off == std::vector<char>{'a', 'b'});
    // setChecked repairs a group the same way.
    auto& d = row.add<wb::Radio>("d", true);
    REQUIRE(c.checked());
    a.setChecked(true);
    CHECK(a.checked());
    CHECK_FALSE(c.checked());
    CHECK_FALSE(d.checked());
}

TEST_CASE("a Radio does not report toggled(true) when a handler unchecked it again") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Radio>("a", true);
    auto& b = row.add<wb::Radio>("b");
    std::vector<bool> bSeen;
    // a's toggled(false) handler checks a again, which unchecks b.
    a.onToggle([&](bool v) { if (!v) a.setChecked(true); });
    b.onToggle([&](bool v) { bSeen.push_back(v); });
    ctx.update(0);
    click(ctx, w, centre(b));
    CHECK(a.checked());
    CHECK_FALSE(b.checked());
    CHECK(bSeen.empty());
}

namespace {

void pressKey(wb::Context& c, wb::Window& w, wb::Key k, wb::Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, m});
    c.queueEvent(w.id(), wb::KeyEvent{k, false, false, m});
    c.update(0);
}

// A Column: a Button "before", a Column of radios a, b, c, a Button "after".
struct RadioGroup {
    wb::Context ctx;
    wb::Window& w;
    wb::Column& col;
    wb::Button& before;
    wb::Column& group;
    wb::Radio& a;
    wb::Radio& b;
    wb::Radio& c;
    wb::Button& after;
    RadioGroup()
        : w(ctx.createWindow({.size{300, 300}})),
          col(w.root().add<wb::Column>()),
          before(col.add<wb::Button>("before")),
          group(col.add<wb::Column>()),
          a(group.add<wb::Radio>("a")),
          b(group.add<wb::Radio>("b")),
          c(group.add<wb::Radio>("c")),
          after(col.add<wb::Button>("after")) {
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("arrow keys move to and check the next radio in a group, wrapping") {
    RadioGroup g;
    std::vector<std::string> seen;
    for (auto [r, n] : {std::pair{&g.a, "a"}, std::pair{&g.b, "b"}, std::pair{&g.c, "c"}})
        r->onToggle([&seen, n](bool v) { seen.push_back(std::string(n) + (v ? "+" : "-")); });
    // A plain arrow binding does not fire while the radio uses the arrows.
    int bound = 0;
    auto kb = g.ctx.commands().bindKey(*wb::Shortcut::parse("Down"), wb::ShortcutScope::application(), [&] {
        ++bound;
        return true;
    });
    g.a.setChecked(true);
    g.a.focus();
    pressKey(g.ctx, g.w, wb::Key::Down);
    CHECK(g.b.hasFocus());
    CHECK(g.b.checked());
    CHECK_FALSE(g.a.checked());
    CHECK(seen == std::vector<std::string>{"a-", "b+"});
    pressKey(g.ctx, g.w, wb::Key::Right);
    CHECK(g.c.hasFocus());
    CHECK(g.c.checked());
    pressKey(g.ctx, g.w, wb::Key::Down);  // wraps to the first
    CHECK(g.a.hasFocus());
    CHECK(g.a.checked());
    pressKey(g.ctx, g.w, wb::Key::Up);  // wraps to the last
    CHECK(g.c.hasFocus());
    CHECK(g.c.checked());
    pressKey(g.ctx, g.w, wb::Key::Left);
    CHECK(g.b.hasFocus());
    CHECK(g.b.checked());
    CHECK(seen == std::vector<std::string>{"a-", "b+", "b-", "c+", "c-", "a+", "a-", "c+", "c-", "b+"});
    CHECK(bound == 0);
    // An arrow with a modifier is not the radio's (it checks nothing).
    pressKey(g.ctx, g.w, wb::Key::Down, {.ctrl = true});
    CHECK(g.b.checked());
    CHECK_FALSE(g.c.checked());
}

TEST_CASE("Tab enters a radio group at its checked radio and leaves it") {
    RadioGroup g;
    g.b.setChecked(true);
    g.before.focus();
    pressKey(g.ctx, g.w, wb::Key::Tab);
    CHECK(g.b.hasFocus());
    pressKey(g.ctx, g.w, wb::Key::Tab);
    CHECK(g.after.hasFocus());
    pressKey(g.ctx, g.w, wb::Key::Tab, {.shift = true});
    CHECK(g.b.hasFocus());
    pressKey(g.ctx, g.w, wb::Key::Tab, {.shift = true});
    CHECK(g.before.hasFocus());
    // Focused by code, an unchecked radio Tabs onward from where it is (to the next Tab stop).
    g.a.focus();
    pressKey(g.ctx, g.w, wb::Key::Tab);
    CHECK(g.b.hasFocus());
    g.c.focus();
    pressKey(g.ctx, g.w, wb::Key::Tab);
    CHECK(g.after.hasFocus());
    // Spatial navigation still reaches every radio (only Tab skips them).
    CHECK(wb::test::skipsTab(g.a));
    CHECK_FALSE(wb::test::skipsTab(g.b));
}

TEST_CASE("with no checked radio, Tab visits every radio") {
    RadioGroup g;
    g.before.focus();
    pressKey(g.ctx, g.w, wb::Key::Tab);
    CHECK(g.a.hasFocus());
    pressKey(g.ctx, g.w, wb::Key::Tab);
    CHECK(g.b.hasFocus());
    pressKey(g.ctx, g.w, wb::Key::Tab);
    CHECK(g.c.hasFocus());
    pressKey(g.ctx, g.w, wb::Key::Tab);
    CHECK(g.after.hasFocus());
    // Tab only moves focus: nothing was checked.
    CHECK_FALSE(g.a.checked());
    CHECK_FALSE(g.b.checked());
    CHECK_FALSE(g.c.checked());
}

TEST_CASE("arrows skip disabled radios") {
    RadioGroup g;
    g.b.setEnabled(false);
    g.a.setChecked(true);
    g.a.focus();
    pressKey(g.ctx, g.w, wb::Key::Down);
    CHECK(g.c.hasFocus());
    CHECK(g.c.checked());
    CHECK_FALSE(g.b.checked());
    pressKey(g.ctx, g.w, wb::Key::Up);
    CHECK(g.a.hasFocus());
    CHECK(g.a.checked());
    // Hidden radios are skipped too.
    g.c.setVisible(false);
    g.ctx.update(0);
    pressKey(g.ctx, g.w, wb::Key::Down);  // no other radio: spatial navigation moves on
    CHECK(g.after.hasFocus());
    CHECK(g.a.checked());
    // A checked but disabled sibling does not hide the group from Tab.
    g.c.setVisible(true);
    g.c.setChecked(true);
    g.c.setEnabled(false);
    g.ctx.update(0);
    g.before.focus();
    pressKey(g.ctx, g.w, wb::Key::Tab);
    CHECK(g.a.hasFocus());
}

TEST_CASE("a radio arrow whose target refuses focus checks nothing and is not used") {
    RadioGroup g;
    int bound = 0;
    auto kb = g.ctx.commands().bindKey(*wb::Shortcut::parse("Right"), wb::ShortcutScope::application(), [&] {
        ++bound;
        return true;
    });
    // b's focus handler sends focus on to `before` at once.
    g.b.focused.connect([&] { g.before.focus(); });
    g.a.setChecked(true);
    g.a.focus();
    pressKey(g.ctx, g.w, wb::Key::Right);
    CHECK(g.before.hasFocus());
    CHECK(g.a.checked());
    CHECK_FALSE(g.b.checked());
    CHECK(bound == 1);  // not used: spatial navigation found nothing, so the binding fired
}

TEST_CASE("an indeterminate checkbox draws the mixed part and a click checks it") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& cb = w.root().add<wb::Row>().add<PartCheckbox>("Mixed");
    std::vector<bool> seen;
    cb.onToggle([&](bool v) { seen.push_back(v); });
    CHECK(!cb.indeterminate());
    CHECK(&cb.setIndeterminate(true) == &cb);
    CHECK(cb.indeterminate());
    CHECK(!cb.checked());
    ctx.update(1.f);
    const auto& p = cb.theme().tokens().palette;
    CHECK(cb.partStyle(1).background == p.primary);
    CHECK(cb.partStyle(1).foreground == p.onPrimary);
    // The mixed part's background fills the 16 x 16 box and an 8 x 2 dash in its foreground is
    // centred in it.
    const wb::DrawList& dl = ctx.paintWindow(w);
    const std::uint32_t bg = p.primary.packABGR(), fg = p.onPrimary.packABGR();
    float bx0 = 1e9f, bx1 = -1e9f, fx0 = 1e9f, fx1 = -1e9f, fy0 = 1e9f, fy1 = -1e9f;
    for (const auto& v : dl.vertices) {
        if (v.color == bg) { bx0 = std::min(bx0, v.pos.x); bx1 = std::max(bx1, v.pos.x); }
        if (v.color == fg) {
            fx0 = std::min(fx0, v.pos.x); fx1 = std::max(fx1, v.pos.x);
            fy0 = std::min(fy0, v.pos.y); fy1 = std::max(fy1, v.pos.y);
        }
    }
    const float s = ctx.userScale() * w.dpiScale();
    const wb::Rect content = cb.bounds().inset(cb.style().padding);
    CHECK(bx1 - bx0 == doctest::Approx(16 * s).epsilon(0.1));  // inside the anti-aliasing fringe
    CHECK(fx1 - fx0 == doctest::Approx(8 * s).epsilon(0.05));
    CHECK(fy1 - fy0 == doctest::Approx(2 * s).epsilon(0.05));
    CHECK((fx0 + fx1) * 0.5f == doctest::Approx((content.x + 8) * s).epsilon(0.01));
    CHECK((fy0 + fy1) * 0.5f == doctest::Approx((content.y + content.h * 0.5f) * s).epsilon(0.01));
    click(ctx, w, centre(cb));
    CHECK(!cb.indeterminate());
    CHECK(cb.checked());
    CHECK(seen == std::vector<bool>{true});
    // An indeterminate box that was checked also checks (it does not flip to unchecked).
    cb.setIndeterminate(true);
    click(ctx, w, centre(cb));
    CHECK(!cb.indeterminate());
    CHECK(cb.checked());
    CHECK(seen == std::vector<bool>{true, true});
}

TEST_CASE("setChecked clears indeterminate") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& cb = w.root().add<wb::Row>().add<wb::Checkbox>("Mixed");
    int signals = 0;
    cb.onToggle([&](bool) { ++signals; });
    cb.setIndeterminate(true);
    cb.setChecked(false);
    CHECK(!cb.indeterminate());
    CHECK(!cb.checked());
    cb.setIndeterminate(true);
    cb.setChecked(true);
    CHECK(!cb.indeterminate());
    CHECK(cb.checked());
    CHECK(signals == 0);
    ctx.update(0);
}

TEST_CASE("Space checks a focused indeterminate checkbox") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& cb = w.root().add<wb::Row>().add<wb::Checkbox>("Mixed");
    std::vector<bool> seen;
    cb.onToggle([&](bool v) { seen.push_back(v); });
    cb.setIndeterminate(true);
    ctx.update(0);
    cb.focus();
    REQUIRE(cb.hasFocus());
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Space, true});
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Space, false});
    ctx.update(0);
    CHECK(!cb.indeterminate());
    CHECK(cb.checked());
    CHECK(seen == std::vector<bool>{true});
}

TEST_CASE("a disabled indeterminate checkbox drops the primary fill") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& cb = w.root().add<wb::Row>().add<PartCheckbox>("Mixed");
    cb.setIndeterminate(true);
    cb.setEnabled(false);
    ctx.update(1.f);
    const auto& p = cb.theme().tokens().palette;
    CHECK(cb.partStyle(1).background == p.border);
    CHECK(cb.partStyle(1).foreground == p.textMuted);
    CHECK(cb.partStyle(1).border == p.border);
}

TEST_CASE("a click, Space and Enter toggle a Switch and emit toggled, setChecked emits nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& sw = w.root().add<wb::Row>().add<wb::Switch>("Wi-Fi");
    std::vector<bool> seen;
    sw.onToggle([&](bool v) { seen.push_back(v); });
    CHECK(!sw.checked());
    CHECK(sw.typeName() == "Switch");
    CHECK(sw.role() == wb::Role::Switch);
    CHECK(sw.text() == "Wi-Fi");
    ctx.update(0);
    click(ctx, w, centre(sw));
    CHECK(sw.checked());
    sw.focus();
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Space, true});
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Space, false});
    ctx.update(0);
    CHECK(!sw.checked());
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Enter, true});
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Enter, false});
    ctx.update(0);
    CHECK(sw.checked());
    CHECK(seen == std::vector<bool>{true, false, true});
    CHECK(&sw.setChecked(false) == &sw);
    CHECK(!sw.checked());
    CHECK(&sw.setText("Bluetooth") == &sw);
    CHECK(sw.text() == "Bluetooth");
    CHECK(seen.size() == 3);
}

TEST_CASE("Switch measures its track, gap and text, with the parts track and thumb") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& sw = w.root().add<wb::Row>().add<PartSwitch>("Wi-Fi");
    ctx.update(0);
    const wb::Insets pad = sw.style().padding;
    const wb::Size t = sw.measureText("Wi-Fi");
    const wb::Size s = sw.measure({300, 100});
    CHECK(s.w == doctest::Approx(36 + 8 + t.w + pad.left + pad.right));
    CHECK(s.h == doctest::Approx(std::max(20.f, t.h) + pad.top + pad.bottom));
    const auto parts = sw.styleParts();
    REQUIRE(parts.size() == 2);
    CHECK(parts[0] == "track");
    CHECK(parts[1] == "thumb");
    // Every built-in theme styles both parts: the track takes the primary colour when checked.
    const auto& p = sw.theme().tokens().palette;
    CHECK(sw.partStyle(0).background == p.border);
    sw.setChecked(true);
    ctx.update(1.f);
    CHECK(sw.partStyle(0).background == p.primary);
    CHECK(sw.partStyle(1).background.a == 255);
}

TEST_CASE("the Switch thumb sits at the track's ends and slides with the Checked transition") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    ctx.setReducedMotionOverride(false);
    auto& sw = w.root().add<wb::Row>().add<PartSwitch>("Wi-Fi");
    ctx.update(0);
    const wb::Rect track = trackOf(sw);
    const wb::Rect off = sw.thumbRect();
    CHECK(off.x == doctest::Approx(track.x + 2));
    CHECK(off.y == doctest::Approx(track.y + 2));
    CHECK(off.w == doctest::Approx(16));
    CHECK(off.h == doctest::Approx(16));
    const float seconds = sw.partStyle(1).transitionSeconds;
    REQUIRE(seconds > 0.f);
    sw.setChecked(true);
    ctx.update(0);  // the transition starts where the thumb was
    CHECK(sw.thumbRect().x == doctest::Approx(track.x + 2));
    ctx.update(seconds * 0.5f);  // smoothstep(0.5) is 0.5: half way
    CHECK(sw.thumbRect().x == doctest::Approx(track.x + 2 + 8));
    CHECK(sw.thumbRect().y == doctest::Approx(track.y + 2));
    ctx.update(seconds);
    CHECK(sw.thumbRect().x == doctest::Approx(track.x + 36 - 2 - 16));
    // And back.
    sw.setChecked(false);
    ctx.update(0);
    CHECK(sw.thumbRect().x == doctest::Approx(track.x + 36 - 2 - 16));
    ctx.update(seconds * 0.5f);
    CHECK(sw.thumbRect().x == doctest::Approx(track.x + 2 + 8));
    ctx.update(seconds);
    CHECK(sw.thumbRect().x == doctest::Approx(track.x + 2));
    // A state change that leaves Checked alone (hover, disabled) does not move it.
    sw.setEnabled(false);
    ctx.update(0);
    CHECK(sw.thumbRect().x == doctest::Approx(track.x + 2));
}

TEST_CASE("the Switch thumb keeps sliding through a press or a theme change mid-slide") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    ctx.setReducedMotionOverride(false);
    auto& sw = w.root().add<wb::Row>().add<PartSwitch>("Wi-Fi");
    ctx.update(0);
    const wb::Rect track = trackOf(sw);
    const float off = track.x + 2, on = track.x + 18;
    const float seconds = sw.partStyle(1).transitionSeconds;
    REQUIRE(seconds > 0.f);

    SUBCASE("a press") {
        sw.setChecked(true);
        ctx.update(0);
        ctx.update(seconds * 0.5f);
        const float mid = sw.thumbRect().x;
        CHECK(mid == doctest::Approx(off + 8));
        // Down without Up: the Pressed state changes (a style transition that leaves Checked).
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, centre(sw)});
        ctx.update(seconds * 0.1f);
        CHECK(sw.thumbRect().x > mid);
        CHECK(sw.thumbRect().x < on);
        ctx.update(seconds);
        CHECK(sw.thumbRect().x == doctest::Approx(on));
        CHECK(sw.checked());
    }
    SUBCASE("a theme change") {
        sw.setChecked(true);
        ctx.update(0);
        ctx.update(seconds * 0.5f);
        const float mid = sw.thumbRect().x;
        ctx.setTheme(wb::themes::light());  // snaps every style
        ctx.update(seconds * 0.1f);
        CHECK(sw.thumbRect().x > mid);
        CHECK(sw.thumbRect().x < on);
        ctx.update(seconds);
        CHECK(sw.thumbRect().x == doctest::Approx(on));
    }
    SUBCASE("a quick double toggle reverses from where the thumb is") {
        sw.setChecked(true);
        ctx.update(0);
        ctx.update(seconds * 0.25f);
        const float at = sw.thumbRect().x;
        CHECK(at > off);
        CHECK(at < off + 8);
        sw.setChecked(false);
        ctx.update(0);
        CHECK(sw.thumbRect().x == doctest::Approx(at));  // no jump
        ctx.update(seconds * 0.5f);                       // half way back from there
        CHECK(sw.thumbRect().x == doctest::Approx(off + (at - off) * 0.5f));
        ctx.update(seconds);
        CHECK(sw.thumbRect().x == doctest::Approx(off));
    }
    SUBCASE("a toggle by click slides too, and setChecked to the same value does not restart") {
        click(ctx, w, centre(sw));  // updates 0
        CHECK(sw.checked());
        CHECK(sw.thumbRect().x == doctest::Approx(off));
        ctx.update(seconds * 0.5f);
        CHECK(sw.thumbRect().x == doctest::Approx(off + 8));
        sw.setChecked(true);
        CHECK(sw.thumbRect().x == doctest::Approx(off + 8));
        ctx.update(seconds);
        CHECK(sw.thumbRect().x == doctest::Approx(on));
    }
}

TEST_CASE("a sliding Switch asks for frames until the slide ends") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    ctx.setReducedMotionOverride(false);
    auto& sw = w.root().add<wb::Row>().add<PartSwitch>("Wi-Fi");
    ctx.update(1.f);
    (void)ctx.paintWindow(w);
    const float seconds = sw.partStyle(1).transitionSeconds;
    sw.setChecked(true);
    ctx.update(0);
    ctx.update(seconds * 0.5f);
    ctx.setTheme(wb::themes::light());  // the style transition ends at once: only the slide runs
    ctx.update(0);
    ctx.render();
    ctx.update(seconds * 0.1f);
    CHECK(ctx.needsRedraw());
    ctx.update(seconds);
    ctx.render();
    ctx.update(0.01f);
    ctx.update(0.01f);
    ctx.render();
    ctx.update(0.01f);
    CHECK_FALSE(ctx.needsRedraw());
}

TEST_CASE("under Reduce Motion the Switch thumb moves at once") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    ctx.setReducedMotionOverride(true);
    auto& sw = w.root().add<wb::Row>().add<wb::Switch>("Wi-Fi");
    ctx.update(0);
    const wb::Rect track = trackOf(sw);
    sw.setChecked(true);
    ctx.update(0);
    CHECK(sw.thumbRect().x == doctest::Approx(track.x + 36 - 2 - 16));
    sw.setChecked(false);
    ctx.update(0.01f);
    CHECK(sw.thumbRect().x == doctest::Approx(track.x + 2));
}

TEST_CASE("a Switch paints its track and thumb") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300, 100}});
    auto& sw = w.root().add<wb::Row>().add<PartSwitch>("");
    ctx.update(1.f);
    const auto& p = sw.theme().tokens().palette;
    const wb::DrawList& dl = ctx.paintWindow(w);
    const std::uint32_t track = p.border.packABGR(), thumb = sw.partStyle(1).background.packABGR();
    float tx0 = 1e9f, tx1 = -1e9f, hx0 = 1e9f, hx1 = -1e9f;
    for (const auto& v : dl.vertices) {
        if (v.color == track) { tx0 = std::min(tx0, v.pos.x); tx1 = std::max(tx1, v.pos.x); }
        if (v.color == thumb) { hx0 = std::min(hx0, v.pos.x); hx1 = std::max(hx1, v.pos.x); }
    }
    const float s = ctx.userScale() * w.dpiScale();
    CHECK(tx1 - tx0 == doctest::Approx(36 * s).epsilon(0.1));
    CHECK(hx1 - hx0 == doctest::Approx(16 * s).epsilon(0.15));
    CHECK((hx0 + hx1) * 0.5f == doctest::Approx((sw.thumbRect().x + 8) * s).epsilon(0.02));
}

TEST_CASE_TEMPLATE("toggles: a wrapped text takes more lines and grows the widget", T, wb::Checkbox, wb::Radio,
                   wb::Switch) {
    const float before = kMark<T>.w + 8;
    Wrapped<T> f("abcd ef gh", {}, 20, false);
    CHECK_FALSE(f.w.wrap());
    // Off: one line, whatever the room.
    CHECK(f.w.measure({before + 60, kInf}) == wb::Size{before + 120, 24});
    CHECK(f.w.measure({0, kInf}) == wb::Size{before + 120, 24});

    T& same = f.w.setWrap(true);
    CHECK(&same == &f.w);
    CHECK(f.w.wrap());
    // "abcd", "ef gh": spaces at a line's end take no room.
    CHECK(f.w.measure({before + 60, kInf}) == wb::Size{before + 60, 48});
    CHECK(f.w.measure({before + 59, kInf}) == wb::Size{before + 48, 72});
    CHECK(f.w.measure({before + 120, kInf}) == wb::Size{before + 120, 24});
    CHECK(f.w.measure({kInf, kInf}) == wb::Size{before + 120, 24});
    // No room: a word a line.
    CHECK(f.w.measure({0, kInf}) == wb::Size{before + 48, 72});
    // The padding comes off the room first.
    f.w.setStylePatch(wb::StylePatch{.padding = wb::Insets{3, 4, 5, 6}, .fontSize = 20});
    f.ctx.update(1);
    CHECK(f.w.measure({before + 68, kInf}) == wb::Size{before + 68, 58});
    CHECK(f.w.measure({before + 67, kInf}) == wb::Size{before + 56, 82});
    f.w.setWrap(false);
    CHECK(f.w.measure({before + 68, kInf}) == wb::Size{before + 128, 34});
}

TEST_CASE_TEMPLATE("toggles: setWrap and a new text lay out again", T, wb::Checkbox, wb::Radio, wb::Switch) {
    const float width = kMark<T>.w + 8 + 60;
    Wrapped<T> f("abcd ef gh", {width, 0}, 20, false);
    CHECK(f.w.bounds().h == doctest::Approx(24));
    f.w.setWrap(true);
    f.ctx.update(0);
    CHECK(f.w.bounds().h == doctest::Approx(48));
    f.w.setText("abcd ef gh ij");
    f.ctx.update(0);
    CHECK(f.w.bounds().h == doctest::Approx(72));
    f.w.setWrap(false);
    f.ctx.update(0);
    CHECK(f.w.bounds().h == doctest::Approx(24));
}

TEST_CASE_TEMPLATE("toggles: the box stands beside the first line", T, wb::Checkbox, wb::Radio, wb::Switch) {
    const wb::Size mark = kMark<T>;
    struct Case {
        float fontSize, cell, line, height;  // height 0: its own
        float boxY, textY;
    };
    const Case cases[] = {
        {20, 12, 24, 0, (24 - mark.h) * 0.5f, 0},    // a line taller than the box
        {20, 12, 24, 100, 26 + (24 - mark.h) * 0.5f, 26},  // with room to spare: the two lines are centred
        {10, 6, 12, 60, 18 + (12 - mark.h) * 0.5f, 18},
        {10, 6, 12, 0, 0, 0},                        // a line shorter than the box: not above the content
        {5, 3, 6, 0, 0, (mark.h - 12) * 0.5f},       // both lines shorter than the box
    };
    for (const Case& c : cases) {
        CAPTURE(c.fontSize);
        CAPTURE(c.height);
        Wrapped<T> f("abcd ef", {mark.w + 8 + 4 * c.cell, c.height}, c.fontSize);
        const auto box = f.painted(kBoxColor);
        const auto text = f.painted(kTextColor);
        REQUIRE(box);
        REQUIRE(text);
        CHECK(box->x == doctest::Approx(0));
        CHECK(box->y == doctest::Approx(c.boxY));
        CHECK(box->w == doctest::Approx(mark.w));
        CHECK(box->h == doctest::Approx(mark.h));
        // Glyphs fill their cells in MonoTestFont's width, and stand in the two lines.
        CHECK(text->x == doctest::Approx(mark.w + 8));
        CHECK(text->y >= c.textY - 0.01f);
        CHECK(text->y < c.textY + c.line);
        CHECK(text->y + text->h > c.textY + c.line);
        CHECK(text->y + text->h <= c.textY + 2 * c.line + 0.01f);
        if (c.height == 0) CHECK(f.w.bounds().h == doctest::Approx(std::max(mark.h, 2 * c.line)));
    }
}

TEST_CASE_TEMPLATE("toggles: in a stretched Row one line and two lines have the same middle", T, wb::Checkbox,
                   wb::Radio, wb::Switch) {
    const float before = kMark<T>.w + 8;
    wb::Context ctx;
    ctx.setFontProvider(std::make_unique<wb::MonoTestFont>());
    auto& w = ctx.createWindow({.size{400, 100}});
    auto& row = w.root().add<wb::Row>();
    constexpr wb::Color kColors[] = {{201, 11, 21, 255}, {21, 11, 201, 255}};
    T* toggles[2] = {};
    for (int i = 0; i < 2; ++i) {
        T& t = row.template add<T>(i == 0 ? "abcd" : "abcd abcd");
        t.setWrap(true);
        t.layout().preferred.w = before + 48;
        t.setStylePatch(wb::StylePatch{.foreground = kColors[i], .padding = wb::Insets{}, .fontSize = 20});
        toggles[i] = &t;
    }
    ctx.update(1);
    float middle[2] = {};
    for (int i = 0; i < 2; ++i) {
        REQUIRE(toggles[i]->bounds().h == doctest::Approx(100));
        float y0 = HUGE_VALF, y1 = -HUGE_VALF;
        for (const auto& v : ctx.paintWindow(w).vertices) {
            if (v.color != kColors[i].packABGR()) continue;
            y0 = std::min(y0, v.pos.y);
            y1 = std::max(y1, v.pos.y);
        }
        REQUIRE(y0 < y1);
        middle[i] = (y0 + y1) * 0.5f;
        CHECK(y1 - y0 == doctest::Approx(i == 0 ? 24.f : 48.f));
    }
    CHECK(middle[0] == doctest::Approx(50));
    CHECK(middle[1] == doctest::Approx(50));
}

TEST_CASE_TEMPLATE("toggles: a wrapped toggle with a padding of its own on each side", T, wb::Checkbox, wb::Radio,
                   wb::Switch) {
    const wb::Size mark = kMark<T>;
    for (const bool room : {false, true}) {  // 32 more than the two lines need, or none
        CAPTURE(room);
        Wrapped<T> f("abcd ef", {3 + mark.w + 8 + 48 + 5, room ? 90.f : 0.f});
        f.w.setStylePatch(wb::StylePatch{.foreground = kTextColor, .padding = wb::Insets{3, 4, 5, 6}, .fontSize = 20});
        f.ctx.update(1);
        CHECK(f.w.bounds().h == doctest::Approx(room ? 90 : 58));
        const auto box = f.painted(kBoxColor);
        const auto text = f.painted(kTextColor);
        REQUIRE(box);
        REQUIRE(text);
        const float top = room ? 20 : 4;
        CHECK(box->x == doctest::Approx(3));
        CHECK(box->y == doctest::Approx(top + (24 - mark.h) * 0.5f));
        CHECK(text->x == doctest::Approx(3 + mark.w + 8));
        CHECK(text->y >= top - 0.01f);
        CHECK(text->y < top + 24);
        CHECK(text->y + text->h > top + 24);
        CHECK(text->y + text->h <= top + 48.01f);
    }
}

TEST_CASE("toggles: a wrapped Switch's thumb stays in its track") {
    Wrapped<wb::Switch> f("abcd ef", {36 + 8 + 48, 0});
    REQUIRE(f.w.bounds().h == doctest::Approx(48));
    CHECK(f.w.thumbRect() == wb::Rect{2, 4, 16, 16});
}

TEST_CASE_TEMPLATE("toggles: a wrapped text that gets too little height is cut at its end", T, wb::Checkbox, wb::Radio,
                   wb::Switch) {
    Wrapped<T> f("abcd ef", {kMark<T>.w + 8 + 48, 30});
    const auto text = f.painted(kTextColor);
    REQUIRE(text);
    CHECK(text->y >= 0);
    CHECK(text->y < 24);
    bool clipped = false;
    for (const auto& c : f.ctx.paintWindow(f.win).commands)
        clipped = clipped || (c.clip.y >= 0 && c.clip.y + c.clip.h <= 30.01f && c.clip.h > 0);
    CHECK(clipped);
}

TEST_CASE_TEMPLATE("toggles: a one-line wrapped toggle looks as an unwrapped one", T, wb::Checkbox, wb::Radio,
                   wb::Switch) {
    for (const float fontSize : {10.f, 20.f})
        for (const wb::Size size : {wb::Size{}, wb::Size{200, 0}, wb::Size{200, 60}, wb::Size{200, 10}}) {
            CAPTURE(fontSize);
            CAPTURE(size.w);
            CAPTURE(size.h);
            Wrapped<T> on("abc de", size, fontSize), off("abc de", size, fontSize, false);
            CHECK(on.w.bounds() == off.w.bounds());
            checkSameDrawList(on.ctx.paintWindow(on.win), off.ctx.paintWindow(off.win));
        }
}

TEST_CASE_TEMPLATE("toggles: a tap on the last line toggles", T, wb::Checkbox, wb::Radio, wb::Switch) {
    const float before = kMark<T>.w + 8;
    Wrapped<T> f("abcd ef", {before + 48, 0});
    int n = 0;
    f.w.onToggle([&](bool) { ++n; });
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Touch, {before + 6, 40}, 0});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Touch, {before + 6, 40}, 0});
    f.ctx.update(0);
    CHECK(f.w.checked());
    CHECK(n == 1);
}

TEST_CASE_TEMPLATE("toggles: a wrapped toggle in a Column and in a Row with minContent", T, wb::Checkbox, wb::Radio,
                   wb::Switch) {
    const float before = kMark<T>.w + 8;
    const wb::StylePatch plain{.padding = wb::Insets{}, .fontSize = 20};
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{before + 60, 400}});
    SUBCASE("in a Column it gets the height its lines need") {
        auto& col = w.root().template add<wb::Column>();
        auto& t = col.template add<T>("abcd ef gh");
        t.setWrap(true);
        t.setStylePatch(plain);
        auto& below = col.template add<wb::Label>("x");
        ctx.update(0);
        CHECK(t.bounds().h == doctest::Approx(48));
        CHECK(below.bounds().y == doctest::Approx(48));
    }
    SUBCASE("in a Row it shrinks to its widest word and no further") {
        auto& row = w.root().template add<wb::Row>();
        auto& t = row.template add<T>("abcd ef gh");
        t.setWrap(true);
        t.setStylePatch(plain);
        t.layout().minContent = true;
        t.layout().crossAlign = wb::Align::Start;
        row.template add<wb::Label>("x").layout().minSize.w = before + 60;  // leaves it no room
        ctx.update(0);
        CHECK(t.bounds().w == doctest::Approx(before + 48));
        CHECK(t.bounds().h == doctest::Approx(72));
    }
}
