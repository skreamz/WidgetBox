// Scaling presets, minimum targets and overscan (Layer 3e Task 7).
#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// A widget that measures 30 x 20.
struct Fixed : wb::Widget {
    bool canFocus = false;
    bool focusable() const override { return canFocus; }
    wb::Size measure(wb::Size) override { return {30, 20}; }
};

void checkRect(wb::Rect r, wb::Rect want) {
    CHECK(r.x == doctest::Approx(want.x));
    CHECK(r.y == doctest::Approx(want.y));
    CHECK(r.w == doctest::Approx(want.w));
    CHECK(r.h == doctest::Approx(want.h));
}

struct Shot {
    std::vector<wb::Rect> rects;
    std::vector<wb::Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::size_t commands = 0;
};

Shot build(bool setDesktop) {
    wb::Context ctx;
    if (setDesktop) ctx.setScalePreset(wb::presets::desktop());
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& col = win.root().add<wb::Column>();
    auto& a = col.add<wb::Button>("Play");
    auto& l = col.add<wb::Label>("hello");
    ctx.update(0);
    Shot s;
    s.rects = {a.bounds(), l.bounds(), col.bounds()};
    const wb::DrawList& dl = ctx.paintWindow(win);
    s.vertices = dl.vertices;
    s.indices = dl.indices;
    s.commands = dl.commands.size();
    return s;
}

}  // namespace

TEST_CASE("the default preset is desktop and changes nothing") {
    wb::Context probe;
    CHECK(probe.scalePreset().name == "desktop");
    const Shot a = build(false);
    const Shot b = build(true);
    REQUIRE(a.vertices.size() == b.vertices.size());
    CHECK(a.vertices.size() > 0);
    CHECK(a.indices == b.indices);
    CHECK(a.commands == b.commands);
    CHECK(std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(wb::Vertex)) == 0);
    for (std::size_t i = 0; i < a.rects.size(); ++i) checkRect(a.rects[i], b.rects[i]);
}

TEST_CASE("the built-in presets carry the table's values") {
    const auto check = [](const wb::ScalePreset& p, const char* name, float scale, float font, float minT,
                          float over, float margin) {
        CHECK(p.name == name);
        CHECK(p.scale == scale);
        CHECK(p.fontScale == font);
        CHECK(p.minTargetSize == minT);
        CHECK(p.overscan == over);
        CHECK(p.safeMargin == wb::Insets::all(margin));
    };
    check(wb::presets::desktop(), "desktop", 1, 1, 0, 0, 0);
    check(wb::presets::tv(), "tv", 1.5f, 1.25f, 48, 0.05f, 0);
    check(wb::presets::handheld(), "handheld", 1.25f, 1.1f, 40, 0, 8);
    check(wb::presets::phone(), "phone", 1, 1, 48, 0, 8);
}

TEST_CASE("preset values are sanitised") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    wb::Context ctx;
    ctx.setScalePreset({"bad", nan, inf, -inf, nan, {nan, -3, inf, 5}});
    const wb::ScalePreset& p = ctx.scalePreset();
    CHECK(p.name == "bad");
    CHECK(p.scale == 1);
    CHECK(p.fontScale == 1);
    CHECK(p.minTargetSize == 0);
    CHECK(p.overscan == 0);
    CHECK(p.safeMargin == wb::Insets{0, 0, 0, 5});
    ctx.setScalePreset({"neg", -2, -2, -2, -2, {}});
    CHECK(p.scale == 0.25f);
    CHECK(p.fontScale == 0.5f);
    CHECK(p.minTargetSize == 0);
    CHECK(p.overscan == 0);
    ctx.setScalePreset({"big", 100, 100, 1000, 5, {}});
    CHECK(p.scale == 8);
    CHECK(p.fontScale == 4);
    CHECK(p.minTargetSize == 256);
    CHECK(p.overscan == 0.2f);
    ctx.setUserScale(64);
    CHECK(ctx.userScale() == 64);  // 64 * 8 clamps
}

TEST_CASE("userScale is the host scale times the preset scale") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{600, 300}});
    ctx.setUserScale(2);
    ctx.setScalePreset(wb::presets::tv());
    CHECK(ctx.userScale() == doctest::Approx(3));
    CHECK(win.layoutSize().w == doctest::Approx(200));
    ctx.setUserScale(4);
    CHECK(ctx.userScale() == doctest::Approx(6));
    ctx.setScalePreset(wb::presets::desktop());
    CHECK(ctx.userScale() == doctest::Approx(4));
    ctx.setUserScale(100);  // invalid: ignored
    CHECK(ctx.userScale() == doctest::Approx(4));
}

TEST_CASE("fontScale scales resolved font sizes and re-resolves without animating") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& l = win.root().add<wb::Column>().add<wb::Label>("hello");
    auto& b = win.root().add<wb::Button>("x");
    ctx.update(0);
    const float base = l.style().fontSize;
    const float baseB = b.style().fontSize;
    REQUIRE(base > 0);
    wb::ScalePreset p = wb::presets::desktop();
    p.name = "big";
    p.fontScale = 2;
    ctx.setScalePreset(p);
    CHECK(l.style().fontSize == doctest::Approx(base * 2));  // no update(dt): already snapped
    CHECK(b.style().fontSize == doctest::Approx(baseB * 2));
    ctx.update(0.016);
    CHECK(l.style().fontSize == doctest::Approx(base * 2));
    ctx.setScalePreset(wb::presets::desktop());
    ctx.update(0.016);
    CHECK(l.style().fontSize == doctest::Approx(base));
}

TEST_CASE("minTargetSize grows focusable widgets and list rows only") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 400}});
    auto& col = win.root().add<wb::Column>();
    auto& f = col.add<Fixed>();
    f.canFocus = true;
    f.layout().crossAlign = wb::Align::Start;
    auto& n = col.add<Fixed>();
    n.layout().crossAlign = wb::Align::Start;
    auto& list = col.add<wb::ListView>();
    list.layout().preferred = wb::Size{300, 200};
    list.setRowHeight(0);
    list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"a", "b", "c"}));
    ctx.update(0);
    const float row = list.rowHeight();
    CHECK(f.bounds().h == doctest::Approx(20));
    CHECK(f.bounds().w == doctest::Approx(30));
    wb::ScalePreset p = wb::presets::desktop();
    p.name = "t";
    p.minTargetSize = 48;
    ctx.setScalePreset(p);
    ctx.update(0);
    CHECK(f.bounds().h == doctest::Approx(48));
    CHECK(f.bounds().w == doctest::Approx(48));
    CHECK(n.bounds().h == doctest::Approx(20));
    CHECK(n.bounds().w == doctest::Approx(30));
    CHECK(list.rowHeight() >= 48);
    CHECK(list.rowHeight() > row);
    ctx.setScalePreset(wb::presets::desktop());
    ctx.update(0);
    CHECK(f.bounds().h == doctest::Approx(20));
    CHECK(list.rowHeight() == doctest::Approx(row));
}

TEST_CASE("minTargetSize makes tabs at least that tall") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 200}});
    auto& bar = win.root().add<wb::TabBar>();
    bar.addTab({.text = "one"});
    ctx.update(0);
    const float h = bar.measure({400, 200}).h;
    wb::ScalePreset p = wb::presets::desktop();
    p.name = "t";
    p.minTargetSize = 60;
    ctx.setScalePreset(p);
    ctx.update(0);
    CHECK(bar.measure({400, 200}).h >= 60);
    CHECK(h < 60);
}

TEST_CASE("tv overscan insets the content rect by 5 percent of each dimension") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{1920, 1080}});
    ctx.setScalePreset(wb::presets::tv());  // scale 1.5: layout 1280 x 720
    checkRect({0, 0, win.layoutSize().w, win.layoutSize().h}, {0, 0, 1280, 720});
    checkRect(win.contentRect(), {64, 36, 1152, 648});
    checkRect(win.safeRect(), {64, 36, 1152, 648});
}

TEST_CASE("overscan and platform safe insets combine by max and the margin adds") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{1920, 1080}});
    wb::ScalePreset p = wb::presets::tv();
    p.safeMargin = wb::Insets::all(10);
    ctx.setScalePreset(p);
    win.setSafeInsets({0, 66, 0, 0});  // platform 66 / 1.5 = 44 layout units on top
    // top: max(44, 36) + 10; bottom: max(0, 36) + 10; left and right: 64 + 10.
    checkRect(win.contentRect(), {74, 54, 1280 - 148, 720 - 54 - 46});
    checkRect(win.safeRect(), win.contentRect());
}

TEST_CASE("respectSafeArea false turns overscan and margins off but safeRect keeps them") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{1920, 1080}});
    wb::ScalePreset p = wb::presets::tv();
    p.safeMargin = wb::Insets::all(10);
    ctx.setScalePreset(p);
    const wb::Rect safe = win.safeRect();
    win.setRespectSafeArea(false);
    checkRect(win.contentRect(), {0, 0, 1280, 720});
    checkRect(win.safeRect(), safe);
    checkRect(safe, {74, 46, 1280 - 148, 720 - 92});
    CHECK(win.safeInsets() == wb::Insets{});
}

TEST_CASE("a preset switch relayouts once and fires scalePresetChanged once") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{600, 300}});
    struct Counting : wb::Widget {
        int arranges = 0;
        void arrange(wb::Rect r) override {
            ++arranges;
            Widget::arrange(r);
        }
    };
    auto& c = win.root().add<Counting>();
    ctx.update(0);
    int fired = 0;
    auto conn = ctx.scalePresetChanged.connect([&] { ++fired; });
    const auto epoch = win.layoutEpoch();
    const int before = c.arranges;
    ctx.setScalePreset(wb::presets::tv());
    CHECK(fired == 1);
    CHECK(win.layoutEpoch() != epoch);
    ctx.update(0);
    CHECK(c.arranges == before + 1);
    ctx.update(0);
    CHECK(c.arranges == before + 1);
    ctx.setScalePreset(wb::presets::tv());  // equal: silent
    CHECK(fired == 1);
    ctx.update(0);
    CHECK(c.arranges == before + 1);
    ctx.setScalePreset(wb::presets::phone());
    CHECK(fired == 2);
}
