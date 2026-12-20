// Rich text with FontSystem: its shapeRunsFor override against FontProvider's default, and a rich
// Label's colours, decorations and plain-text draw list.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "text_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

wb::TextRun run(std::string_view t, float size, int weight = 400, bool italic = false) {
    wb::TextRun r;
    r.utf8 = t;
    r.font = {"Inter", weight, italic};
    r.size = size;
    return r;
}

wb::TextRun item(wb::Size box) {
    wb::TextRun r;
    r.font = {"Inter"};
    r.size = 16;
    r.inlineBox = box;
    return r;
}

// The line of each glyph (LTR text): a new line starts where the clusters go on but x jumps back.
std::vector<int> lineOfEach(const wb::GlyphRun& g) {
    std::vector<int> out;
    int line = 0;
    for (std::size_t i = 0; i < g.dst.size(); ++i) {
        if (i > 0 && g.clusters[i] > g.clusters[i - 1] && g.dst[i].x + 0.5f < g.dst[i - 1].x) ++line;
        out.push_back(line);
    }
    return out;
}

struct Quad {
    wb::Rect rect;
    std::uint32_t color;
};

std::vector<Quad> glyphQuads(const wb::test::RecordingRenderer& r, const wb::text::FontSystem& fs) {
    std::vector<Quad> out;
    const auto& dl = r.renderCalls.back()[0].drawList;
    const auto pages = fs.pages();
    for (const auto& c : dl.commands) {
        if (std::find(pages.begin(), pages.end(), c.texture) == pages.end()) continue;
        for (std::uint32_t i = 0; i + 6 <= c.indexCount; i += 6) {
            const auto& a = dl.vertices[dl.indices[c.indexOffset + i]];
            const auto& b = dl.vertices[dl.indices[c.indexOffset + i + 2]];
            out.push_back({{a.pos.x, a.pos.y, b.pos.x - a.pos.x, b.pos.y - a.pos.y}, a.color});
        }
    }
    return out;
}

void checkSameDrawList(const wb::DrawList& a, const wb::DrawList& b) {
    REQUIRE(a.vertices.size() == b.vertices.size());
    for (std::size_t i = 0; i < a.vertices.size(); ++i) {
        CHECK(a.vertices[i].pos == b.vertices[i].pos);
        CHECK(a.vertices[i].uv == b.vertices[i].uv);
        CHECK(a.vertices[i].color == b.vertices[i].color);
    }
    CHECK(a.indices == b.indices);
    REQUIRE(a.commands.size() == b.commands.size());
    for (std::size_t i = 0; i < a.commands.size(); ++i) {
        CHECK(a.commands[i].texture == b.commands[i].texture);
        CHECK(a.commands[i].effect == b.commands[i].effect);
        CHECK(a.commands[i].clip == b.commands[i].clip);
        CHECK(a.commands[i].indexOffset == b.commands[i].indexOffset);
        CHECK(a.commands[i].indexCount == b.commands[i].indexCount);
    }
}

constexpr wb::Color kRed{255, 0, 0, 255};
constexpr wb::Color kGreen{0, 200, 0, 255};

struct Scene {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    wb::text::FontSystem* fs = nullptr;
    wb::Label* label = nullptr;
    explicit Scene(const char* text) {
        ctx.setRenderer(&r);
        fs = &wb::text::install(ctx);
        auto& w = ctx.createWindow({.size{600, 200}});
        label = &w.root().add<wb::Canvas>().add<wb::Label>(text);
        label->setStylePatch(wb::StylePatch{.fontSize = 24.f});
        frame();
    }
    void frame() {
        ctx.update(0);
        ctx.render();
    }
    std::vector<Quad> quads() const { return glyphQuads(r, *fs); }
};

}  // namespace

TEST_CASE("FontSystem's shapeRunsFor breaks lines exactly where FontProvider's default does") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem& fs = wb::text::install(ctx);
    wb::TextRun red = run("quick brown ", 22, 700);
    red.color = kRed;
    red.underline = true;
    const wb::TextRun runs[] = {run("The ", 16), red,          run("fox jumps", 16, 400, true), item({14, 12}),
                                run(" over the lazy dog\nand on", 13), run("ward again", 16, 600)};
    for (const float scale : {1.0f, 1.5f, 2.0f}) {
        for (float w = 20; w < 420; w += 7) {
            for (const float spacing : {0.0f, 1.5f}) {
                CAPTURE(scale);
                CAPTURE(w);
                CAPTURE(spacing);
                wb::TextOptions o;
                o.maxWidth = w;
                o.wrap = true;
                o.letterSpacing = spacing;
                o.maxLines = w < 100 ? 3 : 0;
                const wb::GlyphRun mine = fs.shapeRunsFor(runs, scale, o);
                const wb::GlyphRun base = fs.FontProvider::shapeRunsFor(runs, scale, o);
                CHECK(mine.lineCount == base.lineCount);
                CHECK(mine.size == base.size);
                CHECK(mine.elided == base.elided);
                CHECK(mine.clusters == base.clusters);
                CHECK(lineOfEach(mine) == lineOfEach(base));
                CHECK(mine.inlineBoxes == base.inlineBoxes);
                CHECK(mine.underlines == base.underlines);
                CHECK(mine.colors == base.colors);
                REQUIRE(mine.dst.size() == base.dst.size());
                // The same glyphs, the override's at quarter-px positions, the default's moved whole.
                for (std::size_t i = 0; i < mine.dst.size(); ++i) {
                    CHECK(std::abs(mine.dst[i].x - base.dst[i].x) <= 1.0f / scale + 1e-3f);
                    CHECK(std::abs(mine.dst[i].y - base.dst[i].y) <= 1e-3f);
                }
            }
        }
    }
}

TEST_CASE("one rich run lays out as shapeFor lays out the same text") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem& fs = wb::text::install(ctx);
    const wb::TextRun one[] = {run("Hello, rich world", 20)};
    const wb::GlyphRun rich = fs.shapeRunsFor(one, 1.5f, {});
    const wb::GlyphRun plain = fs.shapeFor("Hello, rich world", {"Inter"}, 20, 1.5f, {});
    CHECK(rich.dst == plain.dst);
    CHECK(rich.uv == plain.uv);
    CHECK(rich.clusters == plain.clusters);
    CHECK(rich.size == plain.size);
    CHECK(rich.lineCount == 1);
    // The {0, 0} variant is the plain layout; an outline has the same clusters and bigger quads.
    const auto v0 = fs.shapeRunsVariantFor(one, 1.5f, {}, {});
    REQUIRE(v0);
    CHECK(v0->dst == rich.dst);
    const auto v2 = fs.shapeRunsVariantFor(one, 1.5f, {}, {2, 0});
    REQUIRE(v2);
    CHECK(v2->clusters == rich.clusters);
    CHECK(v2->size == rich.size);
    CHECK(v2->dst[0].w > rich.dst[0].w);
}

TEST_CASE("a bold span measures wider than the same text regular") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem& fs = wb::text::install(ctx);
    const wb::TextRun regular[] = {run("Make it ", 20), run("bold", 20)};
    const wb::TextRun bold[] = {run("Make it ", 20), run("bold", 20, 700)};
    CHECK(fs.shapeRunsFor(bold, 1, {}).size.w > fs.shapeRunsFor(regular, 1, {}).size.w);

    // Through a Label: [b] widens it, from the label's own font.
    Scene s("");
    s.label->setRichText(wb::RichText::parse("Make it bold"));
    s.frame();
    const float w0 = s.label->bounds().w;
    s.label->setRichText(wb::RichText::parse("Make it [b]bold[/b]"));
    s.frame();
    CHECK(s.label->bounds().w > w0);
}

TEST_CASE("a rich Label draws a coloured word in its colour, and its decorations in the style's") {
    Scene s("");
    s.label->setRichText(wb::RichText::parse("Go [color=#00c800]now[/color]"));
    s.frame();
    const auto q = s.quads();
    REQUIRE(q.size() == 5);
    const std::uint32_t fill = s.label->style().foreground.packABGR();
    CHECK(q[0].color == fill);
    CHECK(q[1].color == fill);
    for (std::size_t i = 2; i < 5; ++i) CHECK(q[i].color == kGreen.packABGR());

    // An outline and a shadow: drawn under every glyph in the style's colours, the fill on top.
    s.label->setStylePatch(wb::StylePatch{.fontSize = 24.f,
                                          .textOutline = wb::TextOutline{2, kRed},
                                          .textShadow = wb::TextShadow{{2, 2}, 0, {0, 0, 255, 255}}});
    s.frame();
    const auto d = s.quads();
    REQUIRE(d.size() == 15);
    for (std::size_t i = 0; i < 5; ++i) CHECK(d[i].color == wb::Color{0, 0, 255, 255}.packABGR());
    for (std::size_t i = 5; i < 10; ++i) {
        CHECK(d[i].color == kRed.packABGR());
        CHECK(d[i].rect.w > q[i - 5].rect.w);  // the stroked variant
    }
    for (std::size_t i = 10; i < 15; ++i) CHECK(d[i].rect == q[i - 10].rect);
    CHECK(d[14].color == kGreen.packABGR());
}

TEST_CASE("a plain Label draws exactly what it drew before, after rich text comes and goes") {
    Scene s("Hello, plain text");
    const wb::DrawList before = s.r.renderCalls.back()[0].drawList;
    s.label->setRichText(wb::RichText::parse("Hello, [b]rich[/b] text"));
    s.frame();
    s.label->setText("Hello, plain text");
    s.frame();
    checkSameDrawList(before, s.r.renderCalls.back()[0].drawList);
}

TEST_CASE("a rich Label with maxLines and centred wrap: lines centred, the last elided") {
    Scene s("");
    s.label->setRichText(wb::RichText::parse("one [b]two[/b] three [color=#f00]four five six[/color] seven"));
    s.label->setWrap(true);
    s.label->setMaxLines(2);
    s.label->setTextAlign(wb::Align::Center);
    s.label->layout().preferred.w = 150;
    s.frame();
    const wb::FontMetrics m = s.fs->metricsFor({"Inter"}, 24, 1);
    CHECK(s.label->bounds().h == doctest::Approx(2 * m.lineHeight + s.label->style().padding.top +
                                                 s.label->style().padding.bottom));
    const auto q = s.quads();
    REQUIRE_FALSE(q.empty());
    // Each line's ink is centred in the content box, within a couple of px.
    const wb::Rect content = s.label->bounds().inset(s.label->style().padding);
    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    for (const Quad& g : q) {
        const int line = g.rect.y + g.rect.h * 0.5f < content.y + m.lineHeight ? 0 : 1;
        lo[line] = std::min(lo[line], g.rect.x);
        hi[line] = std::max(hi[line], g.rect.x + g.rect.w);
    }
    for (int line = 0; line < 2; ++line) {
        CAPTURE(line);
        CHECK(std::abs((lo[line] - content.x) - (content.x + content.w - hi[line])) < 4.0f);
    }
}
