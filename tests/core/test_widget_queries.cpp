#include <doctest/doctest.h>

#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {

void move(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, p});
    c.update(0);
}

// root
//   col (Column)
//     a (Label "x")
//     row (Row)
//       b (Button "x")
//       c (Label)
//     d (Button)
struct Tree {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::Label& a = col.add<wb::Label>("a");
    wb::Row& row = col.add<wb::Row>();
    wb::Button& b = row.add<wb::Button>("b");
    wb::Label& c = row.add<wb::Label>("c");
    wb::Button& d = col.add<wb::Button>("d");
    Tree() {
        a.setTag("x");
        b.setTag("x");
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("findChild is depth-first in child order") {
    Tree t;
    CHECK(t.col.findChild() == &t.a);
    CHECK(t.row.findChild() == &t.b);
    CHECK(t.col.findChild<wb::Row>() == &t.row);
    CHECK(t.c.findChild() == nullptr);  // no children
    // Depth-first: the row's children come before the column's later child d.
    CHECK(t.col.findChild<wb::Button>() == &t.b);
}

TEST_CASE("findChild filters by tag") {
    Tree t;
    CHECK(t.col.findChild({}, true) == &t.a);
    CHECK(t.col.findChild("x") == &t.a);
    CHECK(t.col.findChild<wb::Button>("x") == &t.b);
    CHECK(t.col.findChild("nope") == nullptr);
    CHECK(t.win.root().findChild<wb::Label>("x") == &t.a);
}

TEST_CASE("findChild non-recursive looks at direct children only") {
    Tree t;
    CHECK(t.col.findChild<wb::Button>({}, false) == &t.d);
    CHECK(t.col.findChild<wb::Button>("x", false) == nullptr);
    CHECK(t.win.root().findChild<wb::Label>({}, false) == nullptr);
}

TEST_CASE("findChild filters by type: a Button inside Columns") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& outer = win.root().add<wb::Column>();
    auto& inner = outer.add<wb::Column>();
    inner.add<wb::Label>("l");
    auto& deep = inner.add<wb::Column>();
    auto& btn = deep.add<wb::Button>("ok");
    CHECK(outer.findChild<wb::Button>() == &btn);
    CHECK(win.root().findChild<wb::Button>() == &btn);
    CHECK(outer.findChild<wb::Slider>() == nullptr);
}

TEST_CASE("findChildren order and count") {
    Tree t;
    const std::vector<wb::Widget*> all = t.col.findChildren();
    CHECK(all == std::vector<wb::Widget*>{&t.a, &t.row, &t.b, &t.c, &t.d});
    const std::vector<wb::Button*> buttons = t.col.findChildren<wb::Button>();
    CHECK(buttons == std::vector<wb::Button*>{&t.b, &t.d});
    CHECK(t.col.findChildren("x").size() == 2);
    CHECK(t.col.findChildren<wb::Label>("x") == std::vector<wb::Label*>{&t.a});
    CHECK(t.col.findChildren({}, false) == std::vector<wb::Widget*>{&t.a, &t.row, &t.d});
    CHECK(t.c.findChildren().empty());
}

TEST_CASE("isAncestorOf walks parents only") {
    Tree t;
    CHECK(t.col.isAncestorOf(t.b));       // grandparent
    CHECK(t.row.isAncestorOf(t.b));       // parent
    CHECK(t.win.root().isAncestorOf(t.c));
    CHECK_FALSE(t.b.isAncestorOf(t.b));   // not itself
    CHECK_FALSE(t.b.isAncestorOf(t.row)); // not a descendant
    CHECK_FALSE(t.a.isAncestorOf(t.b));   // a sibling's child
    // A popup is anchored to a widget, not parented by it.
    auto& pop = t.win.overlay().add<wb::Popup>();
    auto& inside = pop.add<wb::Label>("in");
    pop.open(t.d);
    t.ctx.update(0);
    CHECK_FALSE(t.d.isAncestorOf(pop));
    CHECK_FALSE(t.d.isAncestorOf(inside));
    CHECK(pop.isAncestorOf(inside));
}

TEST_CASE("hasFocusWithin and hasHoverWithin follow focus and hover") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& card = canvas.add<wb::Canvas>();
    card.layout().offsets = {10, 10, 190, 110};
    card.setHitTestVisible(true);
    auto& btn = card.add<wb::Button>("b");
    btn.layout().offsets = {20, 20, 80, 80};
    auto& other = canvas.add<wb::Button>("o");
    other.layout().offsets = {210, 10, 390, 110};
    ctx.update(0);

    CHECK_FALSE(card.hasFocusWithin());
    btn.focus();
    CHECK(btn.hasFocusWithin());
    CHECK(card.hasFocusWithin());
    CHECK(win.root().hasFocusWithin());
    CHECK_FALSE(other.hasFocusWithin());
    other.focus();
    CHECK_FALSE(card.hasFocusWithin());
    CHECK(other.hasFocusWithin());

    CHECK_FALSE(card.hasHoverWithin());
    move(ctx, win, {150, 100});  // the card itself
    CHECK(card.hasHoverWithin());
    CHECK_FALSE(btn.hasHoverWithin());
    move(ctx, win, {50, 50});  // the button inside it
    CHECK(card.hasHoverWithin());
    CHECK(btn.hasHoverWithin());
    move(ctx, win, {300, 50});
    CHECK_FALSE(card.hasHoverWithin());
    CHECK(other.hasHoverWithin());
}

TEST_CASE("find skips widgets pending removal") {
    Tree t;
    wb::Button* foundInHandler = nullptr;
    std::vector<wb::Widget*> allInHandler;
    // Inside a dispatch scope removal is deferred: the widget is still a child, pending removal.
    t.ctx.post([&] {
        t.b.remove();
        foundInHandler = t.col.findChild<wb::Button>();
        allInHandler = t.col.findChildren();
        CHECK(t.row.children().size() == 2);
        CHECK(t.row.findChild() == &t.c);
        // A pending subtree is skipped whole, and asking inside it finds nothing.
        t.row.remove();
        CHECK(t.col.findChild<wb::Label>("x") == &t.a);
        CHECK(t.col.findChildren() == std::vector<wb::Widget*>{&t.a, &t.d});
        CHECK(t.row.findChild() == nullptr);
    });
    t.ctx.update(0);
    CHECK(foundInHandler == &t.d);
    CHECK(allInHandler == std::vector<wb::Widget*>{&t.a, &t.row, &t.c, &t.d});
    CHECK(t.col.children().size() == 2);
}
