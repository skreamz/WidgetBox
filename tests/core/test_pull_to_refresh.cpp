// Pull-to-refresh (gap batch 9, Task 7): a touch pull down at a ScrollArea's top past
// kRefreshPull emits refreshRequested once and holds the "refresh" indicator open until
// endRefresh(); the same request through the accessibility action "Refresh".
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::AccessAction;
using wb::Overscroll;
using wb::PointerAction;
using wb::PointerType;
using wb::ScrollArea;

constexpr double kFrame = 1.0 / 60;
constexpr float kPull = ScrollArea::kRefreshPull;

// The rubber band's displacement for a finger excess x on an axis of extent d.
float band(float x, float d) { return (1 - 1 / (x * ScrollArea::kOverscrollResistance / d + 1)) * d; }

bool near(float a, float b) { return std::abs(a - b) < 0.01f; }

// A 300 x 200 window filled by a ScrollArea holding `n` plain rows 40 high, pull-to-refresh on.
struct Rig {
    wb::Context ctx;
    wb::Window& win;
    ScrollArea* sa = nullptr;
    std::vector<wb::Widget*> rows;
    int refreshes = 0;

    explicit Rig(Overscroll mode, int n = 25) : win(ctx.createWindow({.size{300, 200}})) {
        ctx.setGestureSettings({.overscroll = mode});
        sa = &win.root().add<ScrollArea>();
        for (int i = 0; i < n; ++i) {
            auto& r = sa->add<wb::Widget>();
            r.layout().preferred.h = 40;
            rows.push_back(&r);
        }
        sa->setPullToRefresh(true);
        sa->refreshRequested.connect([this] { ++refreshes; });
        ctx.update(0);
    }
    void pt(PointerAction a, wb::Vec2 p, double dt = kFrame) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
        ctx.update(dt);
    }
    // A touch pan from (100, 50) down by `by` in steps of 20, held there.
    void pull(float by) {
        float y = 50;
        pt(PointerAction::Down, {100, y});
        const float step = by > 0 ? 20.f : -20.f;
        while (std::abs(50 + by - y) > 20) pt(PointerAction::Move, {100, y += step});
        pt(PointerAction::Move, {100, 50 + by});
    }
    // A pull of `by`, the finger resting (no fling), then lifted.
    void pullAndRelease(float by) {
        pull(by);
        ctx.update(0.2);
        pt(PointerAction::Up, {100, 50 + by});
    }
    void settle(double seconds = 2) {
        for (double t = 0; t < seconds; t += kFrame) ctx.update(kFrame);
    }
    float top() const { return rows[0]->bounds().y; }
};

}  // namespace

TEST_CASE("pull-to-refresh is off by default and a pull then only overscrolls") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    ctx.setGestureSettings({.overscroll = Overscroll::Off});
    auto& sa = win.root().add<ScrollArea>();
    sa.add<wb::Widget>().layout().preferred.h = 1000;
    ctx.update(0);
    CHECK_FALSE(sa.pullToRefresh());
    CHECK_FALSE(sa.refreshing());
    int refreshes = 0;
    sa.refreshRequested.connect([&] { ++refreshes; });
    ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Touch, {100, 50}, 0, 1});
    ctx.update(kFrame);
    for (float y = 70; y <= 170; y += 20) {
        ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Touch, {100, y}, 0, 1});
        ctx.update(kFrame);
    }
    CHECK(sa.children()[0]->bounds().y == 0);
    ctx.update(0.2);
    ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Touch, {100, 170}, 0, 1});
    ctx.update(kFrame);
    CHECK(refreshes == 0);
    CHECK_FALSE(sa.refreshing());
}

TEST_CASE("a pull past 64 units emits refreshRequested once and holds") {
    CHECK(kPull == 64.f);
    Rig r(Overscroll::Bounce);
    REQUIRE(r.sa->pullToRefresh());
    r.pull(100);
    // Up to the threshold the content follows the finger 1:1, past it on the rubber band.
    CHECK(near(r.top(), kPull + band(100 - kPull, 200)));
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    CHECK(r.sa->scrollOffset() == wb::Vec2{0, 0});
    CHECK(r.refreshes == 0);
    CHECK_FALSE(r.sa->refreshing());
    r.ctx.update(0.2);
    r.pt(PointerAction::Up, {100, 150});
    CHECK(r.refreshes == 1);
    CHECK(r.sa->refreshing());
    // It springs back to the indicator's height and holds there.
    r.settle();
    CHECK(near(r.top(), kPull));
    CHECK(r.sa->refreshing());
    CHECK(r.refreshes == 1);
    CHECK(r.sa->scrollOffset() == wb::Vec2{0, 0});
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
}

TEST_CASE("a pull short of the threshold springs back and emits nothing") {
    Rig r(Overscroll::Bounce);
    r.pull(40);
    CHECK(near(r.top(), 40));
    r.ctx.update(0.2);
    r.pt(PointerAction::Up, {100, 90});
    CHECK(r.refreshes == 0);
    CHECK_FALSE(r.sa->refreshing());
    // A spring, not a jump.
    r.ctx.update(kFrame);
    CHECK(r.top() > 0);
    CHECK(r.top() < 40);
    r.settle();
    CHECK(r.top() == 0);
    CHECK(r.refreshes == 0);
    CHECK_FALSE(r.sa->flinging());
}

TEST_CASE("wheel and mouse do not pull") {
    Rig r(Overscroll::Bounce);
    r.ctx.queueEvent(r.win.id(), wb::ScrollEvent{{100, 100}, {0, 5}});
    r.ctx.update(kFrame);
    CHECK(r.top() == 0);
    r.ctx.queueEvent(r.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, {100, 50}});
    r.ctx.update(kFrame);
    for (float y = 70; y <= 170; y += 20) {
        r.ctx.queueEvent(r.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, {100, y}});
        r.ctx.update(kFrame);
    }
    CHECK(r.top() == 0);
    r.ctx.queueEvent(r.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, {100, 170}});
    r.ctx.update(kFrame);
    CHECK(r.refreshes == 0);
    CHECK_FALSE(r.sa->refreshing());
}

TEST_CASE("endRefresh springs back and clears refreshing") {
    Rig r(Overscroll::Bounce);
    r.pullAndRelease(100);
    r.settle();
    REQUIRE(r.sa->refreshing());
    REQUIRE(near(r.top(), kPull));
    r.sa->endRefresh();
    CHECK_FALSE(r.sa->refreshing());
    r.ctx.update(kFrame);
    CHECK(r.top() > 0);
    CHECK(r.top() < kPull);
    r.settle();
    CHECK(r.top() == 0);
    CHECK(r.refreshes == 1);
    // Under reduced motion it is instant.
    Rig m(Overscroll::Bounce);
    m.pullAndRelease(100);
    m.settle();
    REQUIRE(m.sa->refreshing());
    m.ctx.setReducedMotionOverride(true);
    m.sa->endRefresh();
    m.ctx.update(0);
    CHECK(m.top() == 0);
    CHECK_FALSE(m.sa->flinging());
}

TEST_CASE("endRefresh without a refresh does nothing") {
    Rig r(Overscroll::Bounce);
    r.sa->endRefresh();
    r.ctx.update(kFrame);
    CHECK_FALSE(r.sa->refreshing());
    CHECK(r.top() == 0);
    CHECK_FALSE(r.sa->flinging());
    // Nor while a pull is held short of release.
    r.pull(40);
    r.sa->endRefresh();
    r.ctx.update(kFrame);
    CHECK(near(r.top(), 40));
    r.ctx.update(0.2);
    r.pt(PointerAction::Up, {100, 90});
    r.settle();
    CHECK(r.top() == 0);
    CHECK(r.refreshes == 0);
    // And with pull-to-refresh off.
    r.sa->setPullToRefresh(false);
    r.sa->endRefresh();
    CHECK_FALSE(r.sa->refreshing());
    CHECK(r.refreshes == 0);
}

TEST_CASE("a second pull while refreshing does not emit again") {
    Rig r(Overscroll::Bounce);
    r.pullAndRelease(100);
    r.settle();
    REQUIRE(r.refreshes == 1);
    // A new pull from the held indicator: it opens further, and lets go back to the hold.
    r.pull(100);
    CHECK(r.top() > kPull);
    r.ctx.update(0.2);
    r.pt(PointerAction::Up, {100, 150});
    CHECK(r.refreshes == 1);
    CHECK(r.sa->refreshing());
    r.settle();
    CHECK(near(r.top(), kPull));
    CHECK(r.refreshes == 1);
}

TEST_CASE("turning pull-to-refresh off while refreshing ends it without emitting") {
    Rig r(Overscroll::Bounce);
    r.pullAndRelease(100);
    r.settle();
    REQUIRE(r.sa->refreshing());
    r.sa->setPullToRefresh(false);
    CHECK_FALSE(r.sa->pullToRefresh());
    CHECK_FALSE(r.sa->refreshing());
    r.ctx.update(0);
    CHECK(r.top() == 0);
    CHECK(r.refreshes == 1);
    // A pull now only overscrolls.
    r.pullAndRelease(100);
    r.settle();
    CHECK(r.refreshes == 1);
    CHECK_FALSE(r.sa->refreshing());
    CHECK(r.top() == 0);
    // Turned off in the middle of a pull: the pull goes, and its release emits nothing.
    Rig h(Overscroll::Bounce);
    h.pull(100);
    h.sa->setPullToRefresh(false);
    h.ctx.update(0);
    CHECK(h.top() <= 0.f);
    h.ctx.update(0.2);
    h.pt(PointerAction::Up, {100, 150});
    h.settle();
    CHECK(h.refreshes == 0);
    CHECK_FALSE(h.sa->refreshing());
    CHECK(h.top() == 0);
}

TEST_CASE("pull-to-refresh works with overscroll Off and with content shorter than the view") {
    // Overscroll Off: the content follows the finger up to the threshold, with no spring.
    Rig r(Overscroll::Off);
    r.pull(40);
    CHECK(near(r.top(), 40));
    r.ctx.update(0.2);
    r.pt(PointerAction::Up, {100, 90});
    CHECK(r.top() == 0);  // no spring
    CHECK(r.refreshes == 0);
    r.pull(100);
    CHECK(near(r.top(), kPull));  // stops at the threshold
    r.ctx.update(0.2);
    r.pt(PointerAction::Up, {100, 150});
    CHECK(r.refreshes == 1);
    CHECK(near(r.top(), kPull));
    r.sa->endRefresh();
    r.ctx.update(0);
    CHECK(r.top() == 0);  // no spring
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});

    // Content shorter than the view (two rows, 80 of 200) still pulls.
    for (Overscroll mode : {Overscroll::Off, Overscroll::Bounce}) {
        CAPTURE(static_cast<int>(mode));
        Rig s(mode, 2);
        s.pull(40);
        CHECK(near(s.top(), 40));
        s.ctx.update(0.2);
        s.pt(PointerAction::Up, {100, 90});
        s.settle();
        CHECK(s.top() == 0);
        CHECK(s.refreshes == 0);
        s.pullAndRelease(100);
        CHECK(s.refreshes == 1);
        s.settle();
        CHECK(near(s.top(), kPull));
        CHECK(s.rows[1]->bounds().y == doctest::Approx(kPull + 40));
        s.sa->endRefresh();
        s.settle();
        CHECK(s.top() == 0);
    }
}

TEST_CASE("a scroll away from a held refresh closes the indicator, and endRefresh still ends it") {
    Rig r(Overscroll::Off);
    r.pullAndRelease(100);
    REQUIRE(near(r.top(), kPull));
    // The wheel scrolls the content as usual; the indicator gives up its room.
    r.ctx.queueEvent(r.win.id(), wb::ScrollEvent{{100, 100}, {0, -1}});
    r.ctx.update(0);
    CHECK(r.sa->scrollOffset().y == ScrollArea::kWheelStep);
    CHECK(r.top() == -ScrollArea::kWheelStep);
    CHECK(r.sa->refreshing());
    r.sa->endRefresh();
    r.ctx.update(0);
    CHECK_FALSE(r.sa->refreshing());
    CHECK(r.top() == -ScrollArea::kWheelStep);
    CHECK(r.refreshes == 1);
}

TEST_CASE("destroying the area from refreshRequested is safe") {
    Rig r(Overscroll::Bounce);
    r.sa->refreshRequested.connect([&r] { r.sa->remove(wb::Transition::Immediate); });
    r.pullAndRelease(100);
    r.settle(0.5);
    CHECK(r.refreshes == 1);
    CHECK(r.win.root().children().empty());
}

TEST_CASE("the refresh accessibility action requests a refresh") {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::test::RecordingAccessBridge bridge;
    ctx.setPlatform(&platform);
    auto& win = ctx.createWindow({.title = "Main", .size{300, 200}});
    auto& sa = win.root().add<ScrollArea>();
    sa.add<wb::Widget>().layout().preferred.h = 1000;
    int refreshes = 0;
    sa.refreshRequested.connect([&] { ++refreshes; });
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    auto frame = [&] {
        ctx.update(0);
        ctx.render();
    };
    frame();
    frame();
    const wb::AccessNodeId id{sa.serial(), 0};
    auto actions = [&] {
        REQUIRE(ctx.accessibilityTree() != nullptr);
        const wb::AccessNode* n = ctx.accessibilityTree()->node(id);
        REQUIRE(n != nullptr);
        return n->info.actions;
    };
    // Not offered while pull-to-refresh is off.
    CHECK_FALSE(actions().has(AccessAction::Refresh));
    CHECK_FALSE(ctx.requestAccessibilityAction(id, AccessAction::Refresh));
    sa.setPullToRefresh(true);
    frame();
    frame();
    CHECK(actions().has(AccessAction::Refresh));
    REQUIRE(ctx.requestAccessibilityAction(id, AccessAction::Refresh));
    frame();
    frame();
    CHECK(refreshes == 1);
    CHECK(sa.refreshing());
    // Not offered while refreshing: a second request is refused.
    CHECK_FALSE(actions().has(AccessAction::Refresh));
    CHECK_FALSE(ctx.requestAccessibilityAction(id, AccessAction::Refresh));
    frame();
    CHECK(refreshes == 1);
    sa.endRefresh();
    frame();
    frame();
    CHECK(actions().has(AccessAction::Refresh));
    ctx.setAccessibilityBridge(nullptr);
    ctx.setPlatform(nullptr);
}

TEST_CASE("the indicator part paints while pulled and refreshing") {
    Rig r(Overscroll::Bounce);
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::NineSlice box, mark;
    box.texture = static_cast<wb::TextureId>(71);
    box.textureSize = {32, 32};
    mark.texture = static_cast<wb::TextureId>(72);
    mark.textureSize = {32, 32};
    theme->rule({.type = "ScrollArea", .part = "refresh"}, {.skin = box, .mark = mark});
    r.ctx.setTheme(theme);
    r.ctx.update(0);
    auto drawn = [&](std::uint32_t tex) {
        const wb::DrawList& dl = r.ctx.paintWindow(r.win);
        for (const wb::DrawCmd& c : dl.commands)
            if (c.texture == static_cast<wb::TextureId>(tex) && c.indexCount > 0) return true;
        return false;
    };
    CHECK_FALSE(drawn(71));
    CHECK_FALSE(drawn(72));
    r.pull(40);
    CHECK(drawn(71));
    CHECK(drawn(72));
    r.ctx.update(0.2);
    r.pt(PointerAction::Up, {100, 90});
    r.settle();
    CHECK_FALSE(drawn(71));
    r.pullAndRelease(100);
    r.settle();
    REQUIRE(r.sa->refreshing());
    CHECK(drawn(71));
    CHECK(drawn(72));
    r.sa->endRefresh();
    r.settle();
    CHECK_FALSE(drawn(71));
    CHECK_FALSE(drawn(72));
}

TEST_CASE("the built-in themes draw the indicator in their primary colour") {
    for (const auto& theme : {wb::themes::dark(), wb::themes::light(), wb::themes::editorDark(), wb::themes::editorLight()}) {
        Rig r(Overscroll::Off);
        r.ctx.setTheme(theme);
        r.ctx.update(0);
        r.pullAndRelease(100);
        REQUIRE(r.sa->refreshing());
        const std::uint32_t rgb = theme->tokens().palette.primary.packABGR() & 0x00ffffffu;
        const wb::DrawList& dl = r.ctx.paintWindow(r.win);
        bool found = false;
        for (const wb::Vertex& v : dl.vertices)
            if ((v.color & 0x00ffffffu) == rgb) found = true;
        CHECK(found);
    }
}

TEST_CASE("endRefresh ahead of an announced update springs back from the hold") {
    Rig r(Overscroll::Bounce);
    r.pullAndRelease(100);
    r.settle();
    REQUIRE(near(r.top(), kPull));
    wb::detail::UpdateHook::announce(r.ctx, 10);
    r.sa->endRefresh();
    r.ctx.update(10);
    wb::detail::UpdateHook::done(r.ctx);
    r.ctx.update(kFrame);
    CHECK(r.top() > 0);
    CHECK(r.top() < kPull);
    r.settle();
    CHECK(r.top() == 0);
}
