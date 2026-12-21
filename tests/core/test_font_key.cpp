// FontKey and the FontProvider *For calls: a provider written before them still works.
#include <doctest/doctest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// A provider that overrides only the four family-only calls, as one written before FontKey, and
// records the families it was asked for.
struct OldProvider : wb::FontProvider {
    wb::MonoTestFont mono;
    std::vector<std::string> calls;
    wb::FontMetrics metrics(std::string_view family, float size, float scale) override {
        calls.push_back("metrics " + std::string(family));
        return mono.metrics(family, size, scale);
    }
    wb::Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                     const wb::TextOptions& opts) override {
        calls.push_back("measure " + std::string(family));
        return mono.measure(utf8, family, size, scale, opts);
    }
    wb::GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                       const wb::TextOptions& opts) override {
        calls.push_back("shape " + std::string(family));
        return mono.shape(utf8, family, size, scale, opts);
    }
    std::vector<wb::CaretStop> caretStops(std::string_view utf8, std::string_view family, float size,
                                          float scale) override {
        calls.push_back("caretStops " + std::string(family));
        return mono.caretStops(utf8, family, size, scale);
    }
};

}  // namespace

TEST_CASE("a provider with only the family-only calls answers the FontKey calls, ignoring weight and slant") {
    OldProvider p;
    wb::FontProvider& f = p;
    const wb::FontKey bold{"Fam", 700, true};
    CHECK(f.metricsFor(bold, 10, 1).lineHeight == doctest::Approx(12));
    CHECK(f.measureFor("abc", bold, 10, 1, {}) == p.mono.measure("abc", "Fam", 10, 1, {}));
    CHECK(f.shapeFor("abc", bold, 10, 1, {}).dst.size() == 3);
    CHECK(f.caretStopsFor("abc", bold, 10, 1, {}).size() == 4);
    CHECK(p.calls == std::vector<std::string>{"metrics Fam", "measure Fam", "shape Fam", "caretStops Fam"});
}

TEST_CASE("FontKey defaults and equality") {
    const wb::FontKey k{"Inter"};
    CHECK(k.weight == 400);
    CHECK_FALSE(k.italic);
    CHECK(k == wb::FontKey{"Inter", 400, false});
    CHECK(k != wb::FontKey{"Inter", 700});
    CHECK(k != wb::FontKey{"Inter", 400, true});
}

TEST_CASE("the text cache keys on the weight and the slant") {
    OldProvider p;
    wb::TextCache c;
    c.shape(p, "abc", wb::FontKey{"F"}, 10, 1, {});
    c.shape(p, "abc", wb::FontKey{"F"}, 10, 1, {});
    CHECK(c.misses() == 1);
    c.shape(p, "abc", wb::FontKey{"F", 700}, 10, 1, {});
    c.shape(p, "abc", wb::FontKey{"F", 400, true}, 10, 1, {});
    c.measure(p, "abc", wb::FontKey{"F"}, 10, 1, {});
    c.measure(p, "abc", wb::FontKey{"F", 700}, 10, 1, {});
    CHECK(c.misses() == 5);
    CHECK(c.hits() == 1);
    // The family calls are FontKey{family}: the same entries.
    c.shape(p, "abc", "F", 10, 1, {});
    c.measure(p, "abc", "F", 10, 1, {});
    CHECK(c.hits() == 3);
}

TEST_CASE("widgets reach an old provider through the FontKey calls") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto owned = std::make_unique<OldProvider>();
    OldProvider& p = *owned;
    ctx.setFontProvider(std::move(owned));
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& label = win.root().add<wb::Canvas>().add<wb::Label>("Hello");
    label.setStylePatch(wb::StylePatch{.fontFamily = std::string("Fam"), .fontWeight = 700, .fontItalic = true});
    ctx.update(0);
    ctx.render();
    CHECK(label.bounds().w == doctest::Approx(5 * 0.6f * label.style().fontSize));
    CHECK(std::ranges::find(p.calls, std::string("measure Fam")) != p.calls.end());
    CHECK(std::ranges::find(p.calls, std::string("shape Fam")) != p.calls.end());
}
