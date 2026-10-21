#include <doctest/doctest.h>
#include <vector>
#include <widgetbox/signal.hpp>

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
TEST_CASE("size counts live slots; clear disconnects all") {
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
