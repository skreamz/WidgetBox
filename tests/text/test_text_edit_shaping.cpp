#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <string_view>

#include "text_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text.hpp"
#include "widgetbox/text_edit.hpp"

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
