#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/toolbar.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, p, 0});
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, p, 0});
    c.update(0);
}

void key(wb::Context& c, wb::Window& w, wb::Key k, wb::Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, m});
    c.queueEvent(w.id(), wb::KeyEvent{k, false, false, m});
    c.update(0);
}

constexpr wb::Modifiers kShift{.shift = true};

bool checked(const wb::Widget& w) { return (w.state() & wb::Checked) != 0; }

wb::Icon icon16() { return wb::Icon{wb::TextureId{1}, {16, 16}}; }

// A 400 x 200 window: a Column holding a Button "before", a Toolbar and a Button "after".
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    wb::Button& before;
    wb::Toolbar& bar;
    wb::Button& after;

    Fixture()
        : win(ctx.createWindow({.size = {400, 200}})),
          col(win.root().add<wb::Column>()),
          before(col.add<wb::Button>("before")),
          bar(col.add<wb::Toolbar>()),
          after(col.add<wb::Button>("after")) {
        ctx.setAppleModifiers(false);
        before.layout().crossAlign = wb::Align::Start;
        after.layout().crossAlign = wb::Align::Start;
    }
    wb::Command& command(std::string id, std::string label, std::optional<wb::Shortcut> s = std::nullopt) {
        return ctx.commands().add(std::move(id), std::move(label), s);
    }
    // Three icon commands a, b, c on the toolbar.
    std::vector<wb::ToolButton*> three() {
        std::vector<wb::ToolButton*> out;
        for (const char* id : {"a", "b", "c"}) out.push_back(&bar.addCommand(command(id, id).setIcon(icon16())));
        ctx.update(0);
        return out;
    }
};

}  // namespace

TEST_CASE("a ToolButton follows its command's enabled, checked, label and icon") {
    Fixture f;
    wb::Command& c = f.command("bold", "&Bold");
    wb::ToolButton& b = f.bar.addCommand(c);
    f.ctx.update(0);
    CHECK(b.typeName() == "ToolButton");
    CHECK(b.role() == wb::Role::ToolButton);
    CHECK(b.focusable());
    CHECK(b.command() == &c);
    CHECK(f.bar.typeName() == "Toolbar");
    CHECK(f.bar.role() == wb::Role::Toolbar);
    CHECK(b.text() == "Bold");
    CHECK_FALSE(b.icon().has_value());
    CHECK(b.enabled());
    CHECK_FALSE(checked(b));
    c.setEnabled(false);
    CHECK_FALSE(b.enabled());
    c.setEnabled(true);
    CHECK(b.enabled());
    c.setCheckable(true).setChecked(true);
    CHECK(checked(b));
    c.setChecked(false);
    CHECK_FALSE(checked(b));
    c.setLabel("&Heavy");
    CHECK(b.text() == "Heavy");
    c.setIcon(icon16());
    REQUIRE(b.icon().has_value());
    CHECK(*b.icon() == icon16());
    c.setIcon(std::nullopt);
    CHECK_FALSE(b.icon().has_value());
}

TEST_CASE("clicking a ToolButton triggers its command") {
    Fixture f;
    int fired = 0, updated = 0;
    wb::Command& c = f.command("run", "Run");
    c.onTriggered([&] { ++fired; });
    c.setUpdater([&](wb::Command&) { ++updated; });
    wb::ToolButton& b = f.bar.addCommand(c);
    f.ctx.update(0);
    click(f.ctx, f.win, b.bounds().center());
    CHECK(fired == 1);
    CHECK(updated >= 1);  // the updater runs before the command is used
    // A disabled command does not fire.
    c.setUpdater(nullptr);
    c.setEnabled(false);
    click(f.ctx, f.win, b.bounds().center());
    CHECK(fired == 1);
    // A checkable command toggles.
    c.setEnabled(true).setCheckable(true);
    click(f.ctx, f.win, b.bounds().center());
    CHECK(c.checked());
    CHECK(checked(b));
    // Space on the focused button triggers it too.
    b.focus();
    key(f.ctx, f.win, wb::Key::Space);
    CHECK(fired == 3);
}

TEST_CASE("a ToolButton's tooltip is the label with the shortcut text") {
    Fixture f;
    wb::Command& c = f.command("save", "Save", wb::Shortcut::parse("Ctrl+S"));
    wb::ToolButton& b = f.bar.addCommand(c);
    f.ctx.update(0);
    CHECK(b.tooltip() == "Save (Ctrl+S)");
    // The mnemonic markup is not shown.
    c.setLabel("&Save");
    CHECK(b.tooltip() == "Save (Ctrl+S)");
    // No shortcut: the label alone.
    c.setShortcut(std::nullopt);
    CHECK(b.tooltip() == "Save");
    c.setShortcut(wb::Shortcut::parse("Ctrl+S"));
    CHECK(b.tooltip() == "Save (Ctrl+S)");
    // A user tooltip wins over later command changes.
    b.setTooltip("Write the file");
    c.setLabel("Store");
    f.ctx.update(0);
    CHECK(b.tooltip() == "Write the file");
    // Also when set through the base class.
    wb::ToolButton& b2 = f.bar.addCommand(f.command("open", "Open"));
    static_cast<wb::Widget&>(b2).setTooltip("Mine");
    f.ctx.commands().find("open")->setLabel("Load");
    f.ctx.update(0);
    CHECK(b2.tooltip() == "Mine");
    // The shortcut text follows the context's Apple modifier mode, also for a button built
    // before it was in the window.
    f.ctx.setAppleModifiers(true);
    wb::Command& p = f.command("print", "Print", wb::Shortcut::parse("Primary+P"));
    wb::ToolButton& b3 = f.bar.addCommand(p);
    f.ctx.update(0);
    CHECK(b3.tooltip() == "Print (" + p.shortcut()->text(true) + ")");
    CHECK(b3.tooltip() != "Print (" + p.shortcut()->text(false) + ")");
}

TEST_CASE("a removed command disables its ToolButton") {
    Fixture f;
    int fired = 0;
    wb::Command& c = f.command("cut", "Cut");
    c.onTriggered([&] { ++fired; });
    wb::ToolButton& b = f.bar.addCommand(c);
    f.ctx.update(0);
    b.focus();
    REQUIRE(b.hasFocus());
    CHECK(f.ctx.commands().remove("cut"));
    f.ctx.update(0);
    CHECK(b.command() == nullptr);
    CHECK_FALSE(b.enabled());
    CHECK(b.text() == "Cut");  // keeps its last text
    click(f.ctx, f.win, b.bounds().center());
    key(f.ctx, f.win, wb::Key::Space);
    CHECK(fired == 0);
    // A command removed from its own trigger (the button stays safe).
    wb::Command& d = f.command("self", "Self");
    wb::ToolButton& b2 = f.bar.addCommand(d);
    d.onTriggered([&] { f.ctx.commands().remove("self"); });
    f.ctx.update(0);
    click(f.ctx, f.win, b2.bounds().center());
    CHECK(b2.command() == nullptr);
    CHECK_FALSE(b2.enabled());
    // A button removed from its own command's trigger.
    wb::Command& e = f.command("gone", "Gone");
    wb::ToolButton& b3 = f.bar.addCommand(e);
    e.onTriggered([&] { b3.remove(); });
    f.ctx.update(0);
    const std::size_t n = f.bar.children().size();
    click(f.ctx, f.win, b3.bounds().center());
    CHECK(f.bar.children().size() == n - 1);
    e.setLabel("still alive");  // no dangling connection
}

TEST_CASE("icon-only when the command has an icon, text when it has none") {
    Fixture f;
    wb::Command& withIcon = f.command("i", "Iconic");
    withIcon.setIcon(icon16());
    wb::ToolButton& b = f.bar.addCommand(withIcon);
    wb::ToolButton& t = f.bar.addCommand(f.command("t", "Textual"));
    f.ctx.update(0);
    REQUIRE(b.style().padding.left == doctest::Approx(6));
    const wb::Size si = b.measure({1000, 1000});
    CHECK(si.w == doctest::Approx(28));
    CHECK(si.h == doctest::Approx(28));
    const wb::Size st = t.measure({1000, 1000});
    CHECK(st.w > 28);
    const float textW = st.w - 12;
    // Both: the icon, a gap of 4, then the text.
    wb::ToolButton& both = f.bar.addCommand(f.command("b", "Textual").setIcon(icon16()));
    both.setShowText(true);
    f.ctx.update(0);
    CHECK(both.measure({1000, 1000}).w == doctest::Approx(12 + 16 + 4 + textW));
    both.setShowText(false);
    CHECK(both.measure({1000, 1000}).w == doctest::Approx(28));
}

TEST_CASE("Tab enters a toolbar once, at the last focused item") {
    Fixture f;
    auto t = f.three();
    f.before.focus();
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(t[0]->hasFocus());  // nothing focused yet: the first item
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(f.after.hasFocus());
    key(f.ctx, f.win, wb::Key::Tab, kShift);
    CHECK(t[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Right);
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(t[2]->hasFocus());
    f.before.focus();
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(t[2]->hasFocus());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(f.after.hasFocus());
    key(f.ctx, f.win, wb::Key::Tab, kShift);
    CHECK(t[2]->hasFocus());
    key(f.ctx, f.win, wb::Key::Tab, kShift);
    CHECK(f.before.hasFocus());
    // A disabled current item hands the Tab stop to the first enabled one.
    f.ctx.commands().find("c")->setEnabled(false);
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(t[0]->hasFocus());
}

TEST_CASE("Left and Right move between toolbar items and wrap") {
    Fixture f;
    auto t = f.three();
    // A plain Left binding still sees nothing: the toolbar uses the arrows.
    int bound = 0;
    auto kb = f.ctx.commands().bindKey(*wb::Shortcut::parse("Left"), wb::ShortcutScope::application(), [&] {
        ++bound;
        return true;
    });
    t[0]->focus();
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(t[1]->hasFocus());
    key(f.ctx, f.win, wb::Key::Right);
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(t[0]->hasFocus());  // wrapped
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(t[2]->hasFocus());  // wrapped back
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(t[1]->hasFocus());
    CHECK(bound == 0);
    // Disabled items are skipped.
    f.ctx.commands().find("a")->setEnabled(false);
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(t[2]->hasFocus());
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(t[1]->hasFocus());
    // Up and Down are not the toolbar's in a horizontal toolbar (spatial navigation).
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(f.after.hasFocus());
}

TEST_CASE("Up and Down move between the items of a vertical toolbar") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& bar = win.root().add<wb::Toolbar>(wb::Orientation::Vertical);
    std::vector<wb::ToolButton*> t;
    for (const char* id : {"a", "b"}) t.push_back(&bar.addCommand(ctx.commands().add(id, id).setIcon(icon16())));
    wb::Separator& sep = bar.addSeparator();
    CHECK(sep.orientation() == wb::Orientation::Horizontal);
    ctx.update(0);
    CHECK(t[1]->bounds().y == doctest::Approx(t[0]->bounds().y + 28 + 2));
    CHECK(t[1]->bounds().x == doctest::Approx(t[0]->bounds().x));
    t[0]->focus();
    key(ctx, win, wb::Key::Down);
    CHECK(t[1]->hasFocus());
    key(ctx, win, wb::Key::Down);
    CHECK(t[0]->hasFocus());
    key(ctx, win, wb::Key::Up);
    CHECK(t[1]->hasFocus());
}

TEST_CASE("a toolbar clips items past its end, and setWrap flows them onto a second row") {
    Fixture f;
    f.bar.layout().crossAlign = wb::Align::Start;
    f.bar.layout().preferred.w = 100;
    std::vector<wb::ToolButton*> t;
    for (const char* id : {"a", "b", "c", "d", "e"})
        t.push_back(&f.bar.addCommand(f.command(id, id).setIcon(icon16())));
    f.ctx.update(0);
    REQUIRE(f.bar.bounds().w == doctest::Approx(100));
    CHECK(f.bar.bounds().h == doctest::Approx(28 + 4));
    CHECK(t[0]->bounds().x == doctest::Approx(f.bar.bounds().x + 2));
    CHECK(t[1]->bounds().x == doctest::Approx(t[0]->bounds().x + 28 + 2));
    CHECK(t[3]->bounds().y == doctest::Approx(t[0]->bounds().y));
    CHECK(t[3]->visibleBounds().w < 28);
    CHECK(t[4]->visibleBounds().w == doctest::Approx(0));
    // Clipped at the start of the trailing padding, not at the toolbar's edge.
    CHECK(t[3]->visibleBounds().x + t[3]->visibleBounds().w == doctest::Approx(f.bar.bounds().x + 100 - 2));
    // The first button keeps its full bounds (the leading padding stays room for its ring).
    CHECK(t[0]->visibleBounds().w == doctest::Approx(28));
    CHECK(t[0]->visibleBounds().h == doctest::Approx(28));
    f.bar.setWrap(true);
    f.ctx.update(0);
    CHECK(t[2]->bounds().y == doctest::Approx(t[0]->bounds().y));
    CHECK(t[3]->bounds().y == doctest::Approx(t[0]->bounds().y + 28 + 2));
    CHECK(t[3]->bounds().x == doctest::Approx(t[0]->bounds().x));
    CHECK(t[4]->bounds().x == doctest::Approx(t[1]->bounds().x));
    CHECK(f.bar.bounds().h == doctest::Approx(28 + 2 + 28 + 4));
    CHECK(t[3]->visibleBounds().w == doctest::Approx(28));
    // The spacing applies between items and rows.
    f.bar.setSpacing(0);
    f.ctx.update(0);
    CHECK(t[1]->bounds().x == doctest::Approx(t[0]->bounds().x + 28));
}

TEST_CASE("a separator in a horizontal toolbar is vertical and spans the row") {
    Fixture f;
    auto t = f.three();
    wb::Separator& sep = f.bar.addSeparator();
    f.ctx.update(0);
    CHECK(sep.orientation() == wb::Orientation::Vertical);
    CHECK(sep.bounds().h == doctest::Approx(28));
    CHECK(sep.bounds().x == doctest::Approx(t[2]->bounds().x + 28 + 2));
}

TEST_CASE("menu bar titles are not Tab stops") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& before = col.add<wb::Button>("before");
    auto& bar = col.add<wb::MenuBar>();
    auto& after = col.add<wb::Button>("after");
    bar.addMenu("&File").addAction("New", [] {});
    bar.addMenu("&Edit").addAction("Undo", [] {});
    ctx.update(0);
    std::vector<wb::MenuBarItem*> titles;
    for (auto& c : bar.children())
        if (auto* t = dynamic_cast<wb::MenuBarItem*>(c.get())) titles.push_back(t);
    REQUIRE(titles.size() == 2);
    for (auto* t : titles) CHECK(wb::test::skipsTab(*t));
    before.focus();
    key(ctx, win, wb::Key::Tab);
    CHECK(after.hasFocus());
    key(ctx, win, wb::Key::Tab, kShift);
    CHECK(before.hasFocus());
    // F10 still focuses a title (through focus()), and Tab leaves the bar.
    key(ctx, win, wb::Key::F10);
    REQUIRE(titles[0]->hasFocus());
    key(ctx, win, wb::Key::Tab);
    CHECK(after.hasFocus());
}

namespace {

// Five 28-wide icon buttons in a 100-wide toolbar: the fourth partly shows, the fifth not at all.
struct Clipped : Fixture {
    std::vector<wb::ToolButton*> t;
    std::vector<int> fired = std::vector<int>(5, 0);
    Clipped() {
        bar.layout().crossAlign = wb::Align::Start;
        bar.layout().preferred.w = 100;
        const char* ids[] = {"a", "b", "c", "d", "e"};
        for (int i = 0; i < 5; ++i) {
            wb::Command& c = command(ids[i], ids[i]).setIcon(icon16());
            c.onTriggered([this, i] { ++fired[static_cast<std::size_t>(i)]; });
            t.push_back(&bar.addCommand(c));
        }
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("arrow keys skip fully clipped toolbar buttons but reach partly visible ones") {
    Clipped f;
    REQUIRE(f.t[3]->visibleBounds().w > 0);
    REQUIRE(f.t[4]->visibleBounds().empty());
    f.t[2]->focus();
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.t[3]->hasFocus());  // partly visible
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.t[0]->hasFocus());  // the fully clipped fifth is skipped, wrapping
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(f.t[3]->hasFocus());
}

TEST_CASE("clicking a clipped toolbar button's hidden part does not activate it") {
    Clipped f;
    const wb::Rect b3 = f.t[3]->bounds();
    const float y = b3.y + b3.h * 0.5f;
    const float barRight = f.bar.bounds().x + f.bar.bounds().w;
    // Outside the toolbar, inside the button's bounds.
    REQUIRE(b3.x + b3.w > barRight + 5);
    click(f.ctx, f.win, {barRight + 5, y});
    // In the toolbar's trailing padding, inside the button's bounds.
    click(f.ctx, f.win, {barRight - 1, y});
    // The fully clipped button, inside the toolbar's height.
    click(f.ctx, f.win, f.t[4]->bounds().center());
    CHECK(f.fired == std::vector<int>{0, 0, 0, 0, 0});
    // Its visible part still works.
    click(f.ctx, f.win, {b3.x + 2, y});
    CHECK(f.fired == std::vector<int>{0, 0, 0, 1, 0});
}

TEST_CASE("hiding or removing the focused toolbar button, then Tab") {
    Fixture f;
    auto t = f.three();
    t[1]->focus();  // the current item
    t[1]->setVisible(false);
    f.ctx.update(0);
    CHECK_FALSE(t[1]->hasFocus());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(f.before.hasFocus());  // focus was nowhere: Tab starts at the first stop
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(t[0]->hasFocus());  // the hidden current item hands the stop to the first one
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(f.after.hasFocus());
    // Shown again, it is no longer current (t[0] took focus since).
    t[1]->setVisible(true);
    f.ctx.update(0);
    f.before.focus();
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(t[0]->hasFocus());
    // Removing the focused current item.
    key(f.ctx, f.win, wb::Key::Right);
    key(f.ctx, f.win, wb::Key::Right);
    REQUIRE(t[2]->hasFocus());
    t[2]->remove();
    f.ctx.update(0);
    REQUIRE(f.bar.children().size() == 2);
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(f.before.hasFocus());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(t[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(f.after.hasFocus());
}

TEST_CASE("arrow keys move across the rows of a wrapped toolbar") {
    Clipped f;
    f.bar.setWrap(true);
    f.ctx.update(0);
    REQUIRE(f.t[3]->bounds().y > f.t[2]->bounds().y);
    f.t[2]->focus();
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.t[3]->hasFocus());  // first of the second row
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.t[4]->hasFocus());  // no longer clipped
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.t[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(f.t[4]->hasFocus());
    key(f.ctx, f.win, wb::Key::Left);
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(f.t[2]->hasFocus());  // back to the first row
}

TEST_CASE("a toolbar arrow whose target refuses focus is not used") {
    Fixture f;
    auto t = f.three();
    // b's focus handler sends focus on to `before` at once.
    t[1]->focused.connect([&] { f.before.focus(); });
    t[0]->focus();
    key(f.ctx, f.win, wb::Key::Right);
    // Unused by the toolbar, Right went on to spatial navigation, which moves right of
    // `before` (down and to the right, to c). Had the toolbar used it, focus would stay on
    // `before`.
    CHECK_FALSE(f.before.hasFocus());
    CHECK(t[2]->hasFocus());
}
