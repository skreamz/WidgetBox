#include <cstddef>
#include <string>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// Measures and draws text the ways a chart does: one line, wrapped and aligned, elided, decorated.
struct TextDrawing : wb::Widget {
    wb::Style shadowed;
    float measured = 0;
    wb::Size measure(wb::Size) override { return {300, 200}; }
    void paint(wb::Painter& p) override {
        const wb::Rect box{10, 10, 90, 80};
        measured += measureText("total visits this week").w;
        drawText(p, "total visits this week", box);
        drawText(p, "total visits this week", box, {.align = wb::Align::Center, .options = {.wrap = true}});
        drawText(p, "total visits this week", box, {.style = &shadowed, .align = wb::Align::End, .options = {.wrap = true}});
        drawText(p, "total visits this week", box, {.options = {.elide = true}});
        drawTextAt(p, "12k\n13k", {200, 100}, {.fontSize = 22.f, .fontWeight = 700, .align = wb::Align::End});
    }
};

}  // namespace

TEST_CASE("text drawn by a widget allocates nothing once warm") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& w = win.root().add<TextDrawing>();
    w.shadowed.fontSize = 13;
    w.shadowed.foreground = {255, 255, 255, 255};
    w.shadowed.textShadow = wb::TextShadow{{1, 2}, 0, {0, 0, 0, 255}};
    for (int i = 0; i < 3; ++i) {
        ctx.update(1.0 / 60);
        ctx.paintWindow(win);
    }
    const std::size_t before = wb::test::allocations();
    std::size_t vertices = 0;
    for (int i = 0; i < 50; ++i) {
        ctx.update(1.0 / 60);
        vertices += ctx.paintWindow(win).vertices.size();
    }
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(vertices > 50 * 100);
    CHECK(w.measured > 0);
}

TEST_CASE("text too wide for its box allocates nothing once warm, in either layout direction") {
    // A long line of each script, and a short one.
    const std::string text = "abcdefghijklmnop\nqr\n\xD7\x90\xD7\x91\xD7\x92\xD7\x93\xD7\x94\xD7\x95\xD7\x96\xD7\x97";
    for (const auto d : {wb::LayoutDirection::LeftToRight, wb::LayoutDirection::RightToLeft}) {
        CAPTURE(static_cast<int>(d));
        wb::Context ctx;
        ctx.setLayoutDirection(d);
        auto& win = ctx.createWindow({.size{40, 300}});
        auto& col = win.root().add<wb::Column>();
        col.add<wb::Label>(text);
        col.add<wb::Label>(text).setTextAlign(wb::Align::Center);
        col.add<wb::Label>(text.substr(0, 16));  // one line
        col.add<wb::Label>(text.substr(20));
        col.add<wb::Label>("").setRichText(wb::RichText::parse("[u]" + text + "[/u]"));
        col.add<wb::Button>("Go");
        col.add<wb::Checkbox>("x", true);
        for (int i = 0; i < 3; ++i) {
            ctx.update(1.0 / 60);
            ctx.paintWindow(win);
        }
        const std::size_t before = wb::test::allocations();
        std::size_t vertices = 0;
        for (int i = 0; i < 20; ++i) {
            ctx.update(1.0 / 60);
            vertices += ctx.paintWindow(win).vertices.size();
        }
        CHECK(wb::test::allocations() - before == 0);
        CHECK(vertices > 20 * 100);
    }
}

TEST_CASE("a text found in the cache allocates nothing, also right after one that was not") {
    wb::MonoTestFont font;
    wb::TextCache cache;
    const std::string text(300, 'x'), family(40, 'f');
    float measured = cache.measure(font, text, family, 10, 1, {}).w;
    cache.shape(font, text, family, 10, 1, {});
    const std::size_t before = wb::test::allocations();
    measured += cache.measure(font, text, family, 10, 1, {}).w;
    const auto run = cache.shape(font, text, family, 10, 1, {});
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(cache.hits() == 2);
    CHECK(measured == 2 * run->size.w);
}

TEST_CASE("text that shrinks to fit allocates nothing in a steady frame") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    const auto place = [](wb::Widget& w, float y, float width) { w.layout().offsets = wb::Insets{0, y, width, y + 40}; };
    place(canvas.add<wb::Label>("a line of text that is too long").setShrinkToFit(5), 0, 120);
    place(canvas.add<wb::Label>("a wrapped text that is too long for its box, which is small")
              .setWrap(true).setMaxLines(2).setShrinkToFit(5), 50, 120);
    wb::RichText rich = wb::RichText::parse("rich <b>text</b> that is too long as well");
    rich.items.push_back(wb::InlinePrompt{*wb::Shortcut::parse("Ctrl+S")});
    place(canvas.add<wb::Label>("").setRichText(rich).setShrinkToFit(5), 100, 120);
    auto& button = canvas.add<wb::Button>("a button whose text is too long").setShrinkToFit(5);
    place(button, 150, 120);
    const auto frame = [&] {
        ctx.update(1.0 / 60);
        ctx.paintWindow(win);
    };
    for (int i = 0; i < 4; ++i) frame();
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 50; ++i) {
        // Painting again is enough to ask for the sizes.
        button.invalidatePaint();
        frame();
    }
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
}
