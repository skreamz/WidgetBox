#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/timer.hpp"

TEST_CASE("a repeating timer does not drift") {
    wb::Context ctx;
    std::vector<double> fires;
    auto id = ctx.addRepeatingTimer(0.1, [&] { fires.push_back(ctx.time()); });
    REQUIRE(id != wb::TimerId::Invalid);
    while (ctx.time() < 1.0) ctx.update(0.03);
    REQUIRE(fires.size() == 10);
    for (std::size_t k = 0; k < fires.size(); ++k) {
        const double expected = 0.1 * static_cast<double>(k + 1);
        CHECK(fires[k] >= expected - 1e-9);
        CHECK(fires[k] - expected <= 0.03 + 1e-9);
    }
}

TEST_CASE("a repeating timer after a large dt fires once and skips the missed periods") {
    wb::Context ctx;
    int n = 0;
    ctx.addRepeatingTimer(0.1, [&] { ++n; });
    ctx.update(1.05);
    CHECK(n == 1);
    REQUIRE(ctx.timeUntilNextTimer());
    CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(0.05));  // due at t = 1.1
    ctx.update(0.04);
    CHECK(n == 1);
    ctx.update(0.01 + 1e-9);
    CHECK(n == 2);
}

TEST_CASE("addRepeatingTimer refuses a bad interval") {
    wb::Context ctx;
    auto fn = [] {};
    CHECK(ctx.addRepeatingTimer(0, fn) == wb::TimerId::Invalid);
    CHECK(ctx.addRepeatingTimer(-1, fn) == wb::TimerId::Invalid);
    CHECK(ctx.addRepeatingTimer(std::nan(""), fn) == wb::TimerId::Invalid);
    CHECK(ctx.addRepeatingTimer(std::numeric_limits<double>::infinity(), fn) == wb::TimerId::Invalid);
    CHECK(ctx.addRepeatingTimer(0.1, {}) == wb::TimerId::Invalid);
    CHECK(!ctx.timeUntilNextTimer());
}

TEST_CASE("cancelTimer stops a repeating timer, also from inside its callback") {
    wb::Context ctx;
    int a = 0, b = 0;
    auto ida = ctx.addRepeatingTimer(0.1, [&] { ++a; });
    wb::TimerId idb = wb::TimerId::Invalid;
    idb = ctx.addRepeatingTimer(0.1, [&] {
        if (++b == 2) ctx.cancelTimer(idb);
    });
    ctx.update(0.1);
    CHECK(a == 1);
    CHECK(b == 1);
    ctx.cancelTimer(ida);
    ctx.update(0.1);
    CHECK(a == 1);
    CHECK(b == 2);
    ctx.update(0.1);
    ctx.update(0.1);
    CHECK(b == 2);
    CHECK(!ctx.timeUntilNextTimer());
}

TEST_CASE("Timer start, remaining and active") {
    wb::Context ctx;
    wb::Timer t(ctx);
    CHECK(!t.active());
    CHECK(t.remaining() == 0);
    int n = 0;
    t.start(0.5, [&] { ++n; });
    ctx.update(0.2);
    CHECK(t.active());
    CHECK(t.remaining() == doctest::Approx(0.3));
    ctx.update(0.3);
    CHECK(n == 1);
    CHECK(!t.active());
    CHECK(t.remaining() == 0);
}

TEST_CASE("Timer restart is a debounce") {
    wb::Context ctx;
    wb::Timer t(ctx);
    int n = 0;
    t.restart();  // never started: nothing
    CHECK(!t.active());
    t.start(0.3, [&] { ++n; });
    ctx.update(0.2);
    t.restart();
    ctx.update(0.2);  // t = 0.4
    CHECK(n == 0);
    ctx.update(0.1);  // t = 0.5
    CHECK(n == 1);
    ctx.update(1.0);
    CHECK(n == 1);
}

TEST_CASE("Timer starting while active replaces its schedule, and stop cancels") {
    wb::Context ctx;
    wb::Timer t(ctx);
    int a = 0, b = 0;
    t.start(0.1, [&] { ++a; });
    t.start(0.3, [&] { ++b; });
    ctx.update(0.2);
    CHECK(a == 0);
    CHECK(b == 0);
    ctx.update(0.1);
    CHECK(b == 1);
    t.startRepeating(0.1, [&] { ++a; });
    ctx.update(0.1);
    ctx.update(0.1);
    CHECK(a == 2);
    CHECK(t.active());
    CHECK(t.remaining() == doctest::Approx(0.1));
    t.stop();
    CHECK(!t.active());
    ctx.update(1.0);
    CHECK(a == 2);
    t.restart();  // after stop: the same repeating schedule again
    ctx.update(0.1);
    CHECK(a == 3);
}

TEST_CASE("Timer destructor cancels") {
    wb::Context ctx;
    int n = 0;
    {
        wb::Timer t(ctx);
        t.start(0.1, [&] { ++n; });
        wb::Timer r(ctx);
        r.startRepeating(0.1, [&] { ++n; });
    }
    ctx.update(1.0);
    CHECK(n == 0);
    CHECK(!ctx.timeUntilNextTimer());
}

TEST_CASE("a moved-from Timer is stopped and the moved-to one fires") {
    wb::Context ctx;
    int n = 0;
    wb::Timer a(ctx);
    a.start(0.1, [&] { ++n; });
    wb::Timer b(std::move(a));
    CHECK(!a.active());  // NOLINT(bugprone-use-after-move)
    CHECK(a.remaining() == 0);
    CHECK(b.active());
    wb::Timer c(ctx);
    int m = 0;
    c.start(0.05, [&] { ++m; });
    c = std::move(b);  // c's own schedule is cancelled
    ctx.update(0.1);
    CHECK(n == 1);
    CHECK(m == 0);
    a.restart();  // moved-from: nothing
    a.stop();
    ctx.update(1.0);
    CHECK(n == 1);
}

TEST_CASE("a Timer destroyed inside its own callback") {
    wb::Context ctx;
    int n = 0;
    auto* t = new wb::Timer(ctx);
    t->start(0.1, [&] {
        ++n;
        delete t;
        t = nullptr;
    });
    ctx.update(0.1);
    CHECK(n == 1);
    CHECK(t == nullptr);

    int r = 0;
    auto* rep = new wb::Timer(ctx);
    rep->startRepeating(0.1, [&] {
        ++r;
        delete rep;
        rep = nullptr;
    });
    ctx.update(0.1);
    ctx.update(0.1);
    CHECK(r == 1);
    CHECK(rep == nullptr);
    CHECK(!ctx.timeUntilNextTimer());

    // Moved from inside its own callback: the moved-to Timer keeps the schedule.
    auto holder = std::make_unique<wb::Timer>(ctx);
    std::unique_ptr<wb::Timer> moved;
    int mv = 0;
    holder->startRepeating(0.1, [&] {
        ++mv;
        if (holder) {
            moved = std::make_unique<wb::Timer>(std::move(*holder));
            holder.reset();
        }
    });
    ctx.update(0.1);
    ctx.update(0.1);
    CHECK(mv == 2);
    REQUIRE(moved);
    CHECK(moved->active());
    moved.reset();
    ctx.update(0.1);
    CHECK(mv == 2);
}

TEST_CASE("a Timer restarted inside its own callback fires again") {
    wb::Context ctx;
    wb::Timer t(ctx);
    int n = 0;
    t.start(0.1, [&] {
        if (++n < 3) t.restart();
    });
    ctx.update(0.1);
    CHECK(n == 1);
    CHECK(t.active());
    CHECK(t.remaining() == doctest::Approx(0.1));
    ctx.update(0.1);
    CHECK(n == 2);
    ctx.update(0.1);
    CHECK(n == 3);
    CHECK(!t.active());
    ctx.update(1.0);
    CHECK(n == 3);

    // A long stall: one fire, no double fire, the restart lands at its new time.
    wb::Timer s(ctx);
    int m = 0;
    s.start(0.2, [&] {
        if (++m == 1) s.restart();
    });
    ctx.update(5.0);
    CHECK(m == 1);
    CHECK(s.remaining() == doctest::Approx(0.2));
    ctx.update(0.1);
    CHECK(m == 1);
    ctx.update(0.1 + 1e-9);  // far from the origin: two 0.1 steps can round below 0.2
    CHECK(m == 2);

    // A repeating Timer restarted from its callback starts again from now.
    wb::Timer r(ctx);
    int k = 0;
    r.startRepeating(0.1, [&] {
        if (++k == 1) {
            // Starting a new callback from inside the running one is safe too.
            r.start(0.3, [&] { k += 10; });
        }
    });
    ctx.update(0.1);
    CHECK(k == 1);
    ctx.update(0.2);
    CHECK(k == 1);
    ctx.update(0.1);
    CHECK(k == 11);
    CHECK(!r.active());
}

TEST_CASE("timers are not slowed by the animator time scale") {
    wb::Context ctx;
    ctx.animator().setTimeScale(0);
    wb::Timer t(ctx);
    int n = 0, r = 0;
    t.start(0.2, [&] { ++n; });
    ctx.addRepeatingTimer(0.1, [&] { ++r; });
    ctx.update(0.1);
    ctx.update(0.1);
    CHECK(n == 1);
    CHECK(r == 2);
}

TEST_CASE("timeUntilNextTimer includes repeating and Timer timers") {
    wb::Context ctx;
    CHECK(!ctx.timeUntilNextTimer());
    auto id = ctx.addRepeatingTimer(0.5, [] {});
    REQUIRE(ctx.timeUntilNextTimer());
    CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(0.5));
    ctx.update(0.5);  // fired: next at 1.0
    CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(0.5));
    wb::Timer t(ctx);
    t.start(0.2, [] {});
    CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(0.2));
    t.stop();
    CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(0.5));
    ctx.cancelTimer(id);
    CHECK(!ctx.timeUntilNextTimer());
    t.startRepeating(0.25, [] {});
    CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(0.25));
}

TEST_CASE("a one-shot Timer moved inside its own callback fires once and both destroy cleanly") {
    wb::Context ctx;
    auto holder = std::make_unique<wb::Timer>(ctx);
    std::unique_ptr<wb::Timer> moved;
    int n = 0;
    holder->start(0.1, [&] {
        if (++n > 1) return;
        moved = std::make_unique<wb::Timer>(std::move(*holder));
        CHECK_FALSE(holder->active());
        CHECK_FALSE(moved->active());  // fired: nothing pending
    });
    ctx.update(0.1);
    CHECK(n == 1);
    REQUIRE(moved);
    ctx.update(1.0);
    CHECK(n == 1);
    CHECK(!ctx.timeUntilNextTimer());
    holder.reset();
    moved->restart();  // the moved-to Timer kept the schedule's delay and callback
    ctx.update(0.1);
    CHECK(n == 2);
    moved.reset();
    ctx.update(1.0);
    CHECK(n == 2);

    // Move-assigned over another active Timer from inside the callback: that one's schedule
    // is cancelled, and the moved one fires no more.
    wb::Timer a(ctx);
    wb::Timer b(ctx);
    int fa = 0;
    int fb = 0;
    b.start(0.5, [&] { ++fb; });
    a.start(0.1, [&] {
        ++fa;
        b = std::move(a);
    });
    ctx.update(0.1);
    ctx.update(1.0);
    CHECK(fa == 1);
    CHECK(fb == 0);
    CHECK(!ctx.timeUntilNextTimer());
}

TEST_CASE("a repeating Timer move-assigned inside its callback fires through its new owner") {
    wb::Context ctx;
    auto from = std::make_unique<wb::Timer>(ctx);
    auto to = std::make_unique<wb::Timer>(ctx);
    int n = 0;
    from->startRepeating(0.1, [&] {
        if (++n == 1) *to = std::move(*from);
    });
    ctx.update(0.1);
    CHECK(n == 1);
    CHECK(to->active());
    CHECK_FALSE(from->active());
    from.reset();  // destroying the moved-from one changes nothing
    ctx.update(0.1);
    ctx.update(0.1);
    CHECK(n == 3);
    to.reset();
    ctx.update(0.1);
    CHECK(n == 3);
    CHECK(!ctx.timeUntilNextTimer());
}

TEST_CASE("a repeating timer whose callback throws once fires again at the next interval") {
    wb::Context ctx;
    int n = 0;
    std::vector<double> fires;
    ctx.addRepeatingTimer(0.1, [&] {
        fires.push_back(ctx.time());
        if (++n == 1) throw std::runtime_error("once");
    });
    CHECK_THROWS_AS(ctx.update(0.1), std::runtime_error);
    CHECK(n == 1);
    REQUIRE(ctx.timeUntilNextTimer());
    CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(0.1));
    ctx.update(0.1 + 1e-9);
    CHECK(n == 2);
    ctx.update(0.1);
    CHECK(n == 3);
    REQUIRE(fires.size() == 3);
    CHECK(fires[2] - fires[1] == doctest::Approx(0.1).epsilon(0.01));
}
