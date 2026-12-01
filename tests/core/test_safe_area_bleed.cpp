#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <variant>

#include "widgetbox/dialog.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/tab_bar.hpp"

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widgets.hpp"

namespace {

struct Header : wb::Panel {
    int presses = 0;
    bool handleEvent(const wb::Event& e) override {
        if (const auto* p = std::get_if<wb::PointerEvent>(&e); p && p->action == wb::PointerAction::Down) ++presses;
        return true;
    }
};

// A 400x800 window with 44 units unsafe at the top and a 60-high header Panel at the root's top.
struct Fixture {
    wb::Context ctx;
    wb::Window& w;
    Header& header;
    Fixture() : w(ctx.createWindow({.size = {400, 800}})), header(w.root().add<wb::Column>().add<Header>()) {
        w.setSafeInsets({0, 44, 0, 0});
        header.layout().preferred.h = 60.f;
        header.layout().crossAlign = wb::Align::Fill;
        ctx.update(0);
    }
    // The topmost painted vertex; edges carry half a physical pixel of anti-aliasing fringe.
    float minY() {
        const auto& dl = ctx.paintWindow(w);
        float y = std::numeric_limits<float>::max();
        for (const auto& v : dl.vertices) y = std::min(y, v.pos.y);
        return y;
    }
};

}  // namespace

TEST_CASE("a header bleeding at the top paints its background to the window's top edge") {
    Fixture f;
    const wb::Rect before = f.header.bounds();
    CHECK(before.y == doctest::Approx(44));
    auto& child = f.header.add<wb::Label>("title");
    f.ctx.update(0);
    const wb::Rect childBefore = child.bounds();
    CHECK(f.minY() > 40);  // without bleed nothing paints above the safe edge
    f.header.setSafeAreaBleed({.top = true});
    f.ctx.update(0);
    CHECK(std::abs(f.minY()) <= 1);
    CHECK(f.header.backgroundRect().y == doctest::Approx(0));
    CHECK(f.header.backgroundRect().h == doctest::Approx(before.h + 44));
    CHECK(f.header.bounds().y == doctest::Approx(before.y));
    CHECK(f.header.bounds().h == doctest::Approx(before.h));
    CHECK(child.bounds().y == doctest::Approx(childBefore.y));
    CHECK(f.header.safeAreaBleed() == wb::SafeAreaBleed{.top = true});
}

TEST_CASE("a widget not touching the safe edge does not bleed") {
    Fixture f;
    f.header.layout().margin = wb::Insets{0, 10, 0, 0};
    f.header.setSafeAreaBleed(wb::SafeAreaBleed::all());
    f.ctx.update(0);
    CHECK(f.header.bounds().y == doctest::Approx(54));
    const wb::Rect b = f.header.backgroundRect();
    CHECK(b.y == doctest::Approx(54));  // the top edge is 10 off contentRect's
    CHECK(b.h == doctest::Approx(f.header.bounds().h));
    CHECK(f.minY() > 50);
}

TEST_CASE("bleed does not change hit testing") {
    Fixture f;
    f.header.setSafeAreaBleed({.top = true});
    f.ctx.update(0);
    f.ctx.queueEvent(f.w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {200, 10}});
    f.ctx.update(0);
    CHECK(f.header.presses == 0);
    f.ctx.queueEvent(f.w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {200, 50}});
    f.ctx.update(0);
    CHECK(f.header.presses == 1);
}

TEST_CASE("bleed follows a safe-inset change on the next paint") {
    Fixture f;
    f.header.setSafeAreaBleed({.top = true});
    f.ctx.update(0);
    CHECK(f.header.backgroundRect().h == doctest::Approx(104));
    f.w.setSafeInsets({0, 20, 0, 0});
    f.ctx.update(0);
    CHECK(f.header.backgroundRect().y == doctest::Approx(0));
    CHECK(f.header.backgroundRect().h == doctest::Approx(80));
    CHECK(std::abs(f.minY()) <= 1);
    f.w.setSafeInsets({});
    f.ctx.update(0);
    CHECK(f.header.backgroundRect().h == doctest::Approx(60));
}

TEST_CASE("respectSafeArea false makes bleed a no-op") {
    Fixture f;
    f.w.setRespectSafeArea(false);
    f.header.setSafeAreaBleed(wb::SafeAreaBleed::all());
    f.ctx.update(0);
    CHECK(f.header.bounds().y == doctest::Approx(0));
    const wb::Rect b = f.header.backgroundRect(), r = f.header.bounds();
    CHECK(b.x == doctest::Approx(r.x));
    CHECK(b.y == doctest::Approx(r.y));
    CHECK(b.w == doctest::Approx(r.w));
    CHECK(b.h == doctest::Approx(r.h));
}

TEST_CASE("a bleeding widget is not culled by a clip that holds only the bleed strip") {
    Fixture f;
    const wb::Rect strip{0, 0, 400, 44};
    auto paintInto = [&](wb::DrawList& dl) {
        wb::Painter p(dl, 1.f, strip);
        wb::TestAccess::paintTree(f.header, p, strip);
    };
    wb::DrawList none;
    paintInto(none);  // no bleed: bounds() (y 44..104) misses the clip
    CHECK(none.vertices.empty());
    f.header.setSafeAreaBleed({.top = true});
    CHECK(f.header.inkBounds().y <= doctest::Approx(0));
    wb::DrawList bled;
    paintInto(bled);
    REQUIRE_FALSE(bled.vertices.empty());
    float y0 = 1e9f, y1 = -1e9f;
    for (const auto& v : bled.vertices) { y0 = std::min(y0, v.pos.y); y1 = std::max(y1, v.pos.y); }
    CHECK(y0 <= 0.f);
    CHECK(y1 >= 100.f);
}

TEST_CASE("a TabBar at the top bleeds its background") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {400, 800}});
    w.setSafeInsets({0, 44, 0, 0});
    auto& bar = w.root().add<wb::Column>().add<wb::TabBar>();
    bar.addTab({.text = "One"});
    ctx.update(0);
    auto minY = [&] {
        float y = std::numeric_limits<float>::max();
        for (const auto& v : ctx.paintWindow(w).vertices) y = std::min(y, v.pos.y);
        return y;
    };
    CHECK(minY() > 40);
    bar.setSafeAreaBleed({.top = true});
    ctx.update(0);
    CHECK(std::abs(minY()) <= 1);
}

TEST_CASE("a Dialog's scrim bleed is not culled by a clip that holds only the bleed strip") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {400, 800}});
    w.setSafeInsets({0, 44, 0, 0});
    auto& d = w.overlay().add<wb::Dialog>("T");
    d.open();
    ctx.update(0);
    CHECK(d.bounds().y == doctest::Approx(44));
    const wb::Rect strip{0, 0, 400, 44};
    auto paintInto = [&](wb::DrawList& dl) {
        wb::Painter p(dl, 1.f, strip);
        wb::TestAccess::paintTree(d, p, strip);
    };
    wb::DrawList none;
    paintInto(none);
    CHECK(none.vertices.empty());
    d.setSafeAreaBleed({.top = true});
    wb::DrawList bled;
    paintInto(bled);
    REQUIRE_FALSE(bled.vertices.empty());
    float y0 = 1e9f;
    for (const auto& v : bled.vertices) y0 = std::min(y0, v.pos.y);
    CHECK(y0 <= 0.f);
}

TEST_CASE("a transformed widget does not bleed") {
    Fixture f;
    f.header.setSafeAreaBleed({.top = true});
    f.header.setRenderTransform({.translate = {0, 1}});
    f.ctx.update(0);
    CHECK(f.header.backgroundRect().y == doctest::Approx(f.header.bounds().y));
}
