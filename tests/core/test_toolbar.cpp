#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"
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

void move(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, p});
    c.update(0);
}

void key(wb::Context& c, wb::Window& w, wb::Key k, wb::Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, m});
    c.queueEvent(w.id(), wb::KeyEvent{k, false, false, m});
    c.update(0);
}

constexpr wb::Modifiers kShift{.shift = true};

bool checked(const wb::Widget& w) { return w.state().has(wb::WidgetState::Checked); }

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

TEST_CASE("a toolbar hides the items past its end behind the overflow button, and setWrap flows them onto a second row") {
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
    // 96 inside the padding: two items (58), then the spacing and the 28-square button (88);
    // a third would end at 88 + 30 > 96. The rest are hidden, not clipped.
    CHECK(t[1]->visibleBounds().w == doctest::Approx(28));
    for (int i = 2; i < 5; ++i) CHECK(t[static_cast<std::size_t>(i)]->visibleBounds().empty());
    CHECK(f.bar.overflowItems() == std::vector<wb::Widget*>{t[2], t[3], t[4]});
    wb::ToolbarOverflow* more = f.bar.overflowButton();
    REQUIRE(more != nullptr);
    CHECK(more->visibleBounds().w == doctest::Approx(28));
    CHECK(more->visibleBounds().h == doctest::Approx(28));
    // At the end of the line, before the trailing padding.
    CHECK(more->bounds().x + 28 == doctest::Approx(f.bar.bounds().x + 100 - 2));
    // The first button keeps its full bounds (the leading padding stays room for its ring).
    CHECK(t[0]->visibleBounds().w == doctest::Approx(28));
    CHECK(t[0]->visibleBounds().h == doctest::Approx(28));
    f.bar.setWrap(true);
    f.ctx.update(0);
    CHECK_FALSE(more->visible());
    CHECK(f.bar.overflowItems().empty());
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

// Five 28-wide icon buttons in a 100-wide toolbar: two show, three are in the overflow menu.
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

TEST_CASE("arrow keys skip the toolbar buttons hidden for lack of room") {
    Clipped f;
    REQUIRE(f.t[1]->visibleBounds().w > 0);
    REQUIRE(f.t[2]->visibleBounds().empty());
    REQUIRE(f.bar.overflowButton() != nullptr);
    f.t[1]->focus();
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.bar.overflowButton()->hasFocus());  // the hidden ones are skipped
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.t[0]->hasFocus());  // wrapping
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(f.bar.overflowButton()->hasFocus());
}

TEST_CASE("clicking where a hidden toolbar button lies does not activate it") {
    Clipped f;
    const wb::Rect b1 = f.t[1]->bounds();
    const float y = b1.y + b1.h * 0.5f;
    // Between the last shown button and the overflow button, and past the toolbar.
    click(f.ctx, f.win, {b1.x + b1.w + 4, y});
    click(f.ctx, f.win, {f.bar.bounds().x + f.bar.bounds().w + 5, y});
    for (int i = 2; i < 5; ++i) click(f.ctx, f.win, f.t[static_cast<std::size_t>(i)]->bounds().center());
    CHECK(f.fired == std::vector<int>{0, 0, 0, 0, 0});
    click(f.ctx, f.win, b1.center());
    CHECK(f.fired == std::vector<int>{0, 1, 0, 0, 0});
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

namespace {

// A 140-wide toolbar (spacing 2, padding 2) of six 32-square ToolButtons bound to c0..c5.
struct Overflowing : Fixture {
    std::vector<wb::ToolButton*> t;
    std::vector<wb::Command*> c;
    std::vector<int> fired = std::vector<int>(6, 0);
    Overflowing() {
        bar.layout().crossAlign = wb::Align::Start;
        bar.layout().preferred.w = 140;
        bar.setSpacing(2);
        for (int i = 0; i < 6; ++i) {
            const std::string id = "c" + std::to_string(i);
            wb::Command& cmd = command(id, "Command " + std::to_string(i));
            cmd.onTriggered([this, i] { ++fired[static_cast<std::size_t>(i)]; });
            c.push_back(&cmd);
            wb::ToolButton& b = bar.addCommand(cmd);
            b.layout().preferred = wb::Size{32, 32};
            t.push_back(&b);
        }
        ctx.update(0);
    }
    std::vector<wb::MenuItem*> menuItems() const {
        std::vector<wb::MenuItem*> out;
        if (wb::Menu* m = bar.overflowMenu()) collect(*m, out);
        return out;
    }
    static void collect(const wb::Widget& w, std::vector<wb::MenuItem*>& out) {
        for (auto& ch : w.children()) {
            if (auto* it = dynamic_cast<wb::MenuItem*>(ch.get())) out.push_back(it);
            collect(*ch, out);
        }
    }
};

}  // namespace

TEST_CASE("a toolbar too narrow for its buttons shows an overflow button listing the hidden commands") {
    Overflowing f;
    REQUIRE(f.bar.style().padding.left == doctest::Approx(2));
    wb::ToolbarOverflow* more = f.bar.overflowButton();
    REQUIRE(more != nullptr);
    CHECK(more->typeName() == "ToolbarOverflow");
    CHECK(more->role() == wb::Role::ToolButton);
    CHECK(more->focusable());
    CHECK(more->tooltip() == "More");
    CHECK(more->parent() == &f.bar);
    CHECK(f.bar.children().back().get() == more);
    // 136 inside the padding: 3 x 32 + 2 x 2, then the spacing and the 32-square button (134).
    CHECK_FALSE(more->visibleBounds().empty());
    CHECK(more->visibleBounds().w == doctest::Approx(32));
    CHECK(more->visibleBounds().h == doctest::Approx(32));
    for (int i = 0; i < 3; ++i) CHECK(f.t[static_cast<std::size_t>(i)]->visibleBounds().w == doctest::Approx(32));
    CHECK(f.bar.overflowItems() == std::vector<wb::Widget*>{f.t[3], f.t[4], f.t[5]});
    for (int i = 3; i < 6; ++i) {
        CHECK(f.t[static_cast<std::size_t>(i)]->visible());  // not setVisible(false)
        CHECK(f.t[static_cast<std::size_t>(i)]->visibleBounds().empty());  // none partly painted
    }
    CHECK(f.bar.overflowMenu() == nullptr);  // created on first open
    click(f.ctx, f.win, more->bounds().center());
    wb::Menu* menu = f.bar.overflowMenu();
    REQUIRE(menu != nullptr);
    CHECK(menu->parent() == &f.win.overlay());
    REQUIRE(menu->isOpen());
    auto items = f.menuItems();
    REQUIRE(items.size() == 3);
    CHECK(items[0]->text() == "Command 3");
    CHECK(items[1]->text() == "Command 4");
    CHECK(items[2]->text() == "Command 5");
    CHECK(items[1]->command() == f.c[4]);
    f.ctx.update(0);
    click(f.ctx, f.win, items[1]->bounds().center());
    CHECK(f.fired == std::vector<int>{0, 0, 0, 0, 1, 0});
    CHECK_FALSE(menu->isOpen());
    // Wider: everything fits and the button hides.
    f.bar.layout().preferred.w = 300;
    f.ctx.update(0);
    CHECK_FALSE(more->visible());
    CHECK(f.bar.overflowItems().empty());
    CHECK(f.t[5]->visibleBounds().w == doctest::Approx(32));
    // Narrower again: the same button comes back, still last.
    f.bar.layout().preferred.w = 140;
    f.ctx.update(0);
    CHECK(f.bar.overflowButton() == more);
    CHECK(more->visible());
    CHECK(f.bar.overflowItems().size() == 3);
}

TEST_CASE("the overflow button is reached by the arrow keys and opens its menu with Enter or Down") {
    Overflowing f;
    wb::ToolbarOverflow* more = f.bar.overflowButton();
    REQUIRE(more != nullptr);
    f.t[2]->focus();
    key(f.ctx, f.win, wb::Key::Right);
    REQUIRE(more->hasFocus());
    key(f.ctx, f.win, wb::Key::Enter);
    f.ctx.update(0);
    REQUIRE(f.bar.overflowMenu() != nullptr);
    REQUIRE(f.bar.overflowMenu()->isOpen());
    auto items = f.menuItems();
    REQUIRE(items.size() == 3);
    CHECK(items[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK_FALSE(f.bar.overflowMenu()->isOpen());
    CHECK(more->hasFocus());  // focus returns to the button
    key(f.ctx, f.win, wb::Key::Down);
    REQUIRE(f.bar.overflowMenu()->isOpen());
    CHECK(f.menuItems()[0]->hasFocus());
    key(f.ctx, f.win, wb::Key::Escape);
    key(f.ctx, f.win, wb::Key::Space);
    CHECK(f.bar.overflowMenu()->isOpen());
    key(f.ctx, f.win, wb::Key::Escape);
    // Left goes back to the last shown button; Right from the button wraps to the first.
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(f.t[2]->hasFocus());
    key(f.ctx, f.win, wb::Key::Right);
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.t[0]->hasFocus());
}

TEST_CASE("a press on the overflow button leaves the focus where it is") {
    Overflowing f;
    auto& field = f.col.add<wb::TextField>();
    f.ctx.update(0);
    field.focus();
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"abc"});
    f.ctx.update(0);
    REQUIRE(field.text() == "abc");
    // An Undo of the text in the overflow menu, as an editor's toolbar has.
    f.c[3]->setUpdater([&](wb::Command& c) { c.setEnabled(f.win.canPerformEdit(wb::EditAction::Undo)); });
    f.c[3]->onTriggered([&] { f.win.performEdit(wb::EditAction::Undo); });
    const wb::Vec2 at = f.bar.overflowButton()->bounds().center();
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, at, 0});
    f.ctx.update(0);
    CHECK(field.hasFocus());
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, at, 0});
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(f.bar.overflowMenu() != nullptr);
    REQUIRE(f.bar.overflowMenu()->isOpen());
    const auto items = f.menuItems();
    REQUIRE(items.size() == 3);
    CHECK(items[0]->enabled());
    click(f.ctx, f.win, items[0]->bounds().center());
    CHECK(f.fired[3] == 1);
    CHECK(field.text().empty());
    CHECK(field.hasFocus());
    // Closed without a choice, the menu gives the focus back to the field too.
    click(f.ctx, f.win, at);
    REQUIRE(f.bar.overflowMenu()->isOpen());
    key(f.ctx, f.win, wb::Key::Escape);
    CHECK(field.hasFocus());
}

TEST_CASE("the overflow button's menu commits a half-typed entry") {
    Overflowing f;
    auto& n = f.col.add<wb::NumberField>(5.0);
    f.ctx.update(0);
    n.focus();
    n.selectAll();
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"12"});
    f.ctx.update(0);
    REQUIRE(n.value() == 5.0);
    double seen = 0;
    f.c[4]->onTriggered([&] { seen = n.value(); });
    click(f.ctx, f.win, f.bar.overflowButton()->bounds().center());
    f.ctx.update(0);
    REQUIRE(f.bar.overflowMenu()->isOpen());
    CHECK(n.value() == 12.0);
    REQUIRE(f.menuItems().size() == 3);
    click(f.ctx, f.win, f.menuItems()[1]->bounds().center());
    CHECK(seen == 12.0);
}

TEST_CASE("no overflow button when everything fits or with wrap") {
    Fixture f;
    f.bar.layout().crossAlign = wb::Align::Start;
    auto t = f.three();
    CHECK(f.bar.overflowButton() == nullptr);
    CHECK(f.bar.overflowItems().empty());
    Overflowing g;
    g.bar.setWrap(true);
    g.ctx.update(0);
    // Created by the narrow layout, hidden with wrap.
    REQUIRE(g.bar.overflowButton() != nullptr);
    CHECK_FALSE(g.bar.overflowButton()->visible());
    CHECK(g.bar.overflowItems().empty());
    for (auto* b : g.t) CHECK(b->visibleBounds().w == doctest::Approx(32));
    // A toolbar that wraps from the start never creates one.
    Fixture h;
    h.bar.layout().crossAlign = wb::Align::Start;
    h.bar.layout().preferred.w = 60;
    h.bar.setWrap(true);
    h.three();
    CHECK(h.bar.overflowButton() == nullptr);
}

TEST_CASE("a hidden command's state follows into the overflow menu") {
    Overflowing f;
    f.c[4]->setEnabled(false);
    click(f.ctx, f.win, f.bar.overflowButton()->bounds().center());
    auto items = f.menuItems();
    REQUIRE(items.size() == 3);
    CHECK(items[0]->enabled());
    CHECK_FALSE(items[1]->enabled());
    f.ctx.update(0);
    click(f.ctx, f.win, items[1]->bounds().center());
    CHECK(f.fired == std::vector<int>{0, 0, 0, 0, 0, 0});
    // Enabled while open: the item follows.
    f.c[4]->setEnabled(true);
    CHECK(items[1]->enabled());
}

TEST_CASE("removing the toolbar while its overflow menu is open is safe") {
    Overflowing f;
    click(f.ctx, f.win, f.bar.overflowButton()->bounds().center());
    REQUIRE(f.bar.overflowMenu() != nullptr);
    REQUIRE(f.bar.overflowMenu()->isOpen());
    f.bar.remove();
    f.ctx.update(0);
    bool openMenu = false;
    for (auto& ch : f.win.overlay().children())
        if (auto* m = dynamic_cast<wb::Menu*>(ch.get()); m && m->isOpen()) openMenu = true;
    CHECK_FALSE(openMenu);
    bool anyMenu = false;
    for (auto& ch : f.win.overlay().children())
        if (dynamic_cast<wb::Menu*>(ch.get())) anyMenu = true;
    CHECK_FALSE(anyMenu);  // the menu went with the toolbar
    for (wb::Command* c : f.c) c->setEnabled(false);  // no dangling item connection
    f.ctx.update(0);
}

TEST_CASE("the overflow button uses the ToolButton look of the built-in rules") {
    Overflowing f;
    f.ctx.setTheme(wb::themes::editorDark());
    f.ctx.update(1);
    const wb::ThemeTokens& k = f.ctx.theme().tokens();
    wb::ToolbarOverflow* more = f.bar.overflowButton();
    REQUIRE(more != nullptr);
    CHECK(more->style().padding == wb::Insets::all(k.controlPadY));
    CHECK(more->style().radius == k.radiusSm);
    CHECK(more->style().foreground == k.palette.text);
    CHECK(more->style().background.a == 0);
    // Hovered: the ToolButton highlight.
    move(f.ctx, f.win, more->bounds().center());
    f.ctx.update(1);
    wb::Color hl = k.palette.primary;
    hl.a = 0x33;
    CHECK(more->style().background == hl);
    // Pressed: the press mix, as a pressed ToolButton.
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, f.t[0]->bounds().center(), 0});
    f.ctx.update(1);
    const wb::Color pressedTool = f.t[0]->style().background;
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, {390, 190}, 0});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, more->bounds().center(), 0});
    f.ctx.update(1);
    CHECK(more->style().background == pressedTool);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, {390, 190}, 0});
    f.ctx.update(1);
    // Disabled: the muted text.
    more->setEnabled(false);
    f.ctx.update(1);
    CHECK(more->style().foreground == k.palette.textMuted);
}

TEST_CASE("the focused overflow button hands focus to the last item when everything fits again") {
    Overflowing f;
    wb::ToolbarOverflow* more = f.bar.overflowButton();
    REQUIRE(more != nullptr);
    more->focus();
    REQUIRE(more->hasFocus());
    f.bar.layout().preferred.w = 300;
    f.ctx.update(0);
    CHECK_FALSE(more->visible());
    CHECK(f.t[5]->hasFocus());
    // Narrower than one button and the overflow: the first item is the fallback.
    f.bar.layout().preferred.w = 140;
    f.ctx.update(0);
    more->focus();
    REQUIRE(more->hasFocus());
    for (wb::Command* c : f.c) f.ctx.commands().remove(c->id());  // nothing left to list
    f.bar.layout().preferred.w = 20;
    f.ctx.update(0);
    CHECK_FALSE(more->visible());
    CHECK(f.t[0]->hasFocus() == false);  // disabled now: not a focus target
}

TEST_CASE("a hidden item holding focus hands it to the overflow button") {
    Overflowing f;
    f.t[1]->focus();
    f.bar.layout().preferred.w = 70;  // 66 inside: one button, then the overflow
    f.ctx.update(0);
    REQUIRE(f.bar.overflowItems().size() == 5);
    CHECK(f.t[1]->visibleBounds().empty());
    CHECK(f.bar.overflowButton()->hasFocus());
}

TEST_CASE("no overflow button when no hidden item gives the menu an entry") {
    Fixture f;
    f.bar.layout().crossAlign = wb::Align::Start;
    f.bar.layout().preferred.w = 140;
    auto t = f.three();
    auto& wide = f.bar.add<wb::Button>("wide");
    wide.layout().preferred = wb::Size{80, 28};
    f.ctx.update(0);
    // 136 inside: the three icons end at 88; the 80-wide button does not fit.
    CHECK(f.bar.overflowButton() == nullptr);
    CHECK(f.bar.overflowItems() == std::vector<wb::Widget*>{&wide});
    CHECK(wide.visibleBounds().empty());
    CHECK(t[2]->visibleBounds().w == doctest::Approx(28));
    // Hidden ToolButtons whose commands were removed list nothing either.
    Overflowing g;
    REQUIRE(g.bar.overflowButton() != nullptr);
    REQUIRE(g.bar.overflowButton()->visible());
    for (int i = 3; i < 6; ++i) g.ctx.commands().remove(g.c[static_cast<std::size_t>(i)]->id());
    g.ctx.update(0);
    CHECK_FALSE(g.bar.overflowButton()->visible());
    click(g.ctx, g.win, g.bar.overflowButton()->bounds().center());
    CHECK((g.bar.overflowMenu() == nullptr || !g.bar.overflowMenu()->isOpen()));
}

TEST_CASE("a vertical toolbar's overflow button opens its menu with Right, beside it") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& row = win.root().add<wb::Row>();
    auto& bar = row.add<wb::Toolbar>(wb::Orientation::Vertical);
    bar.layout().crossAlign = wb::Align::Start;
    bar.layout().preferred = wb::Size{32, 100};
    std::vector<wb::ToolButton*> t;
    for (const char* id : {"a", "b", "c", "d", "e"})
        t.push_back(&bar.addCommand(ctx.commands().add(id, id).setIcon(icon16())));
    ctx.update(0);
    wb::ToolbarOverflow* more = bar.overflowButton();
    REQUIRE(more != nullptr);
    REQUIRE(more->visible());
    CHECK(more->bounds().h == doctest::Approx(more->bounds().w));
    t[1]->focus();
    key(ctx, win, wb::Key::Down);
    REQUIRE(more->hasFocus());
    key(ctx, win, wb::Key::Right);
    ctx.update(0);
    REQUIRE(bar.overflowMenu() != nullptr);
    REQUIRE(bar.overflowMenu()->isOpen());
    CHECK(bar.overflowMenu()->bounds().x >= more->bounds().x + more->bounds().w - 0.5f);
    std::vector<wb::MenuItem*> items;
    Overflowing::collect(*bar.overflowMenu(), items);
    REQUIRE(items.size() == 3);
    CHECK(items[0]->hasFocus());
}

TEST_CASE("a toolbar moved to another window takes its overflow menu along") {
    Overflowing f;
    click(f.ctx, f.win, f.bar.overflowButton()->bounds().center());
    wb::Menu* menu = f.bar.overflowMenu();
    REQUIRE(menu != nullptr);
    key(f.ctx, f.win, wb::Key::Escape);
    wb::Window& w2 = f.ctx.createWindow({.size = {400, 200}});
    auto& col2 = w2.root().add<wb::Column>();
    REQUIRE(f.bar.moveTo(col2));
    f.ctx.update(0);
    CHECK(f.bar.overflowMenu() == menu);
    CHECK(menu->parent() == &w2.overlay());
    REQUIRE(f.bar.overflowButton() != nullptr);
    click(f.ctx, w2, f.bar.overflowButton()->bounds().center());
    CHECK(menu->isOpen());
    CHECK(f.menuItems().size() == 3);
}
