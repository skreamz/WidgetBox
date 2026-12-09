#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

TEST_CASE("add returns typed reference owned by parent") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& child = w.root().add<wb::Widget>();
    CHECK(child.parent() == &w.root());
    CHECK(w.root().children().size() == 1);
    CHECK(child.window() == &w);
    CHECK(child.context() == &ctx);
    CHECK(child.typeName() == "Widget");
    CHECK(w.root().role() == wb::Role::Window);
    CHECK(w.root().parent() == nullptr);
}
TEST_CASE("remove during a posted callback is deferred and safe") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& a = w.root().add<wb::Widget>();
    a.add<wb::Widget>();
    bool destroyed = false; a.destroyed.connect([&]{ destroyed = true; });
    ctx.post([&]{ a.remove(); w.root().remove(); /* root removal is ignored */ CHECK_FALSE(destroyed); });
    ctx.update(0.016);
    CHECK(destroyed);
    CHECK(w.root().children().empty());
}
TEST_CASE("remove outside dispatch is immediate") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& a = w.root().add<wb::Widget>();
    bool destroyed = false; a.destroyed.connect([&]{ destroyed = true; });
    a.remove();
    CHECK(destroyed);
    CHECK(w.root().children().empty());
}
TEST_CASE("removing an ancestor and its descendant in one dispatch is safe") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& p = w.root().add<wb::Widget>(); auto& c = p.add<wb::Widget>();
    int destroyed = 0;
    p.destroyed.connect([&]{ ++destroyed; });
    c.destroyed.connect([&]{ ++destroyed; });
    ctx.post([&]{ c.remove(); p.remove(); c.remove(); p.remove(); });
    ctx.update(0);
    CHECK(destroyed == 2);
    CHECK(w.root().children().empty());
}
TEST_CASE("destroying a widget destroys children first, each emitting destroyed") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& p = w.root().add<wb::Widget>(); auto& c = p.add<wb::Widget>();
    std::string order;
    p.destroyed.connect([&]{ order += 'p'; });
    c.destroyed.connect([&]{ order += 'c'; });
    p.remove();
    CHECK(order == "cp");
}
TEST_CASE("destroying a window destroys its widgets") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& a = w.root().add<wb::Widget>();
    bool destroyed = false; a.destroyed.connect([&]{ destroyed = true; });
    ctx.destroyWindow(w);
    CHECK(destroyed);
    CHECK(ctx.windows().empty());
}
TEST_CASE("destroyWindow during dispatch is deferred") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    ctx.post([&]{ ctx.destroyWindow(w); CHECK(ctx.windows().size() == 1); });
    ctx.update(0);
    CHECK(ctx.windows().empty());
}
TEST_CASE("disabled ancestor disables descendants") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& p = w.root().add<wb::Widget>(); auto& c = p.add<wb::Widget>();
    p.setEnabled(false);
    CHECK_FALSE(c.enabled());
    CHECK((c.state() & wb::WidgetState::Disabled) != 0);
    p.setEnabled(true);
    CHECK(c.enabled());
    CHECK((c.state() & wb::WidgetState::Disabled) == 0);
}
TEST_CASE("state flags and simple properties") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& a = w.root().add<wb::Widget>();
    CHECK(a.state() == wb::WidgetState::Normal);
    wb::test::setState(a, wb::WidgetState::Hovered | wb::WidgetState::Checked);
    CHECK((a.state() & wb::WidgetState::Hovered) != 0);
    a.setEnabled(false);
    CHECK((a.state() & wb::WidgetState::Hovered) != 0);
    CHECK((a.state() & wb::WidgetState::Disabled) != 0);
    a.setTag("x"); CHECK(a.tag() == "x");
    a.setLabel("hi"); CHECK(a.label() == "hi");
    CHECK(a.visible());
    a.setVisible(false); CHECK_FALSE(a.visible());
}
TEST_CASE("new window and invalidatePaint request a redraw") {
    wb::Context ctx; CHECK_FALSE(ctx.needsRedraw());
    auto& w = ctx.createWindow({}); CHECK(ctx.needsRedraw());
    w.root().invalidatePaint(); CHECK(ctx.needsRedraw());   // cleared by render(), tested in Task 10
}
TEST_CASE("window size, dpi and user scale") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.title = "t", .size = {320, 200}, .dpiScale = 2.0f});
    CHECK(w.size().w == 320); CHECK(w.size().h == 200);
    CHECK(w.dpiScale() == 2.0f);
    CHECK(w.root().bounds().w == 320);
    w.resize({100, 50});
    CHECK(w.size().w == 100);
    CHECK(w.root().bounds().h == 50);
    w.setDpiScale(1.5f); CHECK(w.dpiScale() == 1.5f);
    CHECK(ctx.userScale() == 1.0f);
    ctx.setUserScale(1.25f); CHECK(ctx.userScale() == 1.25f);
    CHECK(&w.context() == &ctx);
    CHECK(ctx.windows()[0] == &w);
}
TEST_CASE("setUserScale re-lays out every window") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {400, 300}});
    auto& c = w.root().add<wb::Widget>();
    ctx.update(0);
    CHECK(c.bounds().w == 400);
    wb::test::clearRedraw(ctx);
    ctx.setUserScale(2.0f);
    CHECK(ctx.needsRedraw());
    ctx.update(0);
    CHECK(c.bounds().w == 200);
    CHECK(c.bounds().h == 150);
    CHECK(w.size().w == 400);  // the window's own size is unchanged
}
TEST_CASE("resize treats NaN and negative sizes as 0") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {400, 300}});
    auto& c = w.root().add<wb::Widget>();
    w.resize({std::numeric_limits<float>::quiet_NaN(), -5});
    CHECK(w.size().w == 0); CHECK(w.size().h == 0);
    CHECK(w.root().bounds().w == 0); CHECK(w.root().bounds().h == 0);
    ctx.update(0);
    CHECK(c.bounds().w == 0); CHECK(c.bounds().h == 0);
}
TEST_CASE("dispatching is true only inside update") {
    wb::Context ctx; bool inside = false;
    CHECK_FALSE(ctx.dispatching());
    ctx.post([&]{ inside = ctx.dispatching(); });
    ctx.update(0);
    CHECK(inside); CHECK_FALSE(ctx.dispatching());
}

TEST_CASE("destroyed handler removing a dying ancestor, outside dispatch") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& g = w.root().add<wb::Widget>(); auto& p = g.add<wb::Widget>(); auto& c = p.add<wb::Widget>();
    int n = 0;
    p.destroyed.connect([&]{ ++n; });
    c.destroyed.connect([&]{ p.remove(); g.remove(); ++n; });
    g.remove();
    CHECK(n == 2);
    CHECK(w.root().children().empty());
}
TEST_CASE("destroyed handler removing a dying ancestor, flushed by update") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& g = w.root().add<wb::Widget>(); auto& p = g.add<wb::Widget>(); auto& c = p.add<wb::Widget>();
    int n = 0;
    p.destroyed.connect([&]{ ++n; });
    c.destroyed.connect([&]{ p.remove(); ++n; });
    ctx.post([&]{ g.remove(); });
    ctx.update(0);
    CHECK(n == 2);
    CHECK(w.root().children().empty());
}
TEST_CASE("destroyed handler removing ancestor during destroyWindow") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& p = w.root().add<wb::Widget>(); auto& c = p.add<wb::Widget>();
    int n = 0;
    p.destroyed.connect([&]{ ++n; });
    c.destroyed.connect([&]{ p.remove(); w.root().remove(); ++n; });
    ctx.destroyWindow(w);
    CHECK(n == 2);
    CHECK(ctx.windows().empty());
}
TEST_CASE("destroyed handler removing a sibling during parent teardown") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& p = w.root().add<wb::Widget>(); auto& a = p.add<wb::Widget>(); auto& b = p.add<wb::Widget>();
    int n = 0;
    // Children are torn down back-to-front: b is gone before a's handler runs, so only b's
    // handler touches its (still alive) sibling.
    a.destroyed.connect([&]{ ++n; });
    b.destroyed.connect([&]{ a.remove(); ++n; });
    p.remove();
    CHECK(n == 2);
}
TEST_CASE("destroyed handler sees a parentless, intact widget") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& p = w.root().add<wb::Widget>(); p.setTag("p");
    wb::Widget* seenParent = &w.root(); std::string tag;
    p.destroyed.connect([&]{ seenParent = p.parent(); tag = p.tag(); });
    p.remove();
    CHECK(seenParent == nullptr);
    CHECK(tag == "p");
}
TEST_CASE("window teardown handler may create and destroy other windows") {
    wb::Context ctx; auto& w1 = ctx.createWindow({}); auto& w2 = ctx.createWindow({});
    auto& a = w1.root().add<wb::Widget>();
    a.destroyed.connect([&]{ ctx.createWindow({}); ctx.destroyWindow(w2); });
    ctx.destroyWindow(w1);
    CHECK(ctx.windows().size() == 1);
    CHECK(ctx.windows()[0] != &w2);
}
TEST_CASE("destroyed handler posting during ~Context does not leak or run") {
    auto token = std::make_shared<int>(0);
    bool ran = false;
    {
        wb::Context ctx; auto& w = ctx.createWindow({});
        auto& a = w.root().add<wb::Widget>();
        a.destroyed.connect([&ctx, token, &ran]{ ctx.post([token, &ran]{ ran = true; }); });
        ctx.post([token, &ran]{ ran = true; });
    }
    CHECK_FALSE(ran);
    CHECK(token.use_count() == 1);
}
TEST_CASE("nested dispatch guards flush only at the outermost") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& a = w.root().add<wb::Widget>();
    bool destroyed = false; a.destroyed.connect([&]{ destroyed = true; });
    {
        wb::Context::DispatchGuard g1(ctx);
        {
            wb::Context::DispatchGuard g2(ctx);
            a.remove();
        }
        CHECK_FALSE(destroyed);
    }
    CHECK(destroyed);
}
TEST_CASE("ancestor pending before descendant removal is safe") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& p = w.root().add<wb::Widget>(); auto& c = p.add<wb::Widget>();
    int n = 0; p.destroyed.connect([&]{ ++n; }); c.destroyed.connect([&]{ ++n; });
    ctx.post([&]{ p.remove(); c.remove(); });
    ctx.update(0);
    CHECK(n == 2);
}
TEST_CASE("invalid scales are ignored") {
    wb::Context ctx; auto& w = ctx.createWindow({.title = "", .size = {800, 600}, .dpiScale = 2.0f});
    for (float bad : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()}) {
        w.setDpiScale(bad); CHECK(w.dpiScale() == 2.0f);
        ctx.setUserScale(bad); CHECK(ctx.userScale() == 1.0f);
    }
}
TEST_CASE("resize and setDpiScale from a destroyed handler during window teardown") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& p = w.root().add<wb::Widget>();
    p.destroyed.connect([&]{ w.resize({10, 10}); w.setDpiScale(2.0f); });
    w.root().destroyed.connect([&]{ w.resize({20, 20}); w.setDpiScale(3.0f); });
    ctx.destroyWindow(w);
    CHECK(ctx.windows().empty());
}

// Layer 2a: insert, indexOf and moveTo.

namespace {

using WindowLog = std::vector<std::pair<std::string, std::uint32_t>>;

std::uint32_t idOf(const wb::Window* w) { return w ? static_cast<std::uint32_t>(w->id()) : 0u; }

// A 20x10 leaf that can log windowChanged calls as (name, old window id).
struct TreeProbe : wb::Widget {
    explicit TreeProbe(std::string n = {}, WindowLog* log = nullptr) : name(std::move(n)), log_(log) {}
    wb::Size measure(wb::Size) override { return {20, 10}; }
    std::string name;
    bool sawDispatch = false;

protected:
    void windowChanged(wb::Window* old) override {
        if (context()) sawDispatch = context()->dispatching();
        if (log_) log_->emplace_back(name, idOf(old));
    }

private:
    WindowLog* log_;
};

// A Button that runs onTab when a Tab key-down reaches it, then declines it.
struct TabHook : wb::Button {
    using wb::Button::Button;
    std::function<void()> onTab;
    bool handleEvent(const wb::Event& e) override {
        if (auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down && k->key == wb::Key::Tab && onTab) onTab();
        return false;
    }
};

void pointer(wb::Context& c, wb::Window& w, wb::PointerAction a, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p});
    c.update(0);
}

}  // namespace

TEST_CASE("insert places a child at an index and clamps past the end") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& a = w.root().add<TreeProbe>("a");
    auto& b = w.root().add<TreeProbe>("b");
    auto& x = w.root().insert<TreeProbe>(1, "x");
    REQUIRE(w.root().children().size() == 3);
    CHECK(w.root().children()[0].get() == &a);
    CHECK(w.root().children()[1].get() == &x);
    CHECK(w.root().children()[2].get() == &b);
    CHECK(x.parent() == &w.root());
    CHECK(x.window() == &w);
    auto& y = w.root().insert<TreeProbe>(99, "y");
    REQUIRE(w.root().children().size() == 4);
    CHECK(w.root().children()[3].get() == &y);
    auto& z = w.root().insert<TreeProbe>(wb::Widget::npos, "z");
    CHECK(w.root().children()[4].get() == &z);
}

TEST_CASE("indexOf finds a child and returns npos otherwise") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& a = w.root().add<TreeProbe>("a");
    auto& b = w.root().add<TreeProbe>("b");
    auto& grandchild = a.add<TreeProbe>("g");
    CHECK(w.root().indexOf(a) == 0);
    CHECK(w.root().indexOf(b) == 1);
    CHECK(w.root().indexOf(grandchild) == wb::Widget::npos);
    CHECK(a.indexOf(grandchild) == 0);
    CHECK(a.indexOf(a) == wb::Widget::npos);
}

TEST_CASE("moveTo reorders within a parent") {
    wb::Context ctx; auto& w = ctx.createWindow({.size = {200, 200}});
    auto& col = w.root().add<wb::Column>();
    auto& a = col.add<TreeProbe>("a");
    auto& b = col.add<TreeProbe>("b");
    auto& c = col.add<TreeProbe>("c");
    ctx.update(0);
    CHECK(c.moveTo(col, 0));
    REQUIRE(col.children().size() == 3);
    CHECK(col.children()[0].get() == &c);
    CHECK(col.children()[1].get() == &a);
    CHECK(col.children()[2].get() == &b);
    ctx.update(0);
    CHECK(c.bounds().y == col.bounds().y);
    CHECK(a.bounds().y > c.bounds().y);
    // Past the end clamps; moving to the last place again is a no-op reorder.
    CHECK(c.moveTo(col, 99));
    CHECK(col.children()[2].get() == &c);
    CHECK(c.moveTo(col));
    CHECK(col.indexOf(c) == 2);
}

TEST_CASE("moveTo reparents and invalidates both parents' layout") {
    wb::Context ctx; auto& w = ctx.createWindow({.size = {200, 200}});
    auto& row = w.root().add<wb::Row>();
    auto& left = row.add<wb::Column>();
    auto& right = row.add<wb::Column>();
    auto& a1 = left.add<TreeProbe>("a1");
    auto& a2 = left.add<TreeProbe>("a2");
    right.add<TreeProbe>("b1");
    ctx.update(0);
    REQUIRE(a2.bounds().y > left.bounds().y);
    CHECK(a1.moveTo(right));
    CHECK(a1.parent() == &right);
    CHECK(right.indexOf(a1) == 1);
    CHECK(left.children().size() == 1);
    ctx.update(0);
    const wb::Rect r = right.bounds(), m = a1.bounds();
    CHECK(m.x >= r.x);
    CHECK(m.y >= r.y);
    CHECK(m.x + m.w <= r.x + r.w);
    CHECK(m.y + m.h <= r.y + r.h);
    CHECK(a2.bounds().y == left.bounds().y);
}

TEST_CASE("moveTo keeps focus and a pointer capture within the same window") {
    wb::Context ctx; auto& w = ctx.createWindow({.size = {400, 200}});
    auto& col = w.root().add<wb::Column>();
    auto& row1 = col.add<wb::Row>();
    auto& row2 = col.add<wb::Row>();
    row2.add<TreeProbe>("filler");
    auto& btn = row1.add<wb::Button>("go");
    int clicks = 0;
    btn.onClick([&] { ++clicks; });
    ctx.update(0);
    pointer(ctx, w, wb::PointerAction::Down, btn.bounds().center());
    REQUIRE(btn.hasFocus());
    const wb::Rect before = btn.bounds();
    bool moved = false;
    ctx.post([&] { moved = btn.moveTo(row2); });
    ctx.update(0);
    CHECK(moved);
    CHECK(btn.parent() == &row2);
    CHECK(btn.bounds().x > before.x);  // after the filler (row1, now empty, collapsed)
    CHECK(btn.hasFocus());
    CHECK(w.focusedWidget() == &btn);
    CHECK((btn.state() & wb::WidgetState::Pressed) != 0);
    pointer(ctx, w, wb::PointerAction::Up, btn.bounds().center());
    CHECK(clicks == 1);
    CHECK(btn.hasFocus());
}

TEST_CASE("moveTo to another window clears focus, hover and captures and closes anchored popups") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size = {200, 200}});
    auto& w2 = ctx.createWindow({.size = {200, 200}});
    auto& col = w1.root().add<wb::Column>();
    auto& btn = col.add<wb::Button>("go");
    int clicks = 0;
    btn.onClick([&] { ++clicks; });
    auto& pop = w1.overlay().add<wb::Popup>();
    pop.add<TreeProbe>("content");
    ctx.update(0);
    pointer(ctx, w1, wb::PointerAction::Move, btn.bounds().center());
    pointer(ctx, w1, wb::PointerAction::Down, btn.bounds().center());
    REQUIRE(btn.hasFocus());
    pop.open(btn);
    ctx.update(0);
    REQUIRE(pop.isOpen());
    REQUIRE((btn.state() & wb::WidgetState::Hovered) != 0);
    REQUIRE((btn.state() & wb::WidgetState::Pressed) != 0);
    std::string order;
    int closed = 0, blurred = 0;
    pop.closed.connect([&] { order += 'c'; ++closed; });
    btn.blurred.connect([&] { order += 'b'; ++blurred; });
    CHECK(btn.moveTo(w2.root()));
    CHECK_FALSE(pop.isOpen());
    CHECK(closed == 1);
    CHECK(blurred == 1);
    CHECK(order == "cb");
    CHECK(w1.focusedWidget() == nullptr);
    CHECK(w2.focusedWidget() == nullptr);
    CHECK_FALSE(btn.hasFocus());
    CHECK(btn.window() == &w2);
    CHECK(btn.parent() == &w2.root());
    CHECK((btn.state() & (wb::WidgetState::Hovered | wb::WidgetState::Pressed)) == 0);
    // The dropped capture's release is ignored: no click in either window.
    pointer(ctx, w1, wb::PointerAction::Up, {10, 5});
    CHECK(clicks == 0);
    ctx.update(0);
    CHECK_FALSE(pop.isOpen());
}

TEST_CASE("moveTo refuses a cycle, a window root and the overlay") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& parent = w.root().add<TreeProbe>("p");
    auto& child = parent.add<TreeProbe>("c");
    auto& grandchild = child.add<TreeProbe>("g");
    CHECK_THROWS_AS(parent.moveTo(child), std::logic_error);
    CHECK_THROWS_AS(parent.moveTo(grandchild), std::logic_error);
    CHECK_THROWS_AS(parent.moveTo(parent), std::logic_error);
    CHECK_THROWS_AS(w.root().moveTo(parent), std::logic_error);
    CHECK_THROWS_AS(w.overlay().moveTo(parent), std::logic_error);
    wb::Context other; auto& ow = other.createWindow({});
    CHECK_THROWS_AS(parent.moveTo(ow.root()), std::logic_error);
    CHECK(parent.parent() == &w.root());
    CHECK(child.parent() == &parent);
    CHECK(ow.root().children().empty());
    // The overlay is a valid target.
    CHECK(grandchild.moveTo(w.overlay()));
    CHECK(grandchild.parent() == &w.overlay());
}

TEST_CASE("moveTo into a detached tree throws") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& a = w.root().add<TreeProbe>("a");
    wb::Widget detached;
    auto& loose = detached.add<TreeProbe>("loose");
    CHECK_THROWS_AS(a.moveTo(detached), std::logic_error);
    CHECK_THROWS_AS(a.moveTo(loose), std::logic_error);
    CHECK_THROWS_AS(loose.moveTo(w.root()), std::logic_error);
    CHECK(a.parent() == &w.root());
    CHECK(loose.parent() == &detached);
    CHECK(detached.children().size() == 1);
}

TEST_CASE("a blurred handler that removes the moving widget makes moveTo return false") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({});
    auto& w2 = ctx.createWindow({});
    auto& b = w1.root().add<wb::Button>("b");
    b.focus();
    REQUIRE(b.hasFocus());
    bool gone = false;
    b.destroyed.connect([&] { gone = true; });
    b.blurred.connect([&] { b.remove(); });
    ctx.post([&] {
        CHECK_FALSE(b.moveTo(w2.root()));
        CHECK(b.parent() == &w1.root());
        CHECK(b.window() == &w1);
        CHECK(w2.root().children().empty());
        CHECK_FALSE(gone);
    });
    ctx.update(0);
    CHECK(gone);
    CHECK(w1.root().children().empty());
    CHECK(w2.root().children().empty());
}

TEST_CASE("a nested moveTo of a widget that is mid-move throws logic_error") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({});
    auto& w2 = ctx.createWindow({});
    auto& b = w1.root().add<wb::Button>("b");
    auto& other = w1.root().add<TreeProbe>("other");
    b.focus();
    bool threw = false;
    b.blurred.connect([&] {
        CHECK_THROWS_AS(b.moveTo(w2.root()), std::logic_error);
        CHECK_THROWS_AS(b.moveTo(other), std::logic_error);
        threw = true;
    });
    CHECK(b.moveTo(w2.root()));
    CHECK(threw);
    CHECK(b.window() == &w2);
    // The flag is cleared: the widget moves again.
    CHECK(b.moveTo(w1.root()));
    CHECK(b.window() == &w1);
}

TEST_CASE("moveTo returns false for a widget awaiting deferred removal") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& a = w.root().add<TreeProbe>("a");
    auto& inner = a.add<TreeProbe>("inner");
    auto& other = w.root().add<TreeProbe>("other");
    auto& z = w.root().add<TreeProbe>("z");
    ctx.post([&] {
        a.remove();
        CHECK_FALSE(a.moveTo(other));
        CHECK_FALSE(inner.moveTo(other));  // an ancestor is pending
        CHECK_FALSE(z.moveTo(a));          // the target is pending
        CHECK_FALSE(z.moveTo(inner));      // the target's ancestor is pending
        CHECK(a.parent() == &w.root());
        CHECK(z.parent() == &w.root());
    });
    ctx.update(0);
    REQUIRE(w.root().children().size() == 2);
    CHECK(other.children().empty());
    CHECK(z.parent() == &w.root());
    // The flag does not outlive the flush: a survivor still moves.
    CHECK(z.moveTo(other));
}

TEST_CASE("moving a widget from its own click handler is safe") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size = {200, 200}});
    auto& w2 = ctx.createWindow({.size = {200, 200}});
    auto& col1 = w1.root().add<wb::Column>();
    auto& col2 = w2.root().add<wb::Column>();
    col2.add<TreeProbe>("first");
    auto& b = col1.add<wb::Button>("go");
    int clicks = 0;
    b.onClick([&] {
        ++clicks;
        if (b.window() == &w1) CHECK(b.moveTo(col2));   // to another window
        else CHECK(b.moveTo(col2, 0));                  // within the window
    });
    ctx.update(0);
    const wb::Vec2 p = b.bounds().center();
    pointer(ctx, w1, wb::PointerAction::Down, p);
    pointer(ctx, w1, wb::PointerAction::Up, p);
    CHECK(clicks == 1);
    CHECK(b.window() == &w2);
    CHECK(col2.indexOf(b) == 1);
    ctx.update(0);
    const wb::Vec2 q = b.bounds().center();
    pointer(ctx, w2, wb::PointerAction::Down, q);
    pointer(ctx, w2, wb::PointerAction::Up, q);
    CHECK(clicks == 2);
    CHECK(col2.indexOf(b) == 0);
    CHECK(b.hasFocus());
    ctx.update(0);
}

TEST_CASE("windowChanged runs top-down after a move to another window") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({});
    auto& w2 = ctx.createWindow({});
    WindowLog log;
    auto& top = w1.root().add<TreeProbe>("top", &log);
    auto& c1 = top.add<TreeProbe>("c1", &log);
    c1.add<TreeProbe>("g", &log);
    top.add<TreeProbe>("c2", &log);
    CHECK(top.moveTo(w2.root()));
    const WindowLog expected{{"top", idOf(&w1)}, {"c1", idOf(&w1)}, {"g", idOf(&w1)}, {"c2", idOf(&w1)}};
    CHECK(log == expected);
    CHECK(top.sawDispatch);
    CHECK(c1.window() == &w2);
    // A move within the window does not call it.
    log.clear();
    w2.root().add<TreeProbe>("sibling");
    CHECK(top.moveTo(w2.root(), 1));
    CHECK(c1.moveTo(w2.root()));
    CHECK(log.empty());
}

TEST_CASE("a widget moved under a scoped theme re-resolves on the next update") {
    wb::Context ctx; auto& w = ctx.createWindow({.size = {200, 200}});
    auto& col = w.root().add<wb::Column>();
    auto& scoped = col.add<wb::Panel>();
    scoped.setTheme(wb::themes::light());
    auto& b = col.add<wb::Button>("b");
    ctx.update(0);
    CHECK(b.style().background == wb::themes::darkTokens().palette.surfaceRaised);
    CHECK(b.moveTo(scoped));
    ctx.update(0);
    CHECK(b.style().background == wb::themes::lightTokens().palette.surfaceRaised);
}

TEST_CASE("Tab skips a subtree awaiting deferred removal") {
    wb::Context ctx; auto& w = ctx.createWindow({.size = {200, 200}});
    auto& col = w.root().add<wb::Column>();
    auto& a = col.add<TabHook>("a");
    auto& group = col.add<wb::Column>();
    group.add<wb::Button>("g1");
    group.add<wb::Button>("g2");
    auto& c = col.add<wb::Button>("c");
    a.onTab = [&] { group.remove(); };
    ctx.update(0);
    a.focus();
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Tab, true});
    ctx.update(0);
    CHECK(c.hasFocus());
    CHECK(col.children().size() == 2);
}

TEST_CASE("a pressed button moved into a disabled Row does not click on release") {
    wb::Context ctx; auto& w = ctx.createWindow({.size = {300, 200}});
    auto& col = w.root().add<wb::Column>();
    auto& btn = col.add<wb::Button>("go");
    auto& off = col.add<wb::Row>();
    off.add<TreeProbe>("filler");
    off.setEnabled(false);
    int clicks = 0, blurred = 0;
    btn.onClick([&] { ++clicks; });
    btn.blurred.connect([&] { ++blurred; });
    ctx.update(0);
    pointer(ctx, w, wb::PointerAction::Down, btn.bounds().center());
    REQUIRE(btn.hasFocus());
    ctx.post([&] { CHECK(btn.moveTo(off)); });
    ctx.update(0);
    CHECK_FALSE(btn.hasFocus());
    CHECK(blurred == 1);
    CHECK((btn.state() & wb::WidgetState::Pressed) == 0);
    pointer(ctx, w, wb::PointerAction::Up, btn.bounds().center());
    CHECK(clicks == 0);
}

TEST_CASE("a focused button moved into a hidden holder does not click on Enter") {
    wb::Context ctx; auto& w = ctx.createWindow({.size = {300, 200}});
    auto& col = w.root().add<wb::Column>();
    auto& btn = col.add<wb::Button>("go");
    auto& holder = col.add<wb::Column>();
    holder.setVisible(false);
    int clicks = 0;
    btn.onClick([&] { ++clicks; });
    ctx.update(0);
    btn.focus();
    REQUIRE(btn.hasFocus());
    CHECK(btn.moveTo(holder));
    CHECK_FALSE(btn.hasFocus());
    CHECK(w.focusedWidget() == nullptr);
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Enter, true});
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Enter, false});
    ctx.update(0);
    CHECK(clicks == 0);
    // Moved back into a live parent, it works again.
    CHECK(btn.moveTo(col, 0));
    btn.focus();
    CHECK(btn.hasFocus());
}

TEST_CASE("a blurred handler that re-focuses the mover makes moveTo return false") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({});
    auto& w2 = ctx.createWindow({});
    auto& b = w1.root().add<wb::Button>("b");
    b.focus();
    bool once = true;
    b.blurred.connect([&] {
        if (std::exchange(once, false)) b.focus();
    });
    CHECK_FALSE(b.moveTo(w2.root()));
    CHECK(b.window() == &w1);
    CHECK(b.parent() == &w1.root());
    CHECK(w1.focusedWidget() == &b);
    CHECK(w2.root().children().empty());
}

TEST_CASE("a closed handler that reopens an anchored popup makes moveTo return false") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size = {200, 200}});
    auto& w2 = ctx.createWindow({.size = {200, 200}});
    auto& col = w1.root().add<wb::Column>();
    auto& b = col.add<wb::Button>("b");
    auto& pop = w1.overlay().add<wb::Popup>();
    pop.add<TreeProbe>("content");
    ctx.update(0);
    pop.open(b);
    bool once = true;
    pop.closed.connect([&] {
        if (std::exchange(once, false)) pop.open(b);
    });
    CHECK_FALSE(b.moveTo(w2.root()));
    CHECK(b.window() == &w1);
    CHECK(pop.isOpen());
    CHECK(pop.anchor() == &b);
    CHECK(w2.root().children().empty());
    ctx.update(0);  // the open popup still places against its anchor in its own window
    CHECK(pop.isOpen());
}

TEST_CASE("a handler that moves newParent into the old window makes a same-window move") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({});
    auto& w2 = ctx.createWindow({});
    auto& b = w1.root().add<wb::Button>("b");
    auto& target = w2.root().add<wb::Column>();
    b.focus();
    b.blurred.connect([&] { CHECK(target.moveTo(w1.root())); });
    CHECK(b.moveTo(target));
    CHECK(target.window() == &w1);
    CHECK(b.parent() == &target);
    CHECK(b.window() == &w1);
    CHECK(w2.root().children().empty());
}

namespace {
// Counts pointer Downs that reach it (bubbling) and declines them; runs onDown first.
struct DownLog : wb::Column {
    explicit DownLog(int* n = nullptr) : count(n) {}
    int* count;
    std::function<void()> onDown;
    wb::Size measure(wb::Size a) override {
        const wb::Size s = wb::Column::measure(a);
        return {std::max(s.w, 20.f), std::max(s.h, 10.f)};
    }
    bool handleEvent(const wb::Event& e) override {
        if (auto* p = std::get_if<wb::PointerEvent>(&e); p && p->action == wb::PointerAction::Down) {
            if (count) ++*count;
            if (onDown) onDown();
        }
        return false;
    }
};
}  // namespace

TEST_CASE("an event bubbles along the new parents after a same-window move") {
    wb::Context ctx; auto& w = ctx.createWindow({.size = {300, 200}});
    int oldParent = 0, newParent = 0, moverSaw = 0;
    auto& col = w.root().add<wb::Column>();
    auto& from = col.add<DownLog>(&oldParent);
    auto& to = col.add<DownLog>(&newParent);
    auto& mover = from.add<DownLog>(&moverSaw);
    mover.setHitTestVisible(true);
    mover.onDown = [&] { CHECK(mover.moveTo(to)); };
    ctx.update(0);
    pointer(ctx, w, wb::PointerAction::Down, mover.bounds().center());
    CHECK(moverSaw == 1);
    CHECK(oldParent == 0);
    CHECK(newParent == 1);
}

TEST_CASE("a cross-window move stops the event from bubbling") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size = {300, 200}});
    auto& w2 = ctx.createWindow({.size = {300, 200}});
    int oldParent = 0, newParent = 0, moverSaw = 0;
    auto& from = w1.root().add<wb::Column>().add<DownLog>(&oldParent);
    auto& to = w2.root().add<DownLog>(&newParent);
    auto& mover = from.add<DownLog>(&moverSaw);
    mover.setHitTestVisible(true);
    mover.onDown = [&] { CHECK(mover.moveTo(to)); };
    ctx.update(0);
    pointer(ctx, w1, wb::PointerAction::Down, mover.bounds().center());
    CHECK(moverSaw == 1);
    CHECK(mover.window() == &w2);
    CHECK(oldParent == 0);
    CHECK(newParent == 0);
}

namespace {
// A column that logs its hoverWithinChanged calls as "<name>+" and "<name>-".
struct HoverLog : wb::Column {
    std::string name;
    std::string* log = nullptr;
    HoverLog(std::string n, std::string& l) : name(std::move(n)), log(&l) {}

protected:
    void hoverWithinChanged(bool inside) override { *log += name + (inside ? "+ " : "- "); }
};
}  // namespace

TEST_CASE("a same-window moveTo that keeps the hover inside updates hoverWithinChanged") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {300, 300}});
    std::string log;
    // root > R(row) > { A > A2 > S > leaf, B > B2 > filler }: two levels on each side of R.
    auto& r = w.root().add<wb::Row>();
    auto& a = r.add<HoverLog>("A", log);
    auto& a2 = a.add<HoverLog>("A2", log);
    auto& s = a2.add<HoverLog>("S", log);
    auto& leaf = s.add<TreeProbe>("leaf");
    auto& b = r.add<HoverLog>("B", log);
    auto& b2 = b.add<HoverLog>("B2", log);
    b2.add<TreeProbe>("filler");
    ctx.update(0);
    pointer(ctx, w, wb::PointerAction::Move, leaf.bounds().center());
    REQUIRE((leaf.state() & wb::WidgetState::Hovered) != 0);
    CHECK(log == "S+ A2+ A+ ");
    log.clear();
    REQUIRE(s.moveTo(b2));
    // The old chain below the common ancestor R loses it, then the new one gains it, innermost
    // first in both; S (the moved subtree) and R are not told.
    CHECK(log == "A2- A- B2+ B+ ");
    CHECK((leaf.state() & wb::WidgetState::Hovered) != 0);
    log.clear();
    // The chain is consistent: moving back tells the reverse.
    REQUIRE(s.moveTo(a2));
    CHECK(log == "B2- B- A2+ A+ ");
    log.clear();
    // To an ancestor of the old parent: only the old chain below it changes.
    REQUIRE(s.moveTo(a));
    CHECK(log == "A2- ");
    log.clear();
    REQUIRE(s.moveTo(a2));
    CHECK(log == "A2+ ");
    log.clear();
    // A reorder within one parent and a move that does not hold the hover tell nothing.
    REQUIRE(s.moveTo(a2, 0));
    CHECK(log.empty());
    auto& other = b.add<HoverLog>("O", log);
    REQUIRE(other.moveTo(a));
    CHECK(log.empty());
    // Leaving: the hovered leaf's chain (S, A2, A) is told once.
    pointer(ctx, w, wb::PointerAction::Leave, {0, 0});
    CHECK(log == "S- A2- A- ");
}

namespace {
// Logs childDetached as "<name>:<child name>" (children are TreeProbes or DetachLogs), and
// whether the child was still alive (its destroyed not yet fired) at that point.
struct DetachLog : wb::Column {
    std::string name;
    std::vector<std::string>* log = nullptr;
    DetachLog(std::string n, std::vector<std::string>& l) : name(std::move(n)), log(&l) {}

protected:
    void childDetached(wb::Widget& child) override {
        std::string cn = "?";
        if (auto* t = dynamic_cast<TreeProbe*>(&child)) cn = t->name;
        if (auto* d = dynamic_cast<DetachLog*>(&child)) cn = d->name;
        log->push_back(name + ":" + cn + (child.parent() == this ? " still-child" : ""));
    }
};
}  // namespace

TEST_CASE("childDetached is called on the old parent for moveTo and removal but not for a reorder or a dying parent") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {300, 300}});
    auto& w2 = ctx.createWindow({.size = {300, 300}});
    std::vector<std::string> log;
    auto& p = w.root().add<DetachLog>("P", log);
    auto& q = w.root().add<DetachLog>("Q", log);
    auto& a = p.add<TreeProbe>("a");
    auto& b = p.add<TreeProbe>("b");
    auto& c = p.add<TreeProbe>("c");
    ctx.update(0);
    using V = std::vector<std::string>;

    // A reorder within the parent: nothing.
    REQUIRE(a.moveTo(p, 2));
    CHECK(log.empty());
    // Another parent in the same window: the old parent, after the child left.
    REQUIRE(a.moveTo(q));
    CHECK(log == V{"P:a"});
    log.clear();
    // Another window.
    REQUIRE(a.moveTo(w2.root()));
    CHECK(log == V{"Q:a"});
    log.clear();
    // Removal, immediate: before the child's teardown (its destroyed has not fired).
    bool bDestroyedFirst = false;
    b.destroyed.connect([&] { bDestroyedFirst = log.empty(); });
    b.remove();
    CHECK(log == V{"P:b"});
    CHECK_FALSE(bDestroyedFirst);
    log.clear();
    // Removal, deferred (from a handler): when it applies.
    ctx.post([&] {
        c.remove();
        CHECK(log.empty());
    });
    ctx.update(0);
    CHECK(log == V{"P:c"});
    log.clear();
    // A dying parent: its children's teardown tells it nothing, nor does a removal requested
    // from a destroyed handler during it.
    auto& inner = p.add<DetachLog>("I", log);
    auto& x = inner.add<TreeProbe>("x");
    auto& y = inner.add<TreeProbe>("y");
    y.destroyed.connect([&] { x.remove(); });  // y goes first (back to front)
    inner.remove();
    CHECK(log == V{"P:I"});
    log.clear();
    // Destroying the window tells no parent.
    p.add<TreeProbe>("z");
    ctx.destroyWindow(w);
    ctx.update(0);
    CHECK(log.empty());
}
