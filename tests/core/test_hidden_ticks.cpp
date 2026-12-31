// Widgets that tick and are not drawn (Widget::ticksWhenHidden).
#include <doctest/doctest.h>

#include <cstdint>
#include <functional>
#include <utility>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

struct Rig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Column& page = win.root().add<wb::Column>();
    wb::Column& menu = page.add<wb::Column>();
    wb::Panel& below = page.add<wb::Panel>();

    Rig() { ctx.setReducedMotionOverride(false); }
    // Whether an update that takes `dt` leaves a redraw asked for.
    bool asks(double dt) {
        wb::test::clearRedraw(ctx);
        ctx.update(dt);
        return ctx.needsRedraw();
    }
    // Whether `change` asks for a redraw by itself.
    bool asksFor(const std::function<void()>& change) {
        wb::test::clearRedraw(ctx);
        change();
        return ctx.needsRedraw();
    }
    bool wakes() const { return ctx.timeUntilNextTimer().has_value(); }
    // Runs `fn` inside an update that takes `dt`, where an app's event handlers run.
    void inUpdate(double dt, std::function<void()> fn) {
        ctx.post(std::move(fn));
        ctx.update(dt);
    }
    std::uint64_t picture() {
        ctx.paintWindow(win);
        return win.contentHash();
    }
};

enum class Hide { Self, Parent, SelfToNothing, ParentToNothing };
constexpr Hide kHides[] = {Hide::Self, Hide::Parent, Hide::SelfToNothing, Hide::ParentToNothing};

void setHidden(Rig& f, wb::Widget& w, Hide how, bool hidden) {
    switch (how) {
    case Hide::Self: w.setVisible(!hidden); break;
    case Hide::Parent: f.menu.setVisible(!hidden); break;
    case Hide::SelfToNothing: w.setRenderTransform({.scale = hidden ? wb::Vec2{0, 0} : wb::Vec2{1, 1}}); break;
    case Hide::ParentToNothing: f.menu.setRenderTransform({.scale = hidden ? wb::Vec2{0, 1} : wb::Vec2{1, 1}}); break;
    }
}

struct Timer : wb::Widget {
    int ticks = 0, limit = 1000;
    void go() { startTicking(); }
    WB_TEST_NOINLINE bool tick(float) override { return ++ticks < limit; }
};
// Shows itself, or another, from its tick; only for show otherwise.
struct Shower : wb::Widget {
    wb::Widget* show = nullptr;
    int ticks = 0;
    void go() { startTicking(); }
    WB_TEST_NOINLINE bool tick(float) override {
        ++ticks;
        if (show) show->setVisible(true);
        return false;
    }

protected:
    WB_TEST_NOINLINE bool ticksWhenHidden() const override { return false; }
};
}  // namespace

TEST_CASE("hidden ticks: a widget that does not opt in, and an onTick handler, keep the app awake") {
    for (const Hide how : kHides) {
        Rig f;
        auto& timer = f.menu.add<Timer>();
        f.ctx.update(0);
        setHidden(f, timer, how, true);
        f.ctx.update(0);
        timer.go();
        CHECK(f.ctx.timeUntilNextTimer() == 0.0);
        CHECK(f.asks(0.1));
        CHECK(timer.ticks == 1);
        timer.limit = 2;
        CHECK(f.asks(0.1));  // the last tick too
        CHECK_FALSE(f.wakes());
        int calls = 0;
        timer.wb::Widget::onTick([](float) { return false; });
        auto& plain = f.menu.add<wb::Panel>();
        plain.onTick([&](float) { return ++calls < 2; });
        CHECK(f.asks(0.1));
        CHECK(f.ctx.timeUntilNextTimer() == 0.0);
        CHECK(f.asks(0.1));
        CHECK(calls == 2);
        CHECK_FALSE(f.wakes());
    }
}

TEST_CASE("hidden ticks: a last tick that shows its widget is painted") {
    Rig f;
    auto& s = f.menu.add<Shower>();
    f.ctx.update(0);
    s.setVisible(false);
    f.ctx.update(0);
    s.show = &s;
    s.go();
    CHECK_FALSE(f.wakes());
    CHECK(f.asks(0.1));  // the show asks
    CHECK(s.ticks == 1);
    CHECK(s.visible());
    // Its last tick in the update that shows it.
    s.show = nullptr;
    s.setVisible(false);
    f.ctx.update(0);
    s.go();
    wb::test::clearRedraw(f.ctx);
    f.inUpdate(0.1, [&] { s.setVisible(true); });
    CHECK(s.ticks == 2);
    CHECK(f.ctx.needsRedraw());
}
