#include <doctest/doctest.h>

#include <string>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"

namespace wb {
struct TestAccess {
    static void setState(Widget& w, std::uint8_t s) { w.state_ = s; }
};
}  // namespace wb

namespace wb::test {
void setState(Widget& w, std::uint8_t s) { wb::TestAccess::setState(w, s); }
}  // namespace wb::test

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
TEST_CASE("dispatching is true only inside update") {
    wb::Context ctx; bool inside = false;
    CHECK_FALSE(ctx.dispatching());
    ctx.post([&]{ inside = ctx.dispatching(); });
    ctx.update(0);
    CHECK(inside); CHECK_FALSE(ctx.dispatching());
}
