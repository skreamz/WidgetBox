#include <cstddef>
#include <span>
#include <string>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "recording_access_bridge.hpp"
#include "reference_hud.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// Counts events without keeping them, so only the library's own work is measured.
struct CountingBridge : wb::AccessibilityBridge {
    int calls = 0;
    std::size_t events = 0;
    void accessibilityEvents(wb::AccessTree&, std::span<const wb::AccessEvent> batch) override {
        ++calls;
        events += batch.size();
    }
};

// A named node that counts how often it is described.
struct DescribeCounter : wb::Widget {
    mutable int describes = 0;
    wb::Size measure(wb::Size) override { return {30, 10}; }
protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        ++describes;
        Widget::describeAccessibility(out);
        out.role = wb::AccessRole::Status;
        out.value = "a value long enough to live outside the small-string buffer";
    }
};

}  // namespace

// The 4d reference HUD with a bridge installed but no screen reader: no tree, and the frame is
// as allocation-free as without a bridge.
TEST_CASE("the reference HUD allocates nothing with an inactive bridge installed") {
    wb::Context ctx;
    wb::test::RecordingRenderer renderer;
    renderer.recordFrames = false;
    ctx.setRenderer(&renderer);
    CountingBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    wb::test::ReferenceHud hud = wb::test::buildReferenceHud(ctx);
    auto frame = [&] {
        hud.step(1.f / 60);
        ctx.update(1.0 / 60);
        ctx.prepareFrame();
        ctx.render();
    };
    for (int i = 0; i < wb::test::ReferenceHud::kCycleFrames + wb::test::ReferenceHud::kWarmUpFrames; ++i) frame();
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < wb::test::ReferenceHud::kMeasuredFrames; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(ctx.accessibilityTree() == nullptr);
    CHECK(bridge.calls == 0);
}

// Every frame requests a redraw, so every node is described and compared again; nothing
// changes, so nothing is sent and nothing allocates.
TEST_CASE("an active tree allocates nothing on frames whose descriptions do not change") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.title = "A window title long enough to be on the heap", .size{800, 600}});
    auto& col = win.root().add<wb::Column>();
    for (int i = 0; i < 20; ++i) {
        auto& row = col.add<wb::Row>();
        auto& b = row.add<wb::Button>("Button");
        b.setAccessibleName("A button name long enough to be on the heap " + std::to_string(i));
        b.setTooltip("A tooltip long enough to be on the heap as well");
        row.add<wb::Label>("Label").setLabel("A label long enough to be on the heap " + std::to_string(i));
        row.add<wb::Spacer>();
    }
    auto& counter = col.add<DescribeCounter>();
    counter.setLabel("Counter");
    CountingBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    REQUIRE(ctx.accessibilityTree() != nullptr);
    auto frame = [&] {
        ctx.requestRedraw();
        ctx.update(1.0 / 60);
        ctx.render();
    };
    for (int i = 0; i < 30; ++i) frame();
    const int describes = counter.describes;
    const std::size_t events = bridge.events;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 120; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(counter.describes - describes == 120);  // described every frame
    CHECK(bridge.events == events);               // and nothing changed
    CHECK(ctx.accessibilityTree()->root(win.id())->children.size() == 41);
}

// The reference HUD with a screen reader active: every frame the bars, the counter, the minimap,
// the compass and the anchors change, so the tree is described and compared again, values are
// held by the throttle and its timer wakes the host. The bridge keeps no event (it clears its
// list in each call, so the list's capacity is reused): only the library's own work is counted.
// Warm-up is one whole orbit plus 3a's warm-up, as the frame case.
TEST_CASE("the reference HUD allocates nothing with an active reader") {
    wb::Context ctx;
    wb::test::RecordingRenderer renderer;
    renderer.recordFrames = false;
    ctx.setRenderer(&renderer);
    wb::test::RecordingAccessBridge bridge;
    std::size_t events = 0;
    bridge.onEvents = [&](wb::AccessTree&, std::span<const wb::AccessEvent>) {
        events += bridge.events.size();
        bridge.events.clear();
    };
    wb::test::ReferenceHud hud = wb::test::buildReferenceHud(ctx);
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    REQUIRE(ctx.accessibilityTree() != nullptr);
    auto frame = [&] {
        hud.step(1.f / 60);
        ctx.update(1.0 / 60);
        ctx.prepareFrame();
        ctx.render();
    };
    for (int i = 0; i < wb::test::ReferenceHud::kCycleFrames + wb::test::ReferenceHud::kWarmUpFrames; ++i) frame();
    const int renders = renderer.renderCount;
    const std::size_t eventsBefore = events;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < wb::test::ReferenceHud::kMeasuredFrames; ++i) frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(renderer.renderCount - renders == wb::test::ReferenceHud::kMeasuredFrames);
    CHECK(events > eventsBefore);  // the reader was told of the changes
    CHECK(hud.transients->liveCount() >= 100);
    // The HUD's widgets are in the tree; the decorative layer is not.
    wb::AccessTree& t = *ctx.accessibilityTree();
    CHECK(t.node({hud.health->serial(), 0}) != nullptr);
    CHECK(t.node({hud.score->serial(), 0}) != nullptr);
    CHECK(t.node({hud.compass->serial(), 0}) != nullptr);
    CHECK(t.node({hud.transients->serial(), 0}) == nullptr);
    ctx.setAccessibilityBridge(nullptr);
}

TEST_CASE("describing a widget with no overrides allocates nothing") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{200, 100}});
    auto& b = win.root().add<wb::Button>("OK");
    b.setLabel("A label long enough to need the heap for its characters");
    b.setTooltip("A tooltip long enough to need the heap for its characters");
    wb::AccessInfo info;
    b.describeAccessibilityInto(info);  // the strings grow once
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 10; ++i) b.describeAccessibilityInto(info);
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(info.name == "A label long enough to need the heap for its characters");
    CHECK(info.description == "A tooltip long enough to need the heap for its characters");
}
