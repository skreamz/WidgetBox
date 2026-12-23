#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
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
