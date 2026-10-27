#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>
#include <string>
#include <string_view>

#include "text_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/theme.hpp"

namespace {

void pressKey(wb::Context& ctx, wb::Window& win, wb::Key k) {
    ctx.queueEvent(win.id(), wb::KeyEvent{k, true});
    ctx.update(0);
}

}  // namespace

TEST_CASE("the caret never stops inside a cluster with real shaping") {
    wb::Context ctx;
    wb::text::install(ctx);
    auto& win = ctx.createWindow({.size{600, 400}});
    // A decomposed e + U+0301 (3 bytes), x, then man ZWJ woman ZWJ girl (one cluster, 18 bytes).
    auto& te = win.root().add<wb::TextEdit>(
        "e\xCC\x81x\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7");
    ctx.update(0);
    te.focus();
    te.setSelection({{0, 0}, {0, 0}});
    pressKey(ctx, win, wb::Key::Right);
    CHECK(te.caret() == wb::TextPosition{0, 3});
    pressKey(ctx, win, wb::Key::Right);
    CHECK(te.caret() == wb::TextPosition{0, 4});
    pressKey(ctx, win, wb::Key::Right);
    CHECK(te.caret() == wb::TextPosition{0, 22});
    pressKey(ctx, win, wb::Key::Left);
    CHECK(te.caret() == wb::TextPosition{0, 4});
    pressKey(ctx, win, wb::Key::Left);
    CHECK(te.caret() == wb::TextPosition{0, 3});
    pressKey(ctx, win, wb::Key::Left);
    CHECK(te.caret() == wb::TextPosition{0, 0});
    // A click inside the cluster lands on one of its edges.
    CHECK(te.positionAt({te.bounds().x + 8 + 1, te.bounds().y + 10}).column % 3 == 0);
}

TEST_CASE("Left and Right move logically through a right-to-left run") {
    wb::Context ctx;
    auto& fs = wb::text::install(ctx);
    fs.addFont("Inter", wb::test::hebrewFont());
    auto& win = ctx.createWindow({.size{600, 400}});
    const std::string_view shalom = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";
    auto& te = win.root().add<wb::TextEdit>(shalom);
    ctx.update(0);
    te.focus();
    te.setSelection({{0, 0}, {0, 0}});
    const auto stops = fs.caretStops(shalom, "Inter", te.style().fontSize, 1);
    REQUIRE(stops.size() == 5);
    REQUIRE(stops.front().x > stops.back().x);  // right to left
    const float originX = te.bounds().x + te.style().padding.left;
    for (std::size_t i = 0; i < stops.size(); ++i) {
        CHECK(te.caret() == wb::TextPosition{0, stops[i].byte});
        const auto r = te.rectAt(te.caret());
        REQUIRE(r);
        // The cluster's box after the caret: in a right-to-left run the caret is its right edge.
        const float caretX = i + 1 < stops.size() ? r->x + r->w : r->x;
        CHECK(caretX == doctest::Approx(originX + stops[i].x).epsilon(1e-4));
        pressKey(ctx, win, wb::Key::Right);
    }
    CHECK(te.caret() == wb::TextPosition{0, 8});
    pressKey(ctx, win, wb::Key::Left);
    CHECK(te.caret() == wb::TextPosition{0, 6});
}

TEST_CASE("a chunk boundary never splits a cluster with real shaping") {
    wb::Context ctx;
    wb::text::install(ctx);
    auto& win = ctx.createWindow({.size{600, 400}});
    // 2047 a's, then e + U+0301 across the 2048-byte chunk limit, then z.
    std::string text(2047, 'a');
    text += "e\xCC\x81z";
    auto& te = win.root().add<wb::TextEdit>(text);
    ctx.update(0);
    te.focus();
    te.setSelection({{0, 2047}, {0, 2047}});
    pressKey(ctx, win, wb::Key::Right);
    CHECK(te.caret() == wb::TextPosition{0, 2050});
    pressKey(ctx, win, wb::Key::Left);
    CHECK(te.caret() == wb::TextPosition{0, 2047});
}

TEST_CASE("Backspace removes a whole cluster with real shaping") {
    wb::Context ctx;
    wb::text::install(ctx);
    auto& win = ctx.createWindow({.size{600, 400}});
    // A decomposed e + U+0301 (3 bytes): one cluster.
    auto& te = win.root().add<wb::TextEdit>("e\xCC\x81");
    ctx.update(0);
    te.focus();
    te.setSelection({{0, 3}, {0, 3}});
    pressKey(ctx, win, wb::Key::Backspace);
    CHECK(te.text().empty());
    CHECK(te.caret() == wb::TextPosition{0, 0});
}

TEST_CASE("wrapping never splits a cluster with real shaping") {
    wb::Context ctx;
    wb::text::install(ctx);
    // A one-unit text box: every cluster on a row of its own.
    auto& win = ctx.createWindow({.size{17, 400}});
    // Two decomposed e + U+0301, x, then man ZWJ woman ZWJ girl (one cluster, bytes 7-25).
    auto& te = win.root().add<wb::TextEdit>(
        "e\xCC\x81" "e\xCC\x81" "x\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7");
    te.setWrapMode(wb::WrapMode::Viewport);
    te.setHeightInLines(1, 0);
    ctx.update(0);
    const float lh = te.lineHeight();
    const float pad = te.style().padding.top + te.style().padding.bottom;
    CHECK(std::lround((te.measure({1e6f, 1e9f}).h - pad) / lh) == 4);
    const float x = te.bounds().x + te.style().padding.left;
    const float y0 = te.bounds().y + te.style().padding.top;
    const std::size_t starts[] = {0, 3, 6, 7};
    for (std::size_t r = 0; r < 4; ++r) {
        CAPTURE(r);
        CHECK(te.positionAt({x, y0 + (static_cast<float>(r) + 0.5f) * lh}).column == starts[r]);
    }
}

namespace {

// A TextEdit over real fonts whose span class "bold" is drawn in Inter SemiBold.
struct SpanFonts {
    wb::Context ctx;
    wb::text::FontSystem& fs = wb::text::install(ctx);
    std::shared_ptr<wb::Theme> theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::Window& win = ctx.createWindow({.size{600, 400}});
    wb::TextEdit* te = nullptr;
    explicit SpanFonts(std::string_view text) {
        theme->rule({"TextSpan", "bold"}, {.fontFamily = std::string("Inter SemiBold")});
        ctx.setTheme(theme);
        te = &win.root().add<wb::TextEdit>(text);
        ctx.update(0);
    }
};

// The left edge (physical px, scale 1) of each glyph quad drawn from the font system's pages.
std::vector<float> glyphLefts(const wb::DrawList& dl, const wb::text::FontSystem& fs) {
    std::vector<float> out;
    for (const auto& c : dl.commands) {
        if (std::find(fs.pages().begin(), fs.pages().end(), c.texture) == fs.pages().end()) continue;
        for (std::uint32_t i = c.indexOffset; i + 5 < c.indexOffset + c.indexCount; i += 6) {
            float x = HUGE_VALF;
            for (std::uint32_t k = 0; k < 6; ++k) x = std::min(x, dl.vertices[dl.indices[i + k]].pos.x);
            out.push_back(x);
        }
    }
    return out;
}

}  // namespace

TEST_CASE("a span family edge inside a cluster keeps the cluster whole with real shaping") {
    // e + U+0301 (3 bytes), then x; the family span ends inside the cluster.
    SpanFonts f("e\xCC\x81x");
    const wb::TextSpan sp[] = {{0, 1, f.te->spanClass("bold")}};
    f.te->setLineSpans(f.te->spanLayer("s"), 0, sp);
    f.ctx.update(0);
    f.te->focus();
    f.te->setSelection({{0, 0}, {0, 0}});
    pressKey(f.ctx, f.win, wb::Key::Right);
    CHECK(f.te->caret() == wb::TextPosition{0, 3});
    pressKey(f.ctx, f.win, wb::Key::Right);
    CHECK(f.te->caret() == wb::TextPosition{0, 4});
    pressKey(f.ctx, f.win, wb::Key::Left);
    pressKey(f.ctx, f.win, wb::Key::Left);
    CHECK(f.te->caret() == wb::TextPosition{0, 0});
}

TEST_CASE("glyphs in a span's family sit on that family's caret stops with real shaping") {
    SpanFonts f("mmmm mmmm mmmm");
    const float size = f.te->style().fontSize;
    const auto plainStops = f.fs.caretStops("mmmm ", "Inter", size, 1);
    const auto boldStops = f.fs.caretStops("mmmm", "Inter SemiBold", size, 1);
    const auto plainWord = f.fs.caretStops("mmmm", "Inter", size, 1);
    REQUIRE(boldStops.back().x != doctest::Approx(plainWord.back().x));  // the families differ
    const wb::TextSpan sp[] = {{5, 9, f.te->spanClass("bold")}};
    f.te->setLineSpans(f.te->spanLayer("s"), 0, sp);
    f.ctx.update(0);
    const auto r5 = f.te->rectAt({0, 5}), r9 = f.te->rectAt({0, 9});
    REQUIRE(r5);
    REQUIRE(r9);
    // The caret stops: the bold chunk is as wide as Inter SemiBold measures it.
    const float originX = f.te->bounds().x + f.te->style().padding.left;
    CHECK(r5->x == doctest::Approx(originX + plainStops.back().x).epsilon(1e-4));
    CHECK(r9->x - r5->x == doctest::Approx(boldStops.back().x).epsilon(1e-4));
    for (std::size_t k = 0; k + 1 < boldStops.size(); ++k) {
        const auto r = f.te->rectAt({0, 5 + k});
        REQUIRE(r);
        CHECK(r->x == doctest::Approx(r5->x + boldStops[k].x).epsilon(1e-4));
    }
    // The painted glyphs: the bold ones where Inter SemiBold shapes them from the chunk's x.
    const auto lefts = glyphLefts(f.ctx.paintWindow(f.win), f.fs);
    const wb::GlyphRun bold = f.fs.shape("mmmm", "Inter SemiBold", size, 1, {});
    const wb::GlyphRun tail = f.fs.shape(" mmmm", "Inter", size, 1, {});
    REQUIRE(lefts.size() == 4 + bold.dst.size() + tail.dst.size());
    for (std::size_t k = 0; k < bold.dst.size(); ++k)
        CHECK(lefts[4 + k] == doctest::Approx(std::round(r5->x) + std::round(bold.dst[k].x)).epsilon(1e-4));
    for (std::size_t k = 0; k < tail.dst.size(); ++k)
        CHECK(lefts[4 + bold.dst.size() + k] ==
              doctest::Approx(std::round(r9->x) + std::round(tail.dst[k].x)).epsilon(1e-4));
}
