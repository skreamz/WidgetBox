// Style::textOutline and Style::textShadow with FontSystem: the stroked and blurred glyph variants,
// and the shared text paint path drawing shadow, outline, then fill.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "text_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

// One textured quad of a recorded draw list, in physical px.
struct Quad {
    wb::Rect rect;
    wb::Rect uv;
    std::uint32_t color;
    wb::TextureId texture;
};

// The glyph quads (drawn from a FontSystem page) of window 0's last frame, in draw order.
std::vector<Quad> glyphQuads(const wb::test::RecordingRenderer& r, const wb::text::FontSystem& fs) {
    std::vector<Quad> out;
    if (r.renderCalls.empty() || r.renderCalls.back().empty()) return out;
    const auto& dl = r.renderCalls.back()[0].drawList;
    const auto pages = fs.pages();
    for (const auto& c : dl.commands) {
        if (std::find(pages.begin(), pages.end(), c.texture) == pages.end()) continue;
        for (std::uint32_t i = 0; i + 6 <= c.indexCount; i += 6) {
            const auto& a = dl.vertices[dl.indices[c.indexOffset + i]];
            const auto& b = dl.vertices[dl.indices[c.indexOffset + i + 2]];  // the opposite corner
            out.push_back({{a.pos.x, a.pos.y, b.pos.x - a.pos.x, b.pos.y - a.pos.y},
                           {a.uv.x, a.uv.y, b.uv.x - a.uv.x, b.uv.y - a.uv.y},
                           a.color,
                           c.texture});
        }
    }
    return out;
}

bool contains(const wb::Rect& outer, const wb::Rect& inner) {
    return outer.x <= inner.x && outer.y <= inner.y && outer.x + outer.w >= inner.x + inner.w &&
           outer.y + outer.h >= inner.y + inner.h;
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
constexpr wb::Color kBlue{0, 0, 255, 255};

// A Label in a window, with the FontSystem installed.
struct Scene {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    wb::text::FontSystem* fs = nullptr;
    wb::Label* label = nullptr;
    explicit Scene(const char* text, float size = 30) {
        ctx.setRenderer(&r);
        fs = &wb::text::install(ctx);
        auto& w = ctx.createWindow({.size{600, 200}});
        label = &w.root().add<wb::Canvas>().add<wb::Label>(text);
        label->setStylePatch(wb::StylePatch{.fontSize = size});
        frame();
    }
    void patch(wb::StylePatch p) {
        p.fontSize = label->style().fontSize;
        label->setStylePatch(p);
        frame();
    }
    void frame() {
        ctx.update(0);
        ctx.render();
    }
    std::vector<Quad> quads() const { return glyphQuads(r, *fs); }
    // The label's run as FontSystem shapes it, and its variant.
    wb::GlyphRun plain() const {
        return fs->shapeFor(label->text(), {"Inter"}, label->style().fontSize, 1, {});
    }
    wb::GlyphRun variant(wb::GlyphVariant v) const {
        const auto run = fs->shapeVariantFor(label->text(), {"Inter"}, label->style().fontSize, 1, {}, v);
        REQUIRE(run);
        return *run;
    }
};

}  // namespace

TEST_CASE("FontSystem's {0, 0} variant is shapeFor, and an outline variant has bigger stroked glyphs") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx);
    const wb::GlyphRun plain = fs.shapeFor("Hob", {"Inter"}, 40, 1, {});
    const auto same = fs.shapeVariantFor("Hob", {"Inter"}, 40, 1, {}, {});
    REQUIRE(same);
    CHECK(same->dst == plain.dst);
    CHECK(same->uv == plain.uv);
    // NaN and negatives are none.
    const auto nan = fs.shapeVariantFor("Hob", {"Inter"}, 40, 1, {}, {std::nanf(""), -2});
    REQUIRE(nan);
    CHECK(nan->dst == plain.dst);

    const auto outline = fs.shapeVariantFor("Hob", {"Inter"}, 40, 1, {}, {3, 0});
    REQUIRE(outline);
    CHECK(outline->size == plain.size);
    CHECK(outline->clusters == plain.clusters);
    CHECK(outline->lineCount == plain.lineCount);
    REQUIRE(outline->dst.size() == plain.dst.size());
    for (std::size_t i = 0; i < plain.dst.size(); ++i) {
        CAPTURE(i);
        const wb::Rect& o = outline->dst[i];
        const wb::Rect& p = plain.dst[i];
        // 3 px outside every edge (round joins), give or take the anti-aliased pixel.
        CHECK(std::abs(o.x - (p.x - 3)) <= 1.0f);
        CHECK(std::abs(o.y - (p.y - 3)) <= 1.0f);
        CHECK(std::abs(o.w - (p.w + 6)) <= 2.0f);
        CHECK(std::abs(o.h - (p.h + 6)) <= 2.0f);
        CHECK(outline->uv[i] != plain.uv[i]);
    }
    // The outside border only: the stroked glyph is filled through, so the fill drawn on top is
    // never eaten.
    const int page = 1024;
    const auto texels = wb::test::texelsIn(r, outline->pages[0], outline->uv[0], page);
    REQUIRE_FALSE(texels.empty());
    // The "H" stroked: its crossbar's middle texel is fully covered.
    const auto w = static_cast<std::size_t>(std::lround(outline->uv[0].w * page));
    const auto h = static_cast<std::size_t>(std::lround(outline->uv[0].h * page));
    REQUIRE(w * h == texels.size());
    CHECK(std::to_integer<int>(texels[(h / 2) * w + w / 2]) == 255);
}

TEST_CASE("an outline is stroked at width times the scale, quantised to a quarter px") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx);
    const wb::GlyphRun plain = fs.shapeFor("H", {"Inter"}, 20, 2, {});
    const auto two = fs.shapeVariantFor("H", {"Inter"}, 20, 2, {}, {2, 0});
    REQUIRE(two);
    REQUIRE(plain.dst.size() == 1);
    REQUIRE(two->dst.size() == 1);
    // In layout units: 2 outside each edge (4 physical px at scale 2).
    CHECK(std::abs(two->dst[0].w - (plain.dst[0].w + 4)) <= 1.0f);
    const std::size_t cached = fs.cachedGlyphCount();
    // 2.05 × 2 = 4.1 physical px quantises to 4: the same glyph.
    const auto near = fs.shapeVariantFor("H", {"Inter"}, 20, 2, {}, {2.05f, 0});
    REQUIRE(near);
    CHECK(fs.cachedGlyphCount() == cached);
    CHECK(near->uv == two->uv);
    // 3 is another glyph.
    const auto three = fs.shapeVariantFor("H", {"Inter"}, 20, 2, {}, {3, 0});
    REQUIRE(three);
    CHECK(fs.cachedGlyphCount() == cached + 1);
    CHECK(three->dst[0].w > two->dst[0].w);
}

TEST_CASE("a blur variant pads the glyph and softens its coverage") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx);
    const wb::GlyphRun plain = fs.shapeFor("l", {"Inter"}, 40, 1, {});
    const auto blurred = fs.shapeVariantFor("l", {"Inter"}, 40, 1, {}, {0, 4});
    REQUIRE(blurred);
    REQUIRE(plain.dst.size() == 1);
    REQUIRE(blurred->dst.size() == 1);
    // Padded by 1.5 × radius (3 sigma) on every side.
    CHECK(contains(blurred->dst[0], plain.dst[0]));
    CHECK(blurred->dst[0].w >= plain.dst[0].w + 2 * 6);
    CHECK(blurred->dst[0].h >= plain.dst[0].h + 2 * 6);
    const int page = 1024;
    const auto soft = wb::test::texelsIn(r, blurred->pages[0], blurred->uv[0], page);
    const auto sharp = wb::test::texelsIn(r, plain.pages[0], plain.uv[0], page);
    REQUIRE_FALSE(soft.empty());
    REQUIRE_FALSE(sharp.empty());
    // A thin stem blurred by 4 px never reaches full coverage; the sharp one does.
    CHECK(wb::test::coverageAt(r, plain.pages[0], plain.uv[0], page) == 255);
    CHECK(wb::test::coverageAt(r, blurred->pages[0], blurred->uv[0], page) < 255);
    CHECK(wb::test::coverageAt(r, blurred->pages[0], blurred->uv[0], page) > 0);
    // The outline and the blur combine: bigger still.
    const auto both = fs.shapeVariantFor("l", {"Inter"}, 40, 1, {}, {2, 4});
    REQUIRE(both);
    CHECK(contains(both->dst[0], blurred->dst[0]));
    CHECK(both->dst[0].w > blurred->dst[0].w);
}

TEST_CASE("variant glyphs are dropped with the atlas and come back after an eviction") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx, {.pageSize = 64, .maxPages = 1});
    const auto before = fs.shapeVariantFor("A", {"Inter"}, 20, 1, {}, {1, 2});
    REQUIRE(before);
    REQUIRE(before->dst.size() == 1);
    // Fill more pages than allowed, then let beginFrame evict.
    for (char c = 'B'; c <= 'Z'; ++c) fs.shapeVariantFor(std::string(1, c), {"Inter"}, 20, 1, {}, {1, 2});
    REQUIRE(fs.pageCount() > 1);
    const auto gen = fs.atlasGeneration();
    fs.beginFrame();
    CHECK(fs.atlasGeneration() != gen);
    CHECK(fs.cachedGlyphCount() == 0);
    const auto after = fs.shapeVariantFor("A", {"Inter"}, 20, 1, {}, {1, 2});
    REQUIRE(after);
    REQUIRE(after->dst.size() == 1);
    CHECK(after->dst[0] == before->dst[0]);
}

TEST_CASE("a Label draws its shadow, then its outline, then its fill") {
    Scene s("Hi");
    const std::vector<Quad> fill = s.quads();
    REQUIRE(fill.size() == 2);
    s.patch({.textOutline = wb::TextOutline{2, kRed}, .textShadow = wb::TextShadow{{3, 4}, 0, kBlue}});
    const std::vector<Quad> q = s.quads();
    REQUIRE(q.size() == 6);
    // Order: shadow, outline, fill.
    for (std::size_t i = 0; i < 2; ++i) CHECK(q[i].color == kBlue.packABGR());
    for (std::size_t i = 2; i < 4; ++i) CHECK(q[i].color == kRed.packABGR());
    for (std::size_t i = 4; i < 6; ++i) {
        CHECK(q[i].rect == fill[i - 4].rect);
        CHECK(q[i].uv == fill[i - 4].uv);
        CHECK(q[i].color == fill[i - 4].color);
    }
    // The outline is the stroked variant, placed on the fill's origin.
    const wb::GlyphRun plain = s.plain();
    const wb::GlyphRun outline = s.variant({2, 0});
    REQUIRE(outline.dst.size() == 2);
    const float ox = fill[0].rect.x - plain.dst[0].x, oy = fill[0].rect.y - plain.dst[0].y;
    for (std::size_t i = 0; i < 2; ++i) {
        CAPTURE(i);
        CHECK(q[2 + i].uv == outline.uv[i]);
        CHECK(q[2 + i].texture == outline.pages[i]);
        CHECK(q[2 + i].rect.x == doctest::Approx(ox + outline.dst[i].x));
        CHECK(q[2 + i].rect.y == doctest::Approx(oy + outline.dst[i].y));
        CHECK(contains(q[2 + i].rect, fill[i].rect));
        // With an outline, the shadow is the outline glyph at the offset.
        CHECK(q[i].uv == outline.uv[i]);
        CHECK(q[i].rect.x == doctest::Approx(q[2 + i].rect.x + 3));
        CHECK(q[i].rect.y == doctest::Approx(q[2 + i].rect.y + 4));
        CHECK(q[i].rect.w == doctest::Approx(q[2 + i].rect.w));
    }
}

TEST_CASE("a sharp shadow without an outline is the plain glyphs at the offset") {
    Scene s("Hi");
    const std::vector<Quad> fill = s.quads();
    s.patch({.textShadow = wb::TextShadow{{-2, 5}, 0, kBlue}});
    const std::vector<Quad> q = s.quads();
    REQUIRE(q.size() == 4);
    for (std::size_t i = 0; i < 2; ++i) {
        CAPTURE(i);
        CHECK(q[i].color == kBlue.packABGR());
        CHECK(q[i].uv == fill[i].uv);
        CHECK(q[i].rect.x == doctest::Approx(fill[i].rect.x - 2));
        CHECK(q[i].rect.y == doctest::Approx(fill[i].rect.y + 5));
        CHECK(q[2 + i].rect == fill[i].rect);
    }
}

TEST_CASE("a blurred shadow uses the blur variant, of the outline when there is one") {
    Scene s("Hi");
    const std::vector<Quad> fill = s.quads();
    s.patch({.textShadow = wb::TextShadow{{2, 2}, 3, kBlue}});
    std::vector<Quad> q = s.quads();
    REQUIRE(q.size() == 4);
    const wb::GlyphRun blur = s.variant({0, 3});
    for (std::size_t i = 0; i < 2; ++i) {
        CAPTURE(i);
        CHECK(q[i].uv == blur.uv[i]);
        CHECK(q[i].rect.w > fill[i].rect.w);
    }
    s.patch({.textOutline = wb::TextOutline{1.5f, kRed}, .textShadow = wb::TextShadow{{2, 2}, 3, kBlue}});
    q = s.quads();
    REQUIRE(q.size() == 6);
    const wb::GlyphRun both = s.variant({1.5f, 3});
    const wb::GlyphRun outline = s.variant({1.5f, 0});
    for (std::size_t i = 0; i < 2; ++i) {
        CAPTURE(i);
        CHECK(q[i].uv == both.uv[i]);
        CHECK(q[2 + i].uv == outline.uv[i]);
        CHECK(q[i].rect.w > q[2 + i].rect.w);
    }
}

TEST_CASE("without decorations a Label draws exactly what it drew before") {
    Scene s("Hello, decorations");
    const wb::DrawList before = s.r.renderCalls.back()[0].drawList;
    // One quad per glyph of the plain run, nothing else from the atlas.
    CHECK(s.quads().size() == s.plain().dst.size());
    s.patch({.textOutline = wb::TextOutline{2, kRed}, .textShadow = wb::TextShadow{{1, 1}, 2, kBlue}});
    CHECK(s.quads().size() == 3 * s.plain().dst.size());
    s.patch({.clearTextOutline = true, .clearTextShadow = true});
    checkSameDrawList(before, s.r.renderCalls.back()[0].drawList);
    // Invisible decorations (zero width, transparent) draw nothing either.
    s.patch({.textOutline = wb::TextOutline{0, kRed}, .textShadow = wb::TextShadow{{1, 1}, 0, {0, 0, 0, 0}}});
    checkSameDrawList(before, s.r.renderCalls.back()[0].drawList);
    s.patch({.textOutline = wb::TextOutline{std::nanf(""), kRed}});
    checkSameDrawList(before, s.r.renderCalls.back()[0].drawList);
}

TEST_CASE("decorations on an empty Label draw nothing, and never change the measured size") {
    Scene s("");
    s.patch({.textOutline = wb::TextOutline{2, kRed}, .textShadow = wb::TextShadow{{3, 3}, 2, kBlue}});
    CHECK(s.quads().empty());
    s.label->setText("Measure me");
    s.patch({});
    const wb::Rect plain = s.label->bounds();
    s.patch({.textOutline = wb::TextOutline{4, kRed}, .textShadow = wb::TextShadow{{10, 10}, 6, kBlue}});
    CHECK(s.label->bounds() == plain);
    CHECK(s.label->measure({1000, 1000}) == wb::Size{plain.w, plain.h});
}

TEST_CASE("changing the outline width or the blur re-shapes the decoration") {
    Scene s("Hi");
    s.patch({.textOutline = wb::TextOutline{1, kRed}});
    const std::vector<Quad> thin = s.quads();
    REQUIRE(thin.size() == 4);
    s.patch({.textOutline = wb::TextOutline{3, kRed}});
    const std::vector<Quad> thick = s.quads();
    REQUIRE(thick.size() == 4);
    CHECK(thick[0].uv != thin[0].uv);
    CHECK(thick[0].rect.w > thin[0].rect.w);
    CHECK(thick[2].rect == thin[2].rect);  // the fill stays
    s.patch({.textShadow = wb::TextShadow{{0, 0}, 1, kBlue}});
    const std::vector<Quad> soft = s.quads();
    s.patch({.textShadow = wb::TextShadow{{0, 0}, 4, kBlue}});
    const std::vector<Quad> softer = s.quads();
    REQUIRE(soft.size() == 4);
    REQUIRE(softer.size() == 4);
    CHECK(softer[0].rect.w > soft[0].rect.w);
}

TEST_CASE("decoration colours take the paint opacity, as the fill does") {
    Scene s("Hi");
    s.patch({.textOutline = wb::TextOutline{2, kRed}, .textShadow = wb::TextShadow{{2, 2}, 0, kBlue}});
    s.label->setOpacity(0.5f);
    s.frame();
    const std::vector<Quad> q = s.quads();
    REQUIRE(q.size() == 6);
    const auto alpha = [](std::uint32_t abgr) { return static_cast<int>(abgr >> 24); };
    for (const Quad& x : q) CHECK(std::abs(alpha(x.color) - 128) <= 1);
}

TEST_CASE("centred multi-line text aligns its decorations line by line with the fill") {
    Scene s("Wide line here\nab");
    s.label->setTextAlign(wb::Align::Center);
    s.label->layout().preferred.w = 500.f;
    s.patch({.textShadow = wb::TextShadow{{4, 0}, 0, kBlue}});
    const std::vector<Quad> q = s.quads();
    REQUIRE(q.size() % 2 == 0);
    const std::size_t n = q.size() / 2;
    for (std::size_t i = 0; i < n; ++i) {
        CAPTURE(i);
        CHECK(q[i].rect.x == doctest::Approx(q[n + i].rect.x + 4));
        CHECK(q[i].rect.y == doctest::Approx(q[n + i].rect.y));
    }
    s.patch({.textOutline = wb::TextOutline{3, kRed}});
    const std::vector<Quad> o = s.quads();
    REQUIRE(o.size() == 2 * n);
    for (std::size_t i = 0; i < n; ++i) {
        CAPTURE(i);
        CHECK(contains(o[i].rect, o[n + i].rect));
    }
}

TEST_CASE("hollow text: an outline or a shadow draws with a transparent text colour") {
    Scene s("Hi");
    const std::vector<Quad> fill = s.quads();
    REQUIRE(fill.size() == 2);
    const wb::Color clear{255, 255, 255, 0};
    s.patch({.foreground = clear, .textOutline = wb::TextOutline{2, kRed}});
    std::vector<Quad> q = s.quads();
    REQUIRE(q.size() == 2);  // the outline alone
    const wb::GlyphRun outline = s.variant({2, 0});
    for (std::size_t i = 0; i < 2; ++i) {
        CHECK(q[i].color == kRed.packABGR());
        CHECK(q[i].uv == outline.uv[i]);
        CHECK(contains(q[i].rect, fill[i].rect));
    }
    s.patch({.foreground = clear, .textShadow = wb::TextShadow{{2, 3}, 0, kBlue}});
    q = s.quads();
    REQUIRE(q.size() == 2);  // the shadow alone
    for (std::size_t i = 0; i < 2; ++i) {
        CHECK(q[i].color == kBlue.packABGR());
        CHECK(q[i].rect.x == doctest::Approx(fill[i].rect.x + 2));
    }
    // Opacity still fades what is drawn; nothing at all when every colour is transparent.
    s.patch({.foreground = clear, .textOutline = wb::TextOutline{2, kRed}});
    s.label->setOpacity(0.5f);
    s.frame();
    q = s.quads();
    REQUIRE(q.size() == 2);
    for (const Quad& x : q) CHECK(std::abs(static_cast<int>(x.color >> 24) - 128) <= 1);
    s.label->setOpacity(1.f);
    s.patch({.foreground = clear, .textOutline = wb::TextOutline{2, clear}});
    CHECK(s.quads().empty());
}

TEST_CASE("a transition snaps the outline width and the shadow blur half-way, and animates the colours") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Label"}, {.fontSize = 30, .transitionSeconds = 1.f,
                        .textOutline = wb::TextOutline{1, wb::Color{0, 0, 0, 255}},
                        .textShadow = wb::TextShadow{{0, 0}, 1, wb::Color{0, 0, 0, 255}}});
    t->rule({"Label", "", wb::WidgetState::Hovered},
            {.textOutline = wb::TextOutline{4, wb::Color{200, 0, 0, 255}},
             .textShadow = wb::TextShadow{{4, 4}, 6, wb::Color{0, 0, 200, 255}}});
    ctx.setTheme(t);
    auto& w = ctx.createWindow({.size{400, 100}});
    auto& l = w.root().add<wb::Canvas>().add<wb::Label>("Hi");
    ctx.update(0);
    ctx.render();
    wb::test::setState(l, wb::WidgetState::Hovered);
    std::vector<std::size_t> glyphs;
    std::vector<float> widths, blurs, offsets;
    std::vector<int> reds;
    for (int i = 0; i < 10; ++i) {
        ctx.update(0.1);
        ctx.render();
        glyphs.push_back(fs.cachedGlyphCount());
        widths.push_back(l.style().textOutline->width);
        blurs.push_back(l.style().textShadow->blur);
        offsets.push_back(l.style().textShadow->offset.x);
        reds.push_back(l.style().textOutline->color.r);
    }
    for (std::size_t i = 0; i < widths.size(); ++i) {
        CAPTURE(i);
        CHECK((widths[i] == 1.f || widths[i] == 4.f));
        CHECK((blurs[i] == 1.f || blurs[i] == 6.f));
    }
    CHECK(widths.back() == 4.f);
    CHECK(blurs.back() == 6.f);
    // The colours and the offset animate: values strictly between the ends along the way.
    CHECK(std::any_of(reds.begin(), reds.end(), [](int v) { return v > 0 && v < 200; }));
    CHECK(std::any_of(offsets.begin(), offsets.end(), [](float v) { return v > 0 && v < 4; }));
    // The glyph variants are rasterized once, at the snap, not every frame.
    std::size_t grew = 0;
    for (std::size_t i = 1; i < glyphs.size(); ++i)
        if (glyphs[i] != glyphs[i - 1]) ++grew;
    CHECK(grew <= 1);
}

namespace {

// Whether window 0's last frame drew a glyph quad in `c` (alpha ignored).
bool drewIn(const wb::test::RecordingRenderer& r, const wb::text::FontSystem& fs, wb::Color c) {
    const std::uint32_t rgb = c.packABGR() & 0xFFFFFFu;
    for (const Quad& q : glyphQuads(r, fs))
        if ((q.color & 0xFFFFFFu) == rgb && (q.color >> 24) != 0) return true;
    return false;
}

// A context with the FontSystem and a theme where `type` (part `part`) has a red outline and a
// blue shadow.
struct HudScene {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    wb::text::FontSystem* fs = nullptr;
    wb::Window* win = nullptr;
    HudScene(std::string_view type, std::string_view part) {
        ctx.setRenderer(&r);
        fs = &wb::text::install(ctx);
        auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
        t->rule({std::string(type), "", {}, std::string(part)},
                {.textOutline = wb::TextOutline{2, kRed}, .textShadow = wb::TextShadow{{2, 2}, 1, kBlue}});
        ctx.setTheme(t);
        win = &ctx.createWindow({.size{400, 300}});
    }
    void frame(double dt = 0) {
        ctx.update(dt);
        ctx.render();
    }
    bool decorated() const { return drewIn(r, *fs, kRed) && drewIn(r, *fs, kBlue); }
};

}  // namespace

TEST_CASE("a Counter draws its style's outline and shadow") {
    HudScene s("Counter", "");
    s.win->root().add<wb::Canvas>().add<wb::Counter>(1234);
    s.frame();
    CHECK(s.decorated());
}

TEST_CASE("a TransientLayer draws its style's outline and shadow") {
    HudScene s("TransientLayer", "");
    auto& layer = s.win->root().add<wb::Canvas>().add<wb::TransientLayer>();
    layer.layout().anchors = {0, 0, 1, 1};
    s.frame();
    REQUIRE(layer.spawnNumber(wb::Vec2{100, 100}, 42));
    s.frame(0.05);
    CHECK(s.decorated());
}

TEST_CASE("Compass labels draw their part's outline and shadow") {
    HudScene s("Compass", "label");
    auto& c = s.win->root().add<wb::Canvas>().add<wb::Compass>();
    c.layout().anchors = {0, 0, 1, 1};
    s.frame();
    CHECK(s.decorated());
}

TEST_CASE("a Dialog title draws its part's outline and shadow") {
    HudScene s("Dialog", "title");
    s.win->overlay().add<wb::Dialog>("Decorated title").open();
    s.frame();
    CHECK(s.decorated());
}

TEST_CASE("a TransientLayer kind's font scale scales its outline width") {
    HudScene s("TransientLayer", "");
    auto& layer = s.win->root().add<wb::Canvas>().add<wb::TransientLayer>();
    layer.layout().anchors = {0, 0, 1, 1};
    s.frame();
    const wb::TransientKindId big = layer.addKind({.fontScale = 2});
    const float size = layer.style().fontSize;
    const auto variantUv = [&](float fontSize, float width) {
        const auto run = s.fs->shapeVariantFor("7", {"Inter"}, fontSize, 1, {}, {width, 0});
        REQUIRE(run);
        REQUIRE(run->uv.size() == 1);
        return run->uv[0];
    };
    const auto outlineUvs = [&] {
        std::vector<wb::Rect> out;
        for (const Quad& q : glyphQuads(s.r, *s.fs))
            if (q.color == kRed.packABGR()) out.push_back(q.uv);
        return out;
    };
    SUBCASE("scale 2: twice the width") {
        REQUIRE(layer.spawnNumber(wb::Vec2{100, 100}, 7, big));
        s.frame(0.2);  // past the pop, so the run draws at scale 1
        const std::vector<wb::Rect> uvs = outlineUvs();
        REQUIRE(uvs.size() == 1);
        CHECK(uvs[0] == variantUv(2 * size, 4));
        CHECK(uvs[0] != variantUv(2 * size, 2));
    }
    SUBCASE("scale 1: the style's width") {
        REQUIRE(layer.spawnNumber(wb::Vec2{100, 100}, 7));
        s.frame(0.2);  // past the pop, so the run draws at scale 1
        const std::vector<wb::Rect> uvs = outlineUvs();
        REQUIRE(uvs.size() == 1);
        CHECK(uvs[0] == variantUv(size, 2));
    }
}
