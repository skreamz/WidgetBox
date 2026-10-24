#include <doctest/doctest.h>
#include <vector>

#include <widgetbox/signal.hpp>

#include "test_support.hpp"

TEST_CASE("emit calls slots in connect order with args") {
    wb::Signal<int> s; std::vector<int> got;
    s.connect([&](int v){ got.push_back(v); });
    s.connect([&](int v){ got.push_back(v * 10); });
    s.emit(3);
    CHECK(got == std::vector{3, 30});
}
TEST_CASE("slot disconnecting itself and a later slot during emit") {
    wb::Signal<> s; int a = 0, b = 0; wb::Connection ca, cb;
    ca = s.connect([&]{ ++a; ca.disconnect(); cb.disconnect(); });
    cb = s.connect([&]{ ++b; });
    s.emit(); s.emit();
    CHECK(a == 1); CHECK(b == 0);
}
TEST_CASE("slot connected during emit is not called until next emit") {
    wb::Signal<> s; int late = 0;
    s.connect([&]{ s.connect([&]{ ++late; }); });
    s.emit(); CHECK(late == 0);
    s.emit(); CHECK(late == 1);
}
TEST_CASE("ScopedConnection disconnects on scope exit") {
    wb::Signal<> s; int n = 0;
    { wb::ScopedConnection c = s.connect([&]{ ++n; }); s.emit(); }
    s.emit();
    CHECK(n == 1);
}
TEST_CASE("Connection outliving its Signal is harmless") {
    wb::Connection c;
    { wb::Signal<> s; c = s.connect([]{}); }
    CHECK_FALSE(c.connected());
    c.disconnect();
}
TEST_CASE("size counts live slots, clear disconnects all") {
    wb::Signal<> s; int n = 0;
    auto c = s.connect([&]{ ++n; });
    s.connect([&]{ ++n; });
    CHECK(s.size() == 2);
    c.disconnect();
    CHECK(s.size() == 1);
    CHECK_FALSE(c.connected());
    s.clear();
    CHECK(s.size() == 0);
    s.emit();
    CHECK(n == 0);
}
TEST_CASE("re-entrant emit and clear during emit are safe") {
    wb::Signal<int> s; int calls = 0;
    s.connect([&](int d){ ++calls; if (d > 0) s.emit(d - 1); });
    s.connect([&](int){ ++calls; });
    s.emit(2);
    CHECK(calls == 6);
    wb::Signal<> t; int m = 0;
    t.connect([&]{ ++m; t.clear(); });
    t.connect([&]{ ++m; });
    t.emit();
    CHECK(m == 1);
    CHECK(t.size() == 0);
}
TEST_CASE("ScopedConnection is move-only and moves ownership") {
    wb::Signal<> s; int n = 0;
    wb::ScopedConnection a = s.connect([&]{ ++n; });
    wb::ScopedConnection b = std::move(a);
    s.emit();
    CHECK(n == 1);
    b = wb::ScopedConnection{};
    s.emit();
    CHECK(n == 1);
}
TEST_CASE("exception from a slot leaves the signal usable and reclaims slots") {
    wb::Signal<> s;
    auto token = std::make_shared<int>(0);
    wb::Connection c = s.connect([token]{ });
    s.connect([]{ throw 1; });
    CHECK(token.use_count() == 2);
    c.disconnect();
    CHECK_THROWS(s.emit());
    CHECK(token.use_count() == 1);
}
TEST_CASE("Signal is movable, moved-from signal stays usable") {
    wb::Signal<> a; int n = 0;
    a.connect([&]{ ++n; });
    wb::Signal<> b = std::move(a);
    b.emit();
    CHECK(n == 1);
    CHECK(a.size() == 0);
    a.connect([&]{ n += 10; });
    a.emit();
    CHECK(n == 11);
}
TEST_CASE("Signal destroyed mid-emit stops remaining slots") {
    auto* s = new wb::Signal<>; int second = 0;
    wb::Connection c2;
    s->connect([&]{ delete s; });
    c2 = s->connect([&]{ ++second; });
    s->emit();
    CHECK(second == 0);
    CHECK_FALSE(c2.connected());
}
TEST_CASE("connecting an empty function is ignored") {
    wb::Signal<int> s;
    auto c = s.connect(nullptr);
    CHECK_FALSE(c.connected());
    CHECK(s.size() == 0);
    CHECK_NOTHROW(s.emit(1));
}
TEST_CASE("connect after many disconnects keeps only live slots") {
    // Live slots stay connected while others churn: a fixed threshold would compact on almost
    // every connect (scanning every live slot); the doubling threshold compacts about once per
    // `live` connects.
    constexpr int live = 1000, churn = 10000;
    wb::Signal<> s;
    int calls = 0;
    auto f = [&] { ++calls; };
    std::vector<wb::ScopedConnection> keep;
    for (int i = 0; i < live; ++i) keep.emplace_back(s.connect(f));
    const std::size_t before = wb::TestAccess::compactions(s);
    for (int i = 0; i < churn; ++i) {
        auto c = s.connect(f);
        c.disconnect();
    }
    const std::size_t during = wb::TestAccess::compactions(s) - before;
    CHECK(during <= churn / live + 2);
    CHECK(wb::TestAccess::rawSlotCount(s) <= 2 * live + 1);
    CHECK(s.size() == live);
    keep.clear();
    // With only dead slots left, the next connect keeps just the live one.
    s.connect(f);
    CHECK(s.size() == 1);
    s.emit();
    CHECK(calls == 1);
}
TEST_CASE("connect after many disconnects with no live slot keeps the slot vector small") {
    wb::Signal<> s;
    int calls = 0;
    auto f = [&] { ++calls; };
    for (int i = 0; i < 10000; ++i) {
        auto c = s.connect(f);
        c.disconnect();
    }
    s.connect(f);
    CHECK(s.size() == 1);
    CHECK(wb::TestAccess::rawSlotCount(s) <= 9);
    CHECK(wb::TestAccess::compactions(s) <= 10000 / 8 + 1);
    s.emit();
    CHECK(calls == 1);
}
