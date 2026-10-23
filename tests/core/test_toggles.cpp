#include <doctest/doctest.h>

#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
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
    CHECK((cb.state() & wb::Checked) != 0);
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
