// The spec's reference HUD (Layer 3f, section 8) in steady state: what it holds, and that a frame
// of its host work (ReferenceHud::step), update, prepareFrame and render lays nothing out again.
#include <algorithm>
#include <cstddef>
#include <cstdint>

#include <doctest/doctest.h>

#include "reference_hud.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// One frame as the host runs it.
void frame(wb::Context& ctx, wb::test::ReferenceHud& hud) {
    hud.step(1.f / 60);
    ctx.update(1.0 / 60);
    ctx.prepareFrame();
    ctx.render();
}

}  // namespace

TEST_CASE("the reference HUD holds the spec's widgets") {
    wb::Context ctx;
    wb::test::RecordingRenderer renderer;
    renderer.recordFrames = false;
    ctx.setRenderer(&renderer);
    wb::test::ReferenceHud hud = wb::test::buildReferenceHud(ctx);
    // Past a whole life (0.9 s, 54 frames), so the live count has settled.
    for (int i = 0; i < 60; ++i) frame(ctx, hud);
    CHECK(hud.window->size().w == 1280);
    CHECK(hud.window->size().h == 720);
    CHECK(hud.minimap->markerCount() == 12);
    CHECK(hud.compass->markerCount() == 6);
    CHECK(hud.anchors->anchorCount() == 20);
    // 14 Label name plates (4 of them Edge) and 6 small ValueBars, each bar a spawn point.
    int labels = 0, bars = 0;
    for (const wb::Widget* w : hud.hideAnchors) {
        labels += dynamic_cast<const wb::Label*>(w) ? 1 : 0;
        bars += dynamic_cast<const wb::ValueBar*>(w) ? 1 : 0;
    }
    for (const wb::Widget* w : hud.edgeAnchors) labels += dynamic_cast<const wb::Label*>(w) ? 1 : 0;
    CHECK(labels == 14);
    CHECK(bars == 6);
    for (const wb::Vec3 p : hud.barPositions) {
        const bool atBar = std::any_of(hud.hideAnchors.begin(), hud.hideAnchors.end(), [&](const wb::Widget* w) {
            const wb::WorldAnchor* a = hud.anchors->anchorOf(*w);
            return dynamic_cast<const wb::ValueBar*>(w) && a && a->position.x == p.x && a->position.y == p.y &&
                   a->position.z == p.z;
        });
        CHECK(atBar);
    }
    CHECK(hud.transients->capacity() == 128);
    CHECK(ctx.inputFamily() == wb::InputFamily::Touch);
    CHECK(hud.touch->visible());
    CHECK(hud.stick->visible());
    CHECK(hud.buttonA->visible());
    CHECK(hud.buttonB->visible());
    // 2 per frame living 0.9 s at 60 frames a second: 108 live.
    CHECK(hud.transients->liveCount() >= 100);
    CHECK(hud.transients->liveCount() <= 110);
    // The 16 Hide anchors stay in view all round the orbit; the 4 Edge ones never hide.
    for (const wb::Widget* w : hud.hideAnchors) CHECK(hud.anchors->onScreen(*w));
    for (const wb::Widget* w : hud.edgeAnchors) CHECK((hud.anchors->onScreen(*w) || hud.anchors->atEdge(*w)));
    CHECK(renderer.renderCount > 0);
    CHECK(renderer.lastVertices > 0);
}

TEST_CASE("the reference HUD never relayouts in steady state") {
    wb::Context ctx;
    wb::test::RecordingRenderer renderer;
    renderer.recordFrames = false;
    ctx.setRenderer(&renderer);
    wb::test::ReferenceHud hud = wb::test::buildReferenceHud(ctx);
    // Beside the HUD's widgets: measured again only if a layout pass re-measures the canvas.
    auto& leaf = hud.canvas->add<wb::test::CountingLeaf>();
    leaf.layout().offsets = {600, 300, 640, 320};
    for (int i = 0; i < wb::test::ReferenceHud::kWarmUpFrames; ++i) frame(ctx, hud);
    leaf.reset();
    const std::uint64_t measures = wb::test::measureCalls();
    const int renders = renderer.renderCount;
    const std::int64_t score = hud.score->displayedValue();
    const float health = hud.health->displayedValue();
    int atEdge = 0, edgeOnScreen = 0, hiddenHide = 0;
    for (int i = 0; i < wb::test::ReferenceHud::kMeasuredFrames; ++i) {
        frame(ctx, hud);
        for (const wb::Widget* w : hud.hideAnchors) hiddenHide += hud.anchors->onScreen(*w) ? 0 : 1;
        for (const wb::Widget* w : hud.edgeAnchors) {
            atEdge += hud.anchors->atEdge(*w) ? 1 : 0;
            edgeOnScreen += hud.anchors->onScreen(*w) ? 1 : 0;
        }
    }
    CHECK(leaf.measures == 0);
    CHECK(wb::test::measureCalls() == measures);
    // Every frame drew, and the scene moved: the counter counted, the bar changed, and the Edge
    // anchors spent frames both at the edge and on screen.
    CHECK(renderer.renderCount - renders == wb::test::ReferenceHud::kMeasuredFrames);
    CHECK(hud.score->displayedValue() != score);
    CHECK(hud.health->displayedValue() != health);
    CHECK(hiddenHide == 0);
    CHECK(atEdge > 0);
    CHECK(edgeOnScreen > 0);
}
