#include <doctest/doctest.h>

#include <atomic>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include "widgetbox/context.hpp"

TEST_CASE("post from 8 threads runs every job exactly once") {
    wb::Context ctx; std::atomic<int> n = 0;
    std::vector<std::thread> ts;
    for (int t = 0; t < 8; ++t) ts.emplace_back([&]{ for (int i = 0; i < 1000; ++i) ctx.post([&]{ ++n; }); });
    for (auto& t : ts) t.join();
    ctx.update(0);
    CHECK(n == 8000);
}
TEST_CASE("post calls the wake hook once per non-empty post") {
    wb::Context ctx; std::atomic<int> wakes{0};
    ctx.setWakeHook([&] { ++wakes; });
    ctx.post([] {}); ctx.post([] {}); ctx.post({});
    CHECK(wakes == 2);
    ctx.setWakeHook(nullptr); ctx.post([] {});
    CHECK(wakes == 2);
}
TEST_CASE("post from 8 threads wakes once per post") {
    wb::Context ctx; std::atomic<int> wakes{0}, ran{0};
    ctx.setWakeHook([&] { ++wakes; });
    {
        std::vector<std::thread> ts;
        for (int t = 0; t < 8; ++t) ts.emplace_back([&]{ for (int i = 0; i < 1000; ++i) ctx.post([&]{ ++ran; }); });
        for (auto& t : ts) t.join();
    }
    CHECK(wakes == 8000);
    ctx.update(0);
    CHECK(ran == 8000);
}
TEST_CASE("job posted from inside a job runs next update") {
    wb::Context ctx; int order = 0, inner = -1;
    ctx.post([&]{ ctx.post([&]{ inner = ++order; }); });
    ctx.update(0); CHECK(inner == -1);
    ctx.update(0); CHECK(inner == 1);
}
TEST_CASE("exception from a job propagates and unrun jobs are kept in order") {
    wb::Context ctx; std::vector<int> ran;
    ctx.post([&]{ ran.push_back(1); });
    ctx.post([&]{ throw std::runtime_error("boom"); });
    ctx.post([&]{ ran.push_back(3); });
    ctx.post([&]{ ran.push_back(4); });
    CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
    CHECK_FALSE(ctx.dispatching());
    CHECK(ran == std::vector<int>{1});
    ctx.post([&]{ ran.push_back(5); });
    ctx.update(0);
    CHECK(ran == std::vector<int>{1, 3, 4, 5});
}
TEST_CASE("re-entrant update does not drain the queue") {
    wb::Context ctx; int inner = 0;
    ctx.post([&]{ ctx.post([&]{ ++inner; }); ctx.update(0); CHECK(inner == 0); });
    ctx.update(0); CHECK(inner == 0);
    ctx.update(0); CHECK(inner == 1);
}

TEST_CASE("a throwing wake hook propagates to the poster and the job stays queued") {
    wb::Context ctx; int ran = 0;
    ctx.setWakeHook([] { throw std::runtime_error("hook"); });
    CHECK_THROWS_AS(ctx.post([&] { ++ran; }), std::runtime_error);
    ctx.setWakeHook(nullptr);
    ctx.update(0);
    CHECK(ran == 1);
}
TEST_CASE("the wake hook runs after the post lock is released") {
    wb::Context ctx; int jobs = 0; bool again = true;
    ctx.setWakeHook([&] { if (std::exchange(again, false)) ctx.post([&] { ++jobs; }); });
    ctx.post([&] { ++jobs; });   // self-deadlocks if the hook ran under the lock
    ctx.update(0); CHECK(jobs == 2);
}
