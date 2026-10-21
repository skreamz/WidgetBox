#include <doctest/doctest.h>

#include <atomic>
#include <thread>
#include <vector>

#include "widgetbox/context.hpp"

TEST_CASE("post from 8 threads runs every job exactly once") {
    wb::Context ctx; std::atomic<int> n = 0;
    std::vector<std::jthread> ts;
    for (int t = 0; t < 8; ++t) ts.emplace_back([&]{ for (int i = 0; i < 1000; ++i) ctx.post([&]{ ++n; }); });
    ts.clear();
    ctx.update(0);
    CHECK(n == 8000);
}
TEST_CASE("job posted from inside a job runs next update") {
    wb::Context ctx; int order = 0, inner = -1;
    ctx.post([&]{ ctx.post([&]{ inner = ++order; }); });
    ctx.update(0); CHECK(inner == -1);
    ctx.update(0); CHECK(inner == 1);
}
