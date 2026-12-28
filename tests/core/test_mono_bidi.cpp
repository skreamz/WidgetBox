// Right-to-left text in cells (MonoTestFont), in the defaults of FontProvider and in Label.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bidi_support.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

using wb::TextDirection;
using wb::TextOptions;
using wb::test::bidiText;
using wb::test::checkStops;
using wb::test::shownLines;
using wb::test::shownOrder;

namespace {

constexpr float kCell = 6;  // MonoTestFont at size 10

std::string shown(wb::FontProvider& f, std::string_view s, const TextOptions& o = {}) {
    const std::string text = bidiText(s);
    return shownOrder(text, f.caretStopsFor(text, {"F"}, 10, 1, o));
}

std::vector<std::string> lines(wb::FontProvider& f, std::string_view s, const TextOptions& o) {
    const std::string text = bidiText(s);
    return shownLines(text, f.shapeFor(text, {"F"}, 10, 1, o));
}

using Lines = std::vector<std::string>;

// A provider as one written before right-to-left text: the four calls, and stops of a byte and an x.
struct PlainProvider : wb::FontProvider {
    wb::FontMetrics metrics(std::string_view, float size, float) override { return {0.8f * size, 0.2f * size, 1.2f * size}; }
    wb::Size measure(std::string_view s, std::string_view, float size, float, const TextOptions&) override {
        return {static_cast<float>(s.size()) * size, 1.2f * size};
    }
    wb::GlyphRun shape(std::string_view s, std::string_view, float size, float, const TextOptions&) override {
        wb::GlyphRun r;
        r.atlas = wb::TextureId{1};
        for (std::size_t i = 0; i < s.size(); ++i) {
            r.dst.push_back({static_cast<float>(i) * size, 0, size, size});
            r.uv.push_back({0, 0, 1, 1});
            r.clusters.push_back(static_cast<std::uint32_t>(i));
        }
        r.size = {static_cast<float>(s.size()) * size, 1.2f * size};
        r.lineCount = 1;
        return r;
    }
    std::vector<wb::CaretStop> caretStops(std::string_view s, std::string_view, float size, float) override {
        std::vector<wb::CaretStop> out;
        for (std::size_t i = 0; i <= s.size(); ++i)
            out.push_back({static_cast<std::uint32_t>(i), static_cast<float>(i) * size});
        return out;
    }
};

// Notes the options of every layout.
struct NotingFont : wb::MonoTestFont {
    std::vector<TextOptions>* seen = nullptr;
    wb::GlyphRun shapeRunsFor(std::span<const wb::TextRun> runs, float scale, const TextOptions& o) override {
        if (seen) seen->push_back(o);
        return MonoTestFont::shapeRunsFor(runs, scale, o);
    }
    wb::GlyphRun shape(std::string_view s, std::string_view family, float size, float scale,
                       const TextOptions& o) override {
        if (seen) seen->push_back(o);
        return MonoTestFont::shape(s, family, size, scale, o);
    }
};

}  // namespace

TEST_CASE("bidi cells: a line is in reading order") {
    wb::MonoTestFont f;
    CHECK(shown(f, "car means CAR.") == "car means RAC.");
    CHECK(shown(f, "CAR MEANS car") == "car SNAEM RAC");
    CHECK(shown(f, "SHALOM 12") == "12 MOLAHS");
    CHECK(shown(f, "A (bc) D") == "D )bc( A");
    CHECK(shown(f, "AB  ") == "  BA");
    CHECK(shown(f, "abc", {.direction = TextDirection::RightToLeft}) == "abc");
    CHECK(shown(f, "abc.", {.direction = TextDirection::RightToLeft}) == ".abc");
    CHECK(shown(f, "AB.", {.direction = TextDirection::LeftToRight}) == "BA.");
    CHECK(shown(f, "abc", {.direction = TextDirection::RightToLeft, .singleRun = true}) == "cba");
    CHECK(shown(f, "ABC", {.direction = TextDirection::LeftToRight, .singleRun = true}) == "ABC");
    CHECK(shown(f, "ABC", {.singleRun = true}) == "ABC");
}

TEST_CASE("bidi cells: stops have both sides of a direction change") {
    wb::MonoTestFont f;
    const std::string text = bidiText("abCD ef");  // shown abDC ef
    const auto s = f.caretStops(text, "F", 10, 1);
    REQUIRE(s.size() == 8);
    CHECK(s[2].before == doctest::Approx(2 * kCell));  // after b
    CHECK(s[2].x == doctest::Approx(4 * kCell));       // at the right of C
    CHECK(s[2].rtl);
    CHECK(s[4].before == doctest::Approx(2 * kCell));  // the left of D
    CHECK(s[4].x == doctest::Approx(4 * kCell));       // the left of the space
    CHECK_FALSE(s[4].rtl);
    // One that ends right to left: both at the left of its last letter.
    const auto r = f.caretStops(bidiText("abCD"), "F", 10, 1);
    CHECK(r.back().x == doctest::Approx(2 * kCell));
    CHECK(r.back().before == r.back().x);
    CHECK(r.back().rtl);
    for (const TextOptions& o : {TextOptions{}, TextOptions{.direction = TextDirection::RightToLeft}}) {
        const auto e = f.caretStopsFor("", {"F"}, 10, 1, o);
        REQUIRE(e.size() == 1);
        CHECK(e[0].before == 0);
        CHECK(e[0].rtl == (o.direction == TextDirection::RightToLeft));
    }
}

TEST_CASE("bidi cells: random lines tile, and their quads are where the stops say") {
    wb::MonoTestFont f;
    std::mt19937 rng(11);
    const std::vector<std::string> parts = {"A", "B",  "C", "a",  "b",  " ",  " ",      "1",      "23",
                                            "(", ")", ".", "\t", "\u200F", "\u202E", "\u202C", "\u0627", "\u0661"};
    for (int n = 0; n < 400; ++n) {
        std::string raw;
        for (std::size_t k = rng() % 14; k > 0; --k) raw += parts[rng() % parts.size()];
        const std::string text = bidiText(raw);
        CAPTURE(raw);
        const TextOptions o{.direction = static_cast<TextDirection>(rng() % 3), .singleRun = rng() % 4 == 0};
        const auto s = f.caretStopsFor(text, {"F"}, 10, 1, o);
        checkStops(text, s, o);
        const wb::GlyphRun run = f.shapeFor(text, {"F"}, 10, 1, o);
        // Blanks at the end of a right-to-left line are left out, unless the text is a single run.
        float left = 0;
        if (!o.singleRun && wb::detail::readingOrder(text, o.direction, false).base == 1) {
            const std::size_t end = text.find_last_not_of(" \t") + 1;
            for (std::size_t i = 0; i + 1 < s.size(); ++i)
                if (s[i].byte >= end) left += std::fabs(s[i].x - s[i + 1].before);
        }
        for (std::size_t g = 0; g < run.dst.size(); ++g)
            for (std::size_t i = 0; i + 1 < s.size(); ++i)
                if (s[i].byte == run.clusters[g])
                    CHECK(run.dst[g].x + left == doctest::Approx(std::min(s[i].x, s[i + 1].before)));
    }
}

TEST_CASE("bidi cells: each wrapped line is ordered alone") {
    wb::MonoTestFont f;
    CHECK(lines(f, "ab CD EF gh", {.maxWidth = 5 * kCell, .wrap = true}) == Lines{"abDC", "FEgh"});
    CHECK(lines(f, "AB cd ef GH", {.maxWidth = 5 * kCell, .wrap = true}) == Lines{"cdBA", "HGef"});
    CHECK(lines(f, "AB c\nab C", {}) == Lines{"cBA", "abC"});  // each paragraph finds its direction
}

TEST_CASE("bidi cells: a tab goes leftwards from the right edge") {
    wb::MonoTestFont f;
    const std::string text = bidiText("A\tB");
    const auto s = f.caretStops(text, "F", 10, 1);
    REQUIRE(s.size() == 4);
    const float right = s[0].x;
    CHECK(right == doctest::Approx(5 * kCell));  // A and the tab fill four cells
    CHECK(right - s[2].x == doctest::Approx(4 * kCell));
    CHECK(lines(f, "ab CD\tE", {.maxWidth = 3 * kCell, .wrap = true}) == Lines{"ab", "DC", "E"});
}

TEST_CASE("bidi cells: the ellipsis ends the paragraph's side of the line") {
    wb::MonoTestFont f;
    wb::FontProvider& p = f;
    const auto check = [&](std::string_view s, const TextOptions& o, std::string_view last, float dotCell) {
        const bool atLeft = dotCell == 0;
        CAPTURE(s);
        const std::string text = bidiText(s);
        const wb::GlyphRun run = p.shapeFor(text, {"F"}, 10, 1, o);
        CHECK(run.elided);
        CHECK(run.size == p.measureFor(text, {"F"}, 10, 1, o));
        const std::string line = shownLines(text, run).back();  // the ellipsis shows as the letter dropped
        REQUIRE(line.size() > 1);
        CHECK((atLeft ? line.substr(1) : line.substr(0, line.size() - 1)) == last);
        const float y = static_cast<float>(run.lineCount - 1) * 12;
        std::uint32_t most = 0;
        float at = 0;
        for (std::size_t i = 0; i < run.dst.size(); ++i)
            if (run.dst[i].y == doctest::Approx(y) && run.clusters[i] >= most) {
                most = run.clusters[i];
                at = run.dst[i].x;
            }
        CHECK(at == doctest::Approx(dotCell * kCell));
    };
    const TextOptions elide{.maxWidth = 5 * kCell, .elide = true};
    check("ABCDEFG", elide, "DCBA", 0);
    check("ABcdefgh", elide, "cdBA", 0);  // the last letter shown is Latin
    check("abCDEFG", elide, "abDC", 4);
    // maxLines through the default of FontProvider: the last line begins with a Latin word, and still
    // belongs to a right-to-left paragraph.
    check("ABCDE fg HIJKL MN", {.maxWidth = 5 * kCell, .wrap = true, .maxLines = 2}, "Hfg", 0);
    check("abcde FG hijkl mn", {.maxWidth = 5 * kCell, .wrap = true, .maxLines = 2}, "GFh", 4);
}

TEST_CASE("direction marks take no room but keep a stop") {
    wb::MonoTestFont f;
    const std::string text = "a\u200F.";
    const auto s = f.caretStops(text, "F", 10, 1);
    REQUIRE(s.size() == 4);
    CHECK(s.back().x == doctest::Approx(2 * kCell));
    CHECK(f.shape(text, "F", 10, 1, {}).dst.size() == 2);
}

TEST_CASE("an old provider still works") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    ctx.setFontProvider(std::make_unique<PlainProvider>());
    PlainProvider p;
    CHECK(std::isnan(p.caretStops("ab", "F", 10, 1)[1].before));
    auto& win = ctx.createWindow({.size = {900, 400}});
    auto& col = win.root().add<wb::Column>();
    auto& label = col.add<wb::Label>("Hello");
    label.setTextDirection(TextDirection::RightToLeft);
    auto& rich = col.add<wb::Label>("");
    wb::RichText t;
    t.items.push_back(wb::RichSpan{.text = "ab "});
    t.items.push_back(wb::RichSpan{.text = "cd"});
    rich.setRichText(t);
    auto& field = col.add<wb::TextField>("Hello");
    auto& edit = col.add<wb::TextEdit>("Hello\nworld");
    ctx.update(0);
    ctx.render();
    const float size = label.style().fontSize;
    CHECK(label.measure({900, 400}).w == doctest::Approx(5 * size));
    CHECK(rich.measure({900, 400}).w == doctest::Approx(5 * size));
    field.focus();
    field.setSelection(2, 2);
    CHECK(field.textInputArea()->cursorX == doctest::Approx(2 * field.style().fontSize));
    const auto at = edit.rectAt({1, 3});
    REQUIRE(at);
    CHECK(at->x == doctest::Approx(edit.bounds().x + edit.style().padding.left + 3 * edit.style().fontSize));
}

TEST_CASE("Label: the text direction") {
    wb::Context ctx;
    auto owned = std::make_unique<NotingFont>();
    std::vector<TextOptions> seen;
    owned->seen = &seen;
    ctx.setFontProvider(std::move(owned));
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& label = win.root().add<wb::Canvas>().add<wb::Label>(bidiText("AB."));
    CHECK(label.textDirection() == TextDirection::Auto);
    ctx.update(0);
    // Laid out again, in the new direction, for its size and for painting.
    seen.clear();
    label.setTextDirection(TextDirection::LeftToRight);
    CHECK(label.textDirection() == TextDirection::LeftToRight);
    ctx.update(0);
    REQUIRE(!seen.empty());
    CHECK(seen.back().direction == TextDirection::LeftToRight);
    seen.clear();
    ctx.paintWindow(win);
    REQUIRE(!seen.empty());
    CHECK(seen.back().direction == TextDirection::LeftToRight);
    // Rich text gets the direction too, and is laid out again when it changes.
    wb::RichText t;
    t.items.push_back(wb::RichSpan{.text = "ab"});
    seen.clear();
    label.setRichText(t);
    ctx.update(0);
    REQUIRE(!seen.empty());
    CHECK(seen.front().direction == TextDirection::LeftToRight);
    seen.clear();
    label.setTextDirection(TextDirection::RightToLeft);
    ctx.update(0);
    REQUIRE(!seen.empty());
    CHECK(seen.front().direction == TextDirection::RightToLeft);
}

TEST_CASE("the text cache keys on the direction and the single run") {
    wb::MonoTestFont f;
    wb::TextCache c;
    const std::string text = bidiText("AB.");
    const TextOptions all[] = {{},
                               {.direction = TextDirection::LeftToRight},
                               {.direction = TextDirection::RightToLeft},
                               {.singleRun = true},
                               {.direction = TextDirection::RightToLeft, .singleRun = true}};
    for (int round = 0; round < 2; ++round)
        for (const TextOptions& o : all) {
            const auto run = c.shape(f, text, wb::FontKey{"F"}, 10, 1, o);
            CHECK(run->clusters == f.shape(text, "F", 10, 1, o).clusters);
        }
    CHECK(c.misses() == 5);
    CHECK(c.hits() == 5);
}
