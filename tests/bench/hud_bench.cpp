// widgetbox_hud_bench: the reference HUD's per-frame cost against the 1 ms budget (Layer 3f).
// Runs tests/common/reference_hud.hpp for 600 frames, after one orbit and 60 warm-up frames, on a
// RecordingRenderer that keeps nothing, timing each frame's step + update + prepareFrame +
// render on the calling thread's CPU clock (steady_clock on Windows), and prints
//   hud-bench frames=600 mean_us=<n> p99_us=<n> max_us=<n>
// Built with the tests, not a ctest: the default CI job runs it and echoes the line, and never
// fails on time (bounds in tests are counted, not timed).
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <vector>

#if !defined(_WIN32)
#include <time.h>
#endif

#include "reference_hud.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"

namespace {

constexpr int kWarmUp = 60, kFrames = 600;

// Microseconds on the calling thread's CPU clock where there is one.
double nowMicros() {
#if defined(_WIN32)
    using namespace std::chrono;
    return static_cast<double>(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count()) / 1000.0;
#else
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return static_cast<double>(ts.tv_sec) * 1e6 + static_cast<double>(ts.tv_nsec) / 1000.0;
#endif
}

}  // namespace

int main() {
    wb::Context ctx;
    wb::test::RecordingRenderer renderer;
    renderer.recordFrames = false;
    ctx.setRenderer(&renderer);
    wb::test::ReferenceHud hud = wb::test::buildReferenceHud(ctx);
    auto frame = [&] {
        hud.step(1.f / 60);
        ctx.update(1.0 / 60);
        ctx.prepareFrame();
        ctx.render();
    };
    // One orbit first (the scene's period: every string and glyph size it shows gets its first
    // shape), then the warm-up, so the timed frames, max_us included, are steady state.
    for (int i = 0; i < wb::test::ReferenceHud::kCycleFrames + kWarmUp; ++i) frame();
    std::vector<double> times(static_cast<std::size_t>(kFrames));
    for (double& t : times) {
        const double start = nowMicros();
        frame();
        t = nowMicros() - start;
    }
    double sum = 0;
    for (const double t : times) sum += t;
    std::vector<double> sorted = times;
    std::sort(sorted.begin(), sorted.end());
    const double mean = sum / kFrames;
    // The 99th percentile: the smallest time at or above 99% of the frames.
    const auto p99At = static_cast<std::size_t>((kFrames * 99 + 99) / 100) - 1;
    const double p99 = sorted[p99At], worst = sorted.back();
    if (renderer.renderCount < wb::test::ReferenceHud::kCycleFrames + kWarmUp + kFrames || renderer.lastVertices == 0) {
        std::fprintf(stderr, "hud-bench: the HUD did not render every frame (renders=%d)\n", renderer.renderCount);
        return 1;
    }
    std::printf("hud-bench frames=%d mean_us=%.1f p99_us=%.1f max_us=%.1f\n", kFrames, mean, p99, worst);
    return 0;
}
