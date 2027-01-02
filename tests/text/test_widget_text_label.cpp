// Text drawn by any widget (Widget::drawText) against a Label of the same style over FontSystem: the
// same draw list, vertex for vertex.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "fit_grid.hpp"
#include "text_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using doctest::Approx;

struct Drawing : wb::Widget {
    std::function<void(const Drawing&, wb::Painter&)> draw;
    std::string_view typeName() const override { return "Drawing"; }

protected:
    void paintContent(wb::Painter& p) override {
        if (draw) draw(*this, p);
    }
};

void checkSame(const wb::DrawList& a, const wb::DrawList& b) {
    REQUIRE_FALSE(a.vertices.empty());
    REQUIRE(a.vertices.size() == b.vertices.size());
    bool same = true;
    for (std::size_t i = 0; i < a.vertices.size(); ++i)
        same = same && a.vertices[i].pos == b.vertices[i].pos && a.vertices[i].uv == b.vertices[i].uv &&
               a.vertices[i].color == b.vertices[i].color;
    CHECK(same);
    CHECK(a.indices == b.indices);
    REQUIRE(a.commands.size() == b.commands.size());
    for (std::size_t i = 0; i < a.commands.size(); ++i) {
        CHECK(a.commands[i].texture == b.commands[i].texture);
        CHECK(a.commands[i].effect == b.commands[i].effect);
        CHECK(a.commands[i].clip == b.commands[i].clip);
        CHECK(a.commands[i].indexCount == b.commands[i].indexCount);
    }
}

// A Label and a Drawing with the same bounds, each in a window of its own.
struct Pair {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    wb::Window* a = nullptr;
    wb::Window* b = nullptr;
    wb::Label* label = nullptr;
    Drawing* drawing = nullptr;
    wb::Rect box{20, 10, 200, 90};

    explicit Pair(float fontScale = 1, float userScale = 1) {
        ctx.setRenderer(&r);
        wb::text::install(ctx);
        wb::ScalePreset p = wb::presets::desktop();
        p.fontScale = fontScale;
        ctx.setScalePreset(p);
        ctx.setUserScale(userScale);
        a = &ctx.createWindow({.size{600, 300}});
        b = &ctx.createWindow({.size{600, 300}});
        label = &a->root().add<wb::Canvas>().add<wb::Label>("");
        drawing = &b->root().add<wb::Canvas>().add<Drawing>();
        place(box);
    }
    void place(wb::Rect to) {
        box = to;
        for (wb::Widget* w : {static_cast<wb::Widget*>(label), static_cast<wb::Widget*>(drawing)})
            w->layout().offsets = wb::Insets{to.x, to.y, to.x + to.w, to.y + to.h};
        ctx.update(0);
        REQUIRE(label->bounds() == to);
        REQUIRE(drawing->bounds() == to);
    }
    // Draws `text` both ways, the Label set up by its caller, and compares; returns drawText's box.
    wb::Rect check(const std::string& text, const wb::TextSpec& spec) {
        label->setText(text);
        ctx.update(0);
        wb::Rect out;
        drawing->draw = [&](const Drawing& w, wb::Painter& p) { out = w.drawText(p, text, w.bounds(), spec); };
        const wb::DrawList want = ctx.paintWindow(*a);
        const wb::DrawList got = ctx.paintWindow(*b);
        checkSame(got, want);
        // Measuring agrees with drawing, given the width it was laid out in.
        wb::TextSpec m = spec;
        m.options.maxWidth = box.w;
        const wb::Size size = drawing->measureText(text, m);
        CHECK(size.w == Approx(out.w));
        CHECK(size.h == Approx(out.h));
        return out;
    }
};

const std::string kLong = "The quick brown fox jumps over the lazy dog, twice";

}  // namespace

TEST_CASE("drawText draws what a Label of the same style draws") {
    const wb::Color red{255, 0, 0, 255}, blue{0, 0, 255, 160};
    const std::vector<std::pair<const char*, wb::StylePatch>> styles{
        {"plain", {.fontSize = 20}},
        {"spaced", {.fontSize = 20, .letterSpacing = 3}},
        {"semibold", {.fontSize = 20, .fontWeight = 600}},
        {"italic", {.fontSize = 20, .fontItalic = true}},
        {"tall lines", {.fontSize = 20, .lineHeight = 1.6f}},
        {"outlined", {.fontSize = 20, .textOutline = wb::TextOutline{2, red}}},
        {"shadowed", {.fontSize = 20, .textShadow = wb::TextShadow{{2, 3}, 4, blue}}},
        {"hollow", {.foreground = wb::Color{0, 0, 0, 0}, .fontSize = 20, .textOutline = wb::TextOutline{1, red}}},
    };
    for (const float fontScale : {1.f, 1.5f})
        for (const float userScale : {1.f, 1.5f}) {
            Pair s(fontScale, userScale);
            for (const auto& [name, patch] : styles) {
                CAPTURE(name);
                CAPTURE(fontScale);
                CAPTURE(userScale);
                s.label->setStylePatch(patch);
                s.drawing->setStylePatch(patch);
                // One line in the widget's own style, then through a spec with the label's.
                s.label->setWrap(false).setElide(false).setMaxLines(0);
                for (const wb::Align h : {wb::Align::Start, wb::Align::Center, wb::Align::End}) {
                    s.label->setTextAlign(h);
                    s.check("Agypj 12", {.align = h});
                    s.check("Agypj 12", {.style = &s.label->style(), .align = h});
                    s.check("Two\nlines here", {.align = h});
                }
                s.check(kLong, {.align = wb::Align::End});  // overflows, so both clip
                s.label->setWrap(true);
                for (const wb::Align h : {wb::Align::Start, wb::Align::Center, wb::Align::End}) {
                    s.label->setTextAlign(h);
                    s.check(kLong, {.align = h, .options = {.wrap = true}});
                }
                s.label->setMaxLines(2);
                s.check(kLong, {.align = wb::Align::End, .options = {.wrap = true, .maxLines = 2}});
                s.label->setWrap(false).setMaxLines(0).setElide(true).setTextAlign(wb::Align::Start);
                s.check(kLong, {.options = {.elide = true}});
            }
        }
}

TEST_CASE("a TextSpec's overrides draw as a Label whose style has them") {
    Pair s(1.5f);
    const wb::Color red{255, 0, 0, 255};
    s.drawing->setStylePatch(wb::StylePatch{.fontSize = 14, .lineHeight = 1.2f, .letterSpacing = 1});
    s.label->setStylePatch(wb::StylePatch{.foreground = red, .fontSize = 22, .fontWeight = 700, .lineHeight = 1.8f,
                                          .letterSpacing = 4});
    s.label->setWrap(true);
    const wb::TextOptions o{.wrap = true, .letterSpacing = 4, .lineHeight = 1.8f};
    s.check("Some bold words", {.fontSize = 22.f, .fontWeight = 700, .color = red, .options = o});
}

TEST_CASE("under a pushed scale, drawText shapes sharper glyphs and its box stays in layout units") {
    Pair s;
    s.drawing->setStylePatch(wb::StylePatch{.fontSize = 17});
    wb::Rect box;
    wb::Size measured;
    s.drawing->draw = [&](const Drawing& w, wb::Painter& p) {
        p.pushTransform(wb::Affine2::scaling({2, 2}));
        box = w.drawTextAt(p, "Speed", {10, 20}, {.verticalAlign = wb::Align::Start});
        p.popTransform();
    };
    const wb::DrawList dl = s.ctx.paintWindow(*s.b);
    measured = s.drawing->measureText("Speed");
    CHECK(box.x == 10);
    CHECK(box.y == 20);
    // Glyph metrics round to whole pixels, so the sizes agree to within a pixel of each scale.
    CHECK(std::abs(box.w - measured.w) <= 1.5f);
    CHECK(std::abs(box.h - measured.h) <= 1.5f);
    // The glyphs are those of the size at scale 2, drawn 1:1.
    const wb::GlyphRun at2 = s.ctx.fonts().shapeFor("Speed", {s.drawing->theme().tokens().fontFamily}, 17, 2, {});
    REQUIRE(dl.vertices.size() == at2.dst.size() * 4);
    for (std::size_t i = 0; i < at2.dst.size(); ++i) {
        CHECK(dl.vertices[i * 4].uv.x == Approx(at2.uv[i].x));
        CHECK(dl.vertices[i * 4 + 2].pos.x - dl.vertices[i * 4].pos.x == Approx(at2.dst[i].w * 2));
    }
}

TEST_CASE("a text in its own measured box keeps its side in a layout from the other one, at each scale of a transform") {
    const std::string shalom = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";
    for (const bool hebrew : {false, true})
        for (const float size : {13.f, 14.f, 15.f, 16.f, 20.f}) {
            wb::Context ctx;
            wb::text::FontSystem& fonts = wb::text::install(ctx);
            REQUIRE(fonts.addFallbackFont(wb::test::hebrewFont()) >= 0);
            // A text that reads against the layout, so the two rules put it at different sides.
            ctx.setLayoutDirection(hebrew ? wb::LayoutDirection::LeftToRight : wb::LayoutDirection::RightToLeft);
            auto& win = ctx.createWindow({.size{400, 200}});
            auto& w = win.root().add<wb::Canvas>().add<Drawing>();
            w.layout().offsets = wb::Insets{0, 0, 400, 200};
            w.setStylePatch(wb::StylePatch{.fontSize = size});
            for (const std::string& text : hebrew ? std::vector<std::string>{shalom, shalom + shalom, shalom.substr(0, 2)}
                                                  : std::vector<std::string>{"Hello", "+", "\xC3\x97"})
                for (const float scale : {1.f, 1.03f, 1.1f, 1.17f, 1.4f}) {
                    CAPTURE(text);
                    CAPTURE(size);
                    CAPTURE(scale);
                    w.setRenderTransform({.scale = {scale, scale}, .origin = {0, 0}});
                    wb::Rect box, placed;
                    w.draw = [&](const Drawing& self, wb::Painter& p) {
                        box = {100, 20, self.measureText(text).w, 40};
                        placed = self.drawText(p, text, box);
                    };
                    ctx.update(0);
                    ctx.paintWindow(win);
                    REQUIRE(placed.w > 0);
                    if (hebrew) CHECK(placed.x == Approx(box.x));
                    else CHECK(placed.x + placed.w == Approx(box.x + box.w));
                }
        }
}

TEST_CASE("plain text tells its lines as rich text does") {
    wb::Context ctx;
    wb::text::FontSystem fs{ctx};
    fs.addFont("Inter", wb::test::arabicFont());
    const std::string beh = "\xD8\xA8", yeh = "\xD9\x8A";
    const std::string word = beh + yeh + beh + yeh;
    const float unbounded = std::numeric_limits<float>::infinity();
    for (const std::string& text :
         {std::string("one two  three four  "), std::string("a\n\n b \n"), std::string("\n"),
          word + " " + word + "  " + word, word + " ab " + word + " 12\n" + "ab " + word + "\n\n" + word})
        for (const wb::TextOptions& o :
             {wb::TextOptions{}, wb::TextOptions{.maxWidth = 60, .wrap = true},
              wb::TextOptions{.maxWidth = 60, .wrap = true, .lineHeight = 1.25f},
              wb::TextOptions{.maxWidth = 40, .elide = true}, wb::TextOptions{.maxWidth = 60, .wrap = true, .maxLines = 2},
              wb::TextOptions{.maxWidth = unbounded, .maxLines = 1}})
            for (const float scale : {1.f, 1.5f}) {
                CAPTURE(text);
                CAPTURE(o.maxWidth);
                CAPTURE(o.maxLines);
                CAPTURE(scale);
                const wb::GlyphRun plain = fs.shapeFor(text, {"Inter"}, 16, scale, o);
                const wb::TextRun run{.utf8 = text, .font = {"Inter"}, .size = 16};
                const wb::GlyphRun rich = fs.shapeRunsFor({&run, 1}, scale, o);
                REQUIRE(plain.lines.size() == static_cast<std::size_t>(plain.lineCount));
                REQUIRE(plain.lines.size() == rich.lines.size());
                for (std::size_t l = 0; l < plain.lines.size(); ++l) {
                    CAPTURE(l);
                    CHECK(plain.lines[l].glyphEnd == rich.lines[l].glyphEnd);
                    CHECK(plain.lines[l].width == Approx(rich.lines[l].width));
                    CHECK(plain.lines[l].rightToLeft == rich.lines[l].rightToLeft);
                }
                const auto outlined = fs.shapeVariantFor(text, {"Inter"}, 16, scale, o, {.outline = 2});
                REQUIRE(outlined);
                REQUIRE(outlined->lines.size() == plain.lines.size());
                if (!outlined->lines.empty()) CHECK(outlined->lines.back().glyphEnd == outlined->dst.size());
            }
}

TEST_CASE("the dots of wrapped Arabic stay with their letters") {
    // Beh and yeh, whose dots are glyphs of their own, low in a line as high as Inter's. The words differ in
    // length, so the lines do.
    const std::string beh = "\xD8\xA8", yeh = "\xD9\x8A";
    const std::string text = beh + yeh + beh + yeh + beh + " " + beh + yeh + " " + beh + yeh + beh + yeh + " " + yeh +
                             beh + yeh + " " + beh + yeh + beh + yeh + beh + yeh;
    for (const wb::LayoutDirection d : {wb::LayoutDirection::LeftToRight, wb::LayoutDirection::RightToLeft})
        for (const wb::Align a : {wb::Align::Start, wb::Align::Center, wb::Align::End})
            for (const float lineHeight : {0.f, 0.9f, 1.f, 1.25f})
                for (const bool outline : {false, true}) {
                    CAPTURE(static_cast<int>(d));
                    CAPTURE(static_cast<int>(a));
                    CAPTURE(lineHeight);
                    CAPTURE(outline);
                    Pair p;
                    p.ctx.setLayoutDirection(d);
                    auto& fs = *wb::text::installed(p.ctx);
                    fs.addFont("Inter", wb::test::arabicFont());
                    p.place({20, 10, 90, 280});
                    wb::StylePatch patch{.padding = wb::Insets{}, .fontSize = 30, .lineHeight = lineHeight};
                    // A hollow text is its outline alone, a run of other quads.
                    if (outline) {
                        patch.foreground = wb::Color{0, 0, 0, 0};
                        patch.textOutline = wb::TextOutline{2, {255, 0, 0, 255}};
                    }
                    p.label->setText(text).setWrap(true).setTextAlign(a).setStylePatch(patch);
                    p.ctx.update(0);
                    const wb::DrawList& dl = p.ctx.paintWindow(*p.a);

                    const wb::TextOptions o{.maxWidth = 90, .wrap = true, .lineHeight = lineHeight};
                    const wb::GlyphRun run = outline ? *fs.shapeVariantFor(text, {"Inter"}, 30, 1, o, {.outline = 2})
                                                     : fs.shapeFor(text, {"Inter"}, 30, 1, o);
                    REQUIRE(run.lineCount > 2);
                    REQUIRE(dl.vertices.size() == run.dst.size() * 4);
                    // The line of each quad by its letter, as the words of a line are bytes in a row.
                    const wb::TextRun whole{.utf8 = text, .font = {"Inter"}, .size = 30};
                    const wb::GlyphRun rich = fs.shapeRunsFor({&whole, 1}, 1, o);
                    REQUIRE(rich.dst.size() == run.dst.size());
                    std::size_t i = 0, strays = 0;
                    const float pitch = run.size.h / static_cast<float>(run.lineCount);
                    for (std::size_t l = 0; l < rich.lines.size(); ++l) {
                        CAPTURE(l);
                        const std::size_t first = i;
                        float lo = HUGE_VALF, hi = -HUGE_VALF;
                        for (; i < rich.lines[l].glyphEnd; ++i) {
                            // A quad's first vertex is its top left corner.
                            const auto moved = [&](std::size_t k) { return dl.vertices[k * 4].pos.x - run.dst[k].x; };
                            CHECK(moved(i) == moved(first));
                            lo = std::min(lo, dl.vertices[i * 4].pos.x);
                            hi = std::max(hi, dl.vertices[i * 4].pos.x + run.dst[i].w);
                            const float middle = std::floor((run.dst[i].y + run.dst[i].h / 2) / pitch);
                            if (middle != static_cast<float>(l) && l + 1 < rich.lines.size()) ++strays;
                        }
                        // An outline reaches its width further.
                        const float slack = outline ? 3.f : 1.f;
                        const bool right = (a == wb::Align::End) == (d == wb::LayoutDirection::LeftToRight);
                        if (a == wb::Align::Center) CHECK(std::abs((lo + hi) / 2 - 65) <= slack);
                        else if (right) CHECK(std::abs(hi - 110) <= slack);
                    }
                    CHECK(i == run.dst.size());
                    if (lineHeight < 1.1f) CHECK(strays > 0);  // or this tests nothing
                }
}

// ---- Shrink to fit ----

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

namespace {
// A FontSystem, telling which size the last text was drawn at and whether it was cut, and counting the measures.
struct SizeTeller : wb::FontProvider {
    wb::text::FontSystem inner;
    float size = 0;
    bool elided = false;
    int layouts = 0;
    explicit SizeTeller(wb::Context& ctx) : inner(ctx) {}
    wb::FontMetrics metrics(std::string_view f, float s, float scale) override { return inner.metrics(f, s, scale); }
    wb::Size measure(std::string_view t, std::string_view f, float s, float scale, const wb::TextOptions& o) override {
        return measureFor(t, wb::FontKey{f}, s, scale, o);
    }
    wb::GlyphRun shape(std::string_view t, std::string_view f, float s, float scale, const wb::TextOptions& o) override {
        return shapeFor(t, wb::FontKey{f}, s, scale, o);
    }
    std::vector<wb::CaretStop> caretStops(std::string_view t, std::string_view f, float s, float scale) override {
        return inner.caretStops(t, f, s, scale);
    }
    wb::FontMetrics metricsFor(const wb::FontKey& f, float s, float scale) override { return inner.metricsFor(f, s, scale); }
    WB_TEST_NOINLINE wb::Size measureFor(std::string_view t, const wb::FontKey& f, float s, float scale,
                                         const wb::TextOptions& o) override {
        ++layouts;
        return inner.measureFor(t, f, s, scale, o);
    }
    WB_TEST_NOINLINE wb::GlyphRun shapeFor(std::string_view t, const wb::FontKey& f, float s, float scale,
                                           const wb::TextOptions& o) override {
        wb::GlyphRun run = inner.shapeFor(t, f, s, scale, o);
        size = s;
        elided = run.elided;
        return run;
    }
    std::uint64_t atlasGeneration() const override { return inner.atlasGeneration(); }
    std::uint64_t fontsGeneration() const override { return inner.fontsGeneration(); }
    void beginFrame() override { inner.beginFrame(); }
};

struct InterFit {
    wb::Context ctx;
    SizeTeller* fonts = nullptr;
    wb::Window* win = nullptr;
    explicit InterFit(float fontScale = 1, float userScale = 1) {
        auto f = std::make_unique<SizeTeller>(ctx);
        fonts = f.get();
        ctx.setFontProvider(std::move(f));
        wb::ScalePreset p = wb::presets::desktop();
        p.fontScale = fontScale;
        ctx.setScalePreset(p);
        ctx.setUserScale(userScale);
        win = &ctx.createWindow({.size{900, 600}});
    }
    // Lays out and paints with an empty cache; the size the text is drawn at.
    float draw() {
        ctx.update(0);
        ctx.textCache().clear();
        fonts->layouts = 0;
        ctx.paintWindow(*win);
        return fonts->size;
    }
};
}  // namespace

TEST_CASE("Inter: text in a box of its own measured size is drawn at its full size, at every scale") {
    for (const float fontScale : {1.f, 1.15f, 1.3f, 2.f})
        for (const float userScale : {1.f, 1.1f, 1.25f, 1.5f, 1.7f, 2.f, 3.f}) {
            CAPTURE(fontScale);
            CAPTURE(userScale);
            InterFit s(fontScale, userScale);
            auto& col = s.win->root().add<wb::Column>();
            auto& label = col.add<wb::Label>("");
            auto& button = col.add<wb::Button>("");
            label.setElide(true).setShrinkToFit(4);
            button.setShrinkToFit(4);
            for (wb::Widget* w : {static_cast<wb::Widget*>(&label), static_cast<wb::Widget*>(&button)}) {
                w->layout().crossAlign = wb::Align::Start;
                w->layout().margin = {13.3f, 7.7f, 0, 0};
            }
            for (const std::string& text : {std::string("Start"), std::string("Graphics options"), std::string("WAV. fi 1/7")}) {
                CAPTURE(text);
                label.setText(text);
                button.setText("");
                CHECK(s.draw() == label.style().fontSize);
                CHECK_FALSE(s.fonts->elided);
                label.setText("");
                button.setText(text);
                CHECK(s.draw() == button.style().fontSize);
                CHECK_FALSE(s.fonts->elided);
            }
            button.setVisible(false);
            label.setText(kLong).setElide(false).setWrap(true);
            label.layout().maxSize.w = 150;
            CHECK(s.draw() == label.style().fontSize);
        }
}

TEST_CASE("Inter: a shrunk text is the largest that fits, never cut, in few layouts") {
    for (const float userScale : {1.f, 1.25f, 2.f})
        for (const bool wrap : {false, true})
            for (const float spacing : {0.f, 1.5f})
                for (const int maxLines : {0, 2})
                    for (const float lineHeight : {0.f, 1.4f}) {
                        InterFit s(1, userScale);
                        auto& l = s.win->root().add<wb::Canvas>().add<wb::Label>(kLong);
                        l.setStylePatch(wb::StylePatch{.padding = wb::Insets{}, .fontSize = 24, .lineHeight = lineHeight,
                                                       .letterSpacing = spacing});
                        l.setWrap(wrap).setElide(!wrap).setMaxLines(maxLines).setShrinkToFit(9);
                        for (const float w : {70.f, 133.3f, 210.f, 420.5f}) {
                            const float h = 61;
                            CAPTURE(userScale);
                            CAPTURE(wrap);
                            CAPTURE(spacing);
                            CAPTURE(maxLines);
                            CAPTURE(lineHeight);
                            CAPTURE(w);
                            l.layout().offsets = wb::Insets{3, 3, 3 + w, 3 + h};
                            const float got = s.draw();
                            CHECK(s.fonts->layouts <= 16);  // of 30 steps: 5 halvings each way
                            const bool cut = s.fonts->elided;
                            wb::text::FontSystem& f = s.fonts->inner;
                            const wb::FontKey font{l.theme().tokens().fontFamily};
                            float want = 9;
                            const wb::Rect box = l.bounds();
                            for (float size = 24; size > 9 && want == 9; size -= 0.5f) {
                                const wb::TextOptions o{.maxWidth = wrap ? 0 : HUGE_VALF, .wrap = wrap, .letterSpacing = spacing};
                                if (f.measureFor(kLong, font, size, userScale, o).w > box.w + 1e-3f) continue;
                                const wb::GlyphRun run =
                                    f.shapeFor(kLong, font, size, userScale,
                                                           {.maxWidth = box.w, .wrap = wrap, .letterSpacing = spacing,
                                                            .lineHeight = lineHeight});
                                if (wrap && (run.size.h > box.h + 1e-3f || (maxLines > 0 && run.lineCount > maxLines))) continue;
                                want = size;
                            }
                            CHECK(got == want);
                            if (got > 9) CHECK_FALSE(cut);
                        }
                    }
}

TEST_CASE("Inter: at the least size a label elides, and more room brings the full size back") {
    InterFit s;
    auto& l = s.win->root().add<wb::Canvas>().add<wb::Label>(kLong);
    l.setStylePatch(wb::StylePatch{.padding = wb::Insets{}, .fontSize = 24});
    l.setElide(true).setShrinkToFit(12);
    l.layout().offsets = wb::Insets{0, 0, 100, 40};
    CHECK(s.draw() == 12);
    CHECK(s.fonts->elided);
    l.layout().offsets = wb::Insets{0, 0, 450, 40};
    const float middle = s.draw();
    CHECK(middle > 12);
    CHECK(middle < 24);
    CHECK_FALSE(s.fonts->elided);
    l.layout().offsets = wb::Insets{0, 0, 800, 40};
    CHECK(s.draw() == 24);
}

TEST_CASE("Inter: a wrapped text has the largest size that fits in every box of a grid") {
    for (const float scale : {1.f, 1.25f}) {
        CAPTURE(scale);
        InterFit s(1, scale);
        wb::Label& l = s.win->root().add<wb::Label>("a");
        l.setWrap(true);
        wb::test::checkFitGrids(s.ctx, l, 3);  // measuring is slower here
    }
}

TEST_CASE("Inter: a shrunk prompt's letter spacing shrinks with its keycap") {
    InterFit s;
    auto& l = s.win->root().add<wb::Canvas>().add<wb::Label>("");
    l.setStylePatch(wb::StylePatch{.padding = wb::Insets{}, .fontSize = 40, .letterSpacing = 12});
    wb::RichText t;
    t.items.push_back(wb::InlinePrompt{*wb::Shortcut::parse("Ctrl+S")});
    l.setRichText(t).setShrinkToFit(5);
    const float width = l.measure({900, 600}).w / 4;
    l.layout().offsets = wb::Insets{0, 0, width, 60};
    s.ctx.update(0);
    const wb::DrawList& dl = s.ctx.paintWindow(*s.win);
    float lo = HUGE_VALF, hi = -HUGE_VALF;
    for (const auto& c : dl.commands) {
        if (c.texture != s.fonts->inner.pages()[0]) continue;
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            const float x = dl.vertices[dl.indices[c.indexOffset + i]].pos.x;
            lo = std::min(lo, x);
            hi = std::max(hi, x);
        }
    }
    REQUIRE(lo < hi);
    CHECK(lo >= 0);
    CHECK(hi <= width);
}
