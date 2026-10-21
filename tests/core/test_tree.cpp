#include <doctest/doctest.h>

#include <limits>
#include <memory>
#include <string>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"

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
    CHECK((c.state() & wb::Disabled) != 0);
    p.setEnabled(true);
    CHECK(c.enabled());
    CHECK((c.state() & wb::Disabled) == 0);
}
TEST_CASE("state flags and simple properties") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& a = w.root().add<wb::Widget>();
    CHECK(a.state() == wb::Normal);
    wb::test::setState(a, wb::Hovered | wb::Checked);
    CHECK((a.state() & wb::Hovered) != 0);
    a.setEnabled(false);
    CHECK((a.state() & wb::Hovered) != 0);
    CHECK((a.state() & wb::Disabled) != 0);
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
