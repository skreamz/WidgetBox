// The system text scale, its opt-in and cap, and the one font factor (Layer 4c Task 1).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using doctest::Approx;

struct TextScalePlatform : wb::test::FakePlatform {
    std::optional<wb::TextScaleSettings> defaults;
    std::optional<wb::TextScaleSettings> textScaleDefaults() const override { return defaults; }
};

}  // namespace

TEST_CASE("system text scale is ignored until followSystem") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& l = win.root().add<wb::Label>("hello");
    ctx.update(0);
    const float base = l.style().fontSize;
    ctx.setSystemTextScale(1.5f);
    CHECK(ctx.systemTextScale() == 1.5f);
    CHECK(ctx.textScale() == 1.0f);
    CHECK(l.style().fontSize == Approx(base));
    ctx.setTextScaleSettings({.followSystem = true});
    CHECK(l.style().fontSize == Approx(base * 1.5f));
}

TEST_CASE("text scale multiplies with fontScale and clamps") {
    wb::Context ctx;
    ctx.setTextScaleSettings({.followSystem = true, .maxScale = 3.0f});
    wb::ScalePreset p = wb::presets::desktop();
    p.fontScale = 1.5f;
    ctx.setScalePreset(p);
    ctx.setSystemTextScale(2);
    CHECK(ctx.textScale() == 2.0f);
    CHECK(ctx.fontFactor() == Approx(3.0f));
    ctx.setSystemTextScale(5);
    CHECK(ctx.textScale() == 3.0f);
    CHECK(ctx.fontFactor() == Approx(4.0f));  // 4.5 clamps
    ctx.setSystemTextScale(0.85f);
    ctx.setScalePreset(wb::presets::desktop());
    CHECK(ctx.fontFactor() == Approx(0.85f));
    for (float bad : {std::numeric_limits<float>::quiet_NaN(), 0.0f, -1.0f}) {
        ctx.setSystemTextScale(2);
        ctx.setSystemTextScale(bad);
        CHECK(ctx.systemTextScale() == 1.0f);
        CHECK(ctx.fontFactor() == Approx(1.0f));
    }
    ctx.setTextScaleSettings({.followSystem = true, .maxScale = 0.2f});  // below 1: sanitised
    CHECK(ctx.textScaleSettings().maxScale == 1.0f);
}

TEST_CASE("a text scale change relayouts once, fires systemSettingsChanged once and does not animate") {
    wb::Context ctx;
    ctx.setTextScaleSettings({.followSystem = true});
    auto& win = ctx.createWindow({.size{600, 300}});
    struct Counting : wb::Widget {
        int arranges = 0;
        void arrange(wb::Rect r) override {
            ++arranges;
            Widget::arrange(r);
        }
    };
    auto& c = win.root().add<Counting>();
    auto& l = win.root().add<wb::Label>("hi");
    ctx.update(0);
    const float base = l.style().fontSize;
    int fired = 0;
    auto conn = ctx.systemSettingsChanged.connect([&] { ++fired; });
    const auto epoch = win.layoutEpoch();
    const int before = c.arranges;
    ctx.setSystemTextScale(1.3f);
    CHECK(fired == 1);
    CHECK(win.layoutEpoch() != epoch);
    CHECK(l.style().fontSize == Approx(base * 1.3f));  // already snapped
    ctx.update(0);
    CHECK(c.arranges == before + 1);
    CHECK(l.style().fontSize == Approx(base * 1.3f));
    ctx.update(0);
    CHECK(c.arranges == before + 1);
    CHECK_FALSE(ctx.timeUntilNextTimer().has_value());
    ctx.setSystemTextScale(1.3f);  // equal: silent
    CHECK(fired == 1);
    ctx.update(0);
    CHECK(c.arranges == before + 1);
    ctx.setSystemTextScale(1.0f);
    CHECK(fired == 2);
}

TEST_CASE("platform textScaleDefaults apply until the app sets its own") {
    {
        TextScalePlatform plat;
        plat.defaults = wb::TextScaleSettings{.followSystem = true, .maxScale = 2.0f};
        wb::Context ctx;
        ctx.setPlatform(&plat);
        CHECK(ctx.textScaleSettings().followSystem);
        CHECK(ctx.textScaleSettings().maxScale == 2.0f);
        ctx.setSystemTextScale(2.5f);
        CHECK(ctx.textScale() == 2.0f);
        ctx.setPlatform(nullptr);
    }
    {  // the app's own choice wins, even when it equals the default
        TextScalePlatform plat;
        plat.defaults = wb::TextScaleSettings{.followSystem = true};
        wb::Context ctx;
        ctx.setTextScaleSettings({});
        ctx.setPlatform(&plat);
        CHECK_FALSE(ctx.textScaleSettings().followSystem);
        ctx.setPlatform(nullptr);
    }
    {  // a platform without defaults keeps the settings
        TextScalePlatform plat;
        wb::Context ctx;
        ctx.setPlatform(&plat);
        CHECK(ctx.textScaleSettings() == wb::TextScaleSettings{});
        ctx.setPlatform(nullptr);
    }
}

TEST_CASE("a TextEdit's spans and gutter scale with its text") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& te = win.root().add<wb::TextEdit>();
    te.setText("alpha\nbeta\ngamma");
    te.setLineNumbers(true);
    ctx.update(0);
    const wb::Size one = te.measure({400, 300});
    const float fs = te.style().fontSize;
    ctx.setTextScaleSettings({.followSystem = true});
    ctx.setSystemTextScale(2);
    ctx.update(0);
    CHECK(te.style().fontSize == Approx(fs * 2));
    const wb::Size two = te.measure({400, 300});
    CHECK(two.h > one.h * 1.5f);
}

TEST_CASE("ItemView row height follows the text scale") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& list = win.root().add<wb::ListView>();
    ctx.update(0);
    const float h1 = list.rowHeight();
    ctx.setTextScaleSettings({.followSystem = true});
    ctx.setSystemTextScale(2);
    ctx.update(0);
    CHECK(list.rowHeight() > h1 * 1.4f);
}

namespace {

// Paints one widget alone in a 400 x 120 window, at text scale 2, in a box laid out by `fix`,
// and checks that every glyph quad lies inside the widget's bounds.
void checkNoOverflow(const char* name, const std::function<wb::Widget&(wb::Widget& root)>& make) {
    wb::Context ctx;
    ctx.setTextScaleSettings({.followSystem = true});
    ctx.setSystemTextScale(2);
    auto& win = ctx.createWindow({.size{400, 120}});
    auto& col = win.root().add<wb::Column>();
    col.layout().crossAlign = wb::Align::Start;
    wb::Widget& w = make(col);
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    const float k = win.dpiScale() * ctx.userScale();
    const wb::Rect b = w.bounds();
    INFO(std::string(name), " bounds ", b.x, " ", b.y, " ", b.w, " x ", b.h);
    REQUIRE(b.w > 0);
    REQUIRE(b.h > 0);
    std::size_t quads = 0;
    for (const wb::DrawCmd& cmd : dl.commands) {
        if (cmd.effect != wb::Effect::Textured && cmd.effect != wb::Effect::SdfText) continue;
        // Contained: the command's clip (the widget's own, in pixels) lies within the bounds, or
        // every quad does.
        const wb::Rect& cl = cmd.clip;
        const bool clipped = cl.x >= b.x * k - 0.5f && cl.y >= b.y * k - 0.5f &&
                             cl.x + cl.w <= (b.x + b.w) * k + 0.5f && cl.y + cl.h <= (b.y + b.h) * k + 0.5f;
        for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i) {
            const wb::Vec2 v = dl.vertices[dl.indices[i]].pos;
            ++quads;
            if (clipped) continue;
            CHECK(v.x >= b.x * k - 0.5f);
            CHECK(v.x <= (b.x + b.w) * k + 0.5f);
            CHECK(v.y >= b.y * k - 0.5f);
            CHECK(v.y <= (b.y + b.h) * k + 0.5f);
        }
    }
    CHECK(quads > 0);
}

}  // namespace

TEST_CASE("at text scale 2 no built-in fixed-size widget paints glyphs outside its bounds") {
    const wb::Size fixed{80, 60};
    checkNoOverflow("Button", [&](wb::Widget& root) -> wb::Widget& {
        auto& b = root.add<wb::Button>("A long button caption");
        b.layout().preferred = fixed;
        b.layout().crossAlign = wb::Align::Start;
        return b;
    });
    checkNoOverflow("TabBar", [&](wb::Widget& root) -> wb::Widget& {
        auto& t = root.add<wb::TabBar>();
        t.addTab({.text = "A rather long tab title"});
        t.layout().preferred = wb::Size{90, 60};
        t.layout().crossAlign = wb::Align::Start;
        return t;
    });
    checkNoOverflow("ComboBox", [&](wb::Widget& root) -> wb::Widget& {
        auto& c = root.add<wb::ComboBox>();
        c.setItems({"A long combo box entry"});
        c.setCurrentIndex(0);
        c.layout().preferred = fixed;
        c.layout().crossAlign = wb::Align::Start;
        return c;
    });
    checkNoOverflow("NumberField", [&](wb::Widget& root) -> wb::Widget& {
        auto& n = root.add<wb::NumberField>(123456.789);
        n.layout().preferred = fixed;
        n.layout().crossAlign = wb::Align::Start;
        return n;
    });
    checkNoOverflow("Checkbox", [&](wb::Widget& root) -> wb::Widget& {
        auto& c = root.add<wb::Checkbox>("A long checkbox caption");
        c.layout().preferred = fixed;
        c.layout().crossAlign = wb::Align::Start;
        return c;
    });
    checkNoOverflow("Label (default, clips)", [&](wb::Widget& root) -> wb::Widget& {
        auto& l = root.add<wb::Label>("A long label that cannot wrap");
        l.layout().preferred = fixed;
        l.layout().crossAlign = wb::Align::Start;
        return l;
    });
    checkNoOverflow("Label (elided)", [&](wb::Widget& root) -> wb::Widget& {
        // A Label overflows (and clips) by default; setElide is its fixed-box rule.
        auto& l = root.add<wb::Label>("A long label that cannot wrap");
        l.setElide(true);
        l.layout().preferred = fixed;
        l.layout().crossAlign = wb::Align::Start;
        return l;
    });
}
