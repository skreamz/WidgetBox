#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "skin_paint.hpp"
#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/render_plan.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"

namespace {

constexpr wb::Color kShape{1, 2, 3, 255};
constexpr wb::Color kRed{200, 0, 0, 255};

// A widget with the parts {"box", "glyph"} whose paintContent draws them through the helpers:
// the box (a skin or fill over `boxRect`, with the fill extent `span`) and the glyph (a mark over
// `glyphRect`, else a solid square in kShape). Counts its measures and arranges.
struct SkinProbe : wb::Widget {
    static constexpr std::array<std::string_view, 2> kParts{"box", "glyph"};
    wb::Rect span{};
    int measures = 0, arranges = 0;
    using Widget::partStyle;
    using Widget::slotStyle;
    std::span<const std::string_view> styleParts() const override { return kParts; }
    std::string_view typeName() const override { return "SkinProbe"; }
    bool focusable() const override { return true; }
    wb::Size measure(wb::Size) override {
        ++measures;
        return {100, 40};
    }
    void arrange(wb::Rect r) override {
        ++arranges;
        Widget::arrange(r);
    }
    wb::Rect boxRect() const { return {bounds().x, bounds().y, 40, 40}; }
    wb::Rect glyphRect() const { return {bounds().x + 50, bounds().y + 10, 20, 20}; }
    void paintContent(wb::Painter& p) override {
        {
            const wb::Style& s = slotStyle(1);
            wb::detail::PartEffects fx(p, *this, 1, boxRect(), s);
            wb::detail::paintSkinOrFill(p, *this, 1, boxRect(), s, 0, span);
        }
        {
            const wb::Style& s = slotStyle(2);
            const wb::Rect g = glyphRect();
            wb::detail::PartEffects fx(p, *this, 2, g, s);
            wb::detail::paintMark(p, *this, 2, g, s, [&] { p.fillRect(g, kShape); });
        }
    }
};

wb::NineSlice nine(std::uint32_t id, wb::Size size = {32, 32}) {
    wb::NineSlice n;
    n.texture = static_cast<wb::TextureId>(id);
    n.textureSize = size;
    return n;
}

wb::TextureId tex(std::uint32_t id) { return static_cast<wb::TextureId>(id); }

std::shared_ptr<wb::Theme> probeTheme() { return std::make_shared<wb::Theme>(*wb::themes::dark()); }

wb::Selector part(std::string_view name, wb::WidgetStates states = {}) {
    return {.type = "SkinProbe", .states = states, .part = std::string(name)};
}

struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{100, 40}});
    std::shared_ptr<wb::Theme> theme = probeTheme();
    SkinProbe& probe = win.root().add<SkinProbe>();
    Fixture() {
        probe.setTheme(theme);
        ctx.update(0);
    }
    const wb::DrawList& paint() { return ctx.paintWindow(win); }
};

// The commands drawing texture `id`, in order.
std::vector<std::size_t> commandsWith(const wb::DrawList& dl, wb::TextureId id) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < dl.commands.size(); ++i)
        if (dl.commands[i].texture == id && dl.commands[i].indexCount > 0) out.push_back(i);
    return out;
}

// The largest vertex alpha of a command (an anti-aliased fringe has alpha 0).
int maxAlpha(const wb::DrawList& dl, std::size_t cmd) {
    const wb::DrawCmd& c = dl.commands[cmd];
    int a = 0;
    for (std::uint32_t i = 0; i < c.indexCount; ++i)
        a = std::max(a, static_cast<int>(dl.vertices[dl.indices[c.indexOffset + i]].color >> 24));
    return a;
}

// The bounding box of a command's vertex positions and of their uvs.
struct Extent {
    wb::Rect pos, uv;
};
Extent extentOf(const wb::DrawList& dl, std::size_t cmd) {
    const wb::DrawCmd& c = dl.commands[cmd];
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
    for (std::uint32_t i = 0; i < c.indexCount; ++i) {
        const wb::Vertex& v = dl.vertices[dl.indices[c.indexOffset + i]];
        x0 = std::min(x0, v.pos.x);
        y0 = std::min(y0, v.pos.y);
        x1 = std::max(x1, v.pos.x);
        y1 = std::max(y1, v.pos.y);
        u0 = std::min(u0, v.uv.x);
        v0 = std::min(v0, v.uv.y);
        u1 = std::max(u1, v.uv.x);
        v1 = std::max(v1, v.uv.y);
    }
    return {{x0, y0, x1 - x0, y1 - y0}, {u0, v0, u1 - u0, v1 - v0}};
}

// Whether some vertex has the colour's RGB (any alpha).
bool hasRgb(const wb::DrawList& dl, wb::Color c) {
    const std::uint32_t rgb = c.packABGR() & 0x00ffffffu;
    return std::ranges::any_of(dl.vertices, [&](const wb::Vertex& v) { return (v.color & 0x00ffffffu) == rgb; });
}

bool hasTextured(const wb::DrawList& dl) {
    return std::ranges::any_of(dl.commands, [](const wb::DrawCmd& c) {
        return c.effect == wb::Effect::Textured && c.indexCount > 0;
    });
}

wb::PartSkin skinOf(std::uint32_t id) { return {.skin = nine(id)}; }

}  // namespace

TEST_CASE("a code skin wins over the theme and nullopt restores it") {
    Fixture f;
    f.theme->rule(part("box"), {.skin = nine(50)});
    f.ctx.update(0);
    REQUIRE(f.probe.partStyle(0).skin);
    CHECK(f.probe.partStyle(0).skin->texture == tex(50));
    CHECK(commandsWith(f.paint(), tex(50)).size() == 1);

    f.probe.setSkin("box", {}, skinOf(60));
    REQUIRE(f.probe.partStyle(0).skin);
    CHECK(f.probe.partStyle(0).skin->texture == tex(60));
    CHECK(&f.probe.slotStyle(1) == &f.probe.partStyle(0));
    CHECK(&f.probe.slotStyle(0) == &f.probe.style());
    const wb::DrawList& dl = f.paint();
    CHECK(commandsWith(dl, tex(60)).size() == 1);
    CHECK(commandsWith(dl, tex(50)).empty());

    f.probe.setSkin("box", {}, std::nullopt);
    CHECK(f.probe.partStyle(0).skin->texture == tex(50));
    CHECK(commandsWith(f.paint(), tex(50)).size() == 1);

    // The widget's own skin, and clearSkins.
    f.probe.setSkin(skinOf(61));
    REQUIRE(f.probe.style().skin);
    CHECK(f.probe.style().skin->texture == tex(61));
    f.probe.setSkin("box", {}, skinOf(62));
    f.probe.clearSkins();
    CHECK_FALSE(f.probe.style().skin);
    CHECK(f.probe.partStyle(0).skin->texture == tex(50));
}

TEST_CASE("a per-state code skin applies only in its state in specificity order") {
    Fixture f;
    f.theme->rule(part("box"), {.skin = nine(50)});
    f.ctx.update(0);
    // The more specific entry first: the order is by state count, not by when it was set.
    f.probe.setSkin("box", wb::WidgetState::Hovered | wb::WidgetState::Pressed, skinOf(62));
    f.probe.setSkin("box", wb::WidgetState::Hovered, skinOf(61));
    CHECK(f.probe.partStyle(0).skin->texture == tex(50));

    wb::test::setState(f.probe, wb::WidgetState::Hovered | wb::WidgetState::Pressed);
    f.ctx.update(0);
    CHECK(f.probe.partStyle(0).skin->texture == tex(62));
    wb::test::setState(f.probe, wb::WidgetState::Hovered);
    f.ctx.update(0);
    CHECK(f.probe.partStyle(0).skin->texture == tex(61));
    wb::test::setState(f.probe, wb::WidgetState::Pressed);
    f.ctx.update(0);
    CHECK(f.probe.partStyle(0).skin->texture == tex(50));
    wb::test::setState(f.probe, wb::WidgetState::Normal);
    f.ctx.update(0);
    CHECK(f.probe.partStyle(0).skin->texture == tex(50));

    // Ties go in first-set order: the later entry applies over the earlier one. Replacing an
    // entry (Hovered, set above) keeps its place.
    f.probe.setSkin("box", wb::WidgetState::Pressed, wb::PartSkin{.skinTint = wb::Color{1, 1, 1, 255}});
    f.probe.setSkin("box", wb::WidgetState::Hovered, wb::PartSkin{.skinTint = wb::Color{2, 2, 2, 255}});
    wb::test::setState(f.probe, wb::WidgetState::Hovered | wb::WidgetState::Pressed);
    f.ctx.update(0);
    // The Hovered entry was first set before the Pressed one, so Pressed applies over it.
    CHECK(f.probe.partStyle(0).skinTint == wb::Color{1, 1, 1, 255});
    CHECK(f.probe.partStyle(0).skin->texture == tex(62));
}

TEST_CASE("setSkin on an unknown part is ignored") {
    Fixture f;
    const wb::Style box = f.probe.partStyle(0), glyph = f.probe.partStyle(1), self = f.probe.style();
    wb::test::clearRedraw(f.ctx);
    f.probe.setSkin("nope", {}, skinOf(60));
    f.probe.setSkin("Box", wb::WidgetState::Hovered, skinOf(60));
    CHECK_FALSE(wb::TestAccess::hasVisual(f.probe));
    CHECK_FALSE(f.ctx.needsRedraw());
    CHECK(f.probe.partStyle(0) == box);
    CHECK(f.probe.partStyle(1) == glyph);
    CHECK(f.probe.style() == self);
}

TEST_CASE("setSkin repaints and never relayouts") {
    Fixture f;
    f.paint();
    f.ctx.update(0);
    const int measures = f.probe.measures, arranges = f.probe.arranges;
    wb::test::clearRedraw(f.ctx);
    f.probe.setSkin("glyph", {}, wb::PartSkin{.mark = nine(70), .effects = wb::Effects{.isolate = true}});
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    CHECK(commandsWith(f.paint(), tex(70)).size() == 1);
    f.ctx.update(0);
    CHECK(f.probe.measures == measures);
    CHECK(f.probe.arranges == arranges);
    // Setting the same entry again changes nothing.
    wb::test::clearRedraw(f.ctx);
    f.probe.setSkin("glyph", {}, wb::PartSkin{.mark = nine(70), .effects = wb::Effects{.isolate = true}});
    CHECK_FALSE(f.ctx.needsRedraw());
    f.probe.clearSkins();
    CHECK(f.ctx.needsRedraw());
    f.ctx.update(0);
    CHECK(f.probe.measures == measures);
    CHECK(f.probe.arranges == arranges);
}

TEST_CASE("a theme hot reload keeps code skins on top") {
    Fixture f;
    f.theme->rule(part("box"), {.skin = nine(50)});
    f.ctx.update(0);
    f.probe.setSkin("box", {}, skinOf(60));
    wb::Theme reloaded(*wb::themes::dark());
    reloaded.rule(part("box"), {.skin = nine(55)});
    reloaded.rule(part("glyph"), {.mark = nine(56)});
    f.theme->assign(reloaded);
    f.ctx.update(0);
    CHECK(f.probe.partStyle(0).skin->texture == tex(60));
    REQUIRE(f.probe.partStyle(1).mark);
    CHECK(f.probe.partStyle(1).mark->texture == tex(56));
    f.probe.setSkin("box", {}, std::nullopt);
    CHECK(f.probe.partStyle(0).skin->texture == tex(55));
}

TEST_CASE("a hover skin cross-fades over the transition") {
    Fixture f;
    f.theme->rule(part("box"), {.skin = nine(50), .transitionSeconds = 0.2f});
    f.theme->rule(part("box", wb::WidgetState::Hovered), {.skin = nine(51)});
    f.ctx.update(0);
    wb::test::setState(f.probe, wb::WidgetState::Hovered);
    f.ctx.update(0);
    f.ctx.update(0.1f);
    const wb::DrawList& dl = f.paint();
    const auto old = commandsWith(dl, tex(50)), now = commandsWith(dl, tex(51));
    REQUIRE(old.size() == 1);
    REQUIRE(now.size() == 1);
    CHECK(old[0] < now[0]);
    CHECK(maxAlpha(dl, old[0]) == 255);
    CHECK(maxAlpha(dl, now[0]) == doctest::Approx(128).epsilon(0.01));
    // At the end only the new skin draws, at full opacity.
    f.ctx.update(0.2f);
    const wb::DrawList& done = f.paint();
    CHECK(commandsWith(done, tex(50)).empty());
    REQUIRE(commandsWith(done, tex(51)).size() == 1);
    CHECK(maxAlpha(done, commandsWith(done, tex(51))[0]) == 255);
}

TEST_CASE("a skin to plain fill transition draws the fill over the old skin") {
    Fixture f;
    f.theme->rule(part("box"), {.background = kRed, .skin = nine(50), .transitionSeconds = 0.2f});
    f.theme->rule(part("box", wb::WidgetState::Hovered), {.clearSkin = true});
    f.ctx.update(0);
    wb::test::setState(f.probe, wb::WidgetState::Hovered);
    f.ctx.update(0);
    f.ctx.update(0.1f);
    const wb::DrawList& dl = f.paint();
    const auto old = commandsWith(dl, tex(50));
    REQUIRE(old.size() == 1);
    CHECK(maxAlpha(dl, old[0]) == 255);
    // The fill follows the old skin, at the mix (its command may hold other solid shapes).
    int fillAlpha = 0;
    for (std::size_t i = old[0] + 1; i < dl.commands.size(); ++i) {
        const wb::DrawCmd& c = dl.commands[i];
        for (std::uint32_t k = 0; k < c.indexCount; ++k) {
            const std::uint32_t col = dl.vertices[dl.indices[c.indexOffset + k]].color;
            if ((col & 0x00ffffffu) == (kRed.packABGR() & 0x00ffffffu))
                fillAlpha = std::max(fillAlpha, static_cast<int>(col >> 24));
        }
    }
    CHECK(fillAlpha == doctest::Approx(128).epsilon(0.01));
}

TEST_CASE("a skin to no skin transition over a transparent background fades the old skin out") {
    Fixture f;
    f.theme->rule(part("box"), {.background = wb::Color{0, 0, 0, 0}, .skin = nine(50), .transitionSeconds = 0.2f});
    f.theme->rule(part("box", wb::WidgetState::Hovered), {.clearSkin = true});
    f.ctx.update(0);
    wb::test::setState(f.probe, wb::WidgetState::Hovered);
    f.ctx.update(0);
    f.ctx.update(0.1f);
    const wb::DrawList& dl = f.paint();
    const auto old = commandsWith(dl, tex(50));
    REQUIRE(old.size() == 1);
    CHECK(maxAlpha(dl, old[0]) == doctest::Approx(128).epsilon(0.01));
    f.ctx.update(0.2f);
    CHECK(commandsWith(f.paint(), tex(50)).empty());
}

TEST_CASE("the skin tint multiplies the vertex colour") {
    Fixture f;
    const wb::Color tint{255, 128, 64, 200};
    f.probe.setSkin("box", {}, wb::PartSkin{.skin = nine(50), .skinTint = tint});
    const wb::DrawList& dl = f.paint();
    const auto cmds = commandsWith(dl, tex(50));
    REQUIRE(cmds.size() == 1);
    const wb::DrawCmd& c = dl.commands[cmds[0]];
    for (std::uint32_t i = 0; i < c.indexCount; ++i)
        CHECK(dl.vertices[dl.indices[c.indexOffset + i]].color == tint.packABGR());
}

TEST_CASE("a reveal fill draws the whole skin clipped to the span") {
    Fixture f;
    f.probe.span = {f.probe.bounds().x, f.probe.bounds().y, 10, 40};
    f.probe.setSkin("box", {}, wb::PartSkin{.skin = nine(50), .skinFit = wb::SkinFit::Reveal});
    const wb::DrawList& dl = f.paint();
    const auto cmds = commandsWith(dl, tex(50));
    REQUIRE(cmds.size() == 1);
    const Extent e = extentOf(dl, cmds[0]);
    CHECK(e.pos.w == 40);
    CHECK(e.pos.h == 40);
    const wb::Rect clip = dl.commands[cmds[0]].clip;
    CHECK(clip.x == f.probe.span.x);
    CHECK(clip.w == 10);
    // The glyph's square, drawn after it, has the whole window's clip again (popClip restored it).
    bool shapeSeen = false;
    for (std::size_t i = cmds[0] + 1; i < dl.commands.size(); ++i) {
        const wb::DrawCmd& c = dl.commands[i];
        for (std::uint32_t k = 0; k < c.indexCount; ++k)
            if ((dl.vertices[dl.indices[c.indexOffset + k]].color & 0x00ffffffu) == (kShape.packABGR() & 0x00ffffffu)) {
                shapeSeen = true;
                CHECK(c.clip == wb::Rect{0, 0, 100, 40});
                break;
            }
    }
    CHECK(shapeSeen);
}

TEST_CASE("a stretch fill lays the skin over the span") {
    Fixture f;
    f.probe.span = {f.probe.bounds().x, f.probe.bounds().y, 10, 40};
    f.probe.setSkin("box", {}, skinOf(50));
    const wb::DrawList& dl = f.paint();
    const auto cmds = commandsWith(dl, tex(50));
    REQUIRE(cmds.size() == 1);
    const Extent e = extentOf(dl, cmds[0]);
    CHECK(e.pos.x == f.probe.span.x);
    CHECK(e.pos.w == 10);
    CHECK(e.pos.h == 40);
    CHECK(dl.commands[cmds[0]].clip.w == 100);
    // The fill fallback takes the span too.
    f.probe.setSkin("box", {}, wb::PartSkin{.clearSkin = true});
    f.theme->rule(part("box"), {.background = kRed});
    f.ctx.update(0);
    const wb::DrawList& fill = f.paint();
    float maxX = 0;
    for (const wb::Vertex& v : fill.vertices)
        if ((v.color & 0x00ffffffu) == (kRed.packABGR() & 0x00ffffffu)) maxX = std::max(maxX, v.pos.x);
    CHECK(maxX == f.probe.span.x + 10);
}

TEST_CASE("a mark image replaces the shape and the shape returns without one") {
    Fixture f;
    CHECK(hasRgb(f.paint(), kShape));
    f.probe.setSkin("glyph", {}, wb::PartSkin{.mark = nine(70), .markTint = wb::Color{10, 20, 30, 255}});
    const wb::DrawList& dl = f.paint();
    CHECK_FALSE(hasRgb(dl, kShape));
    const auto cmds = commandsWith(dl, tex(70));
    REQUIRE(cmds.size() == 1);
    const Extent e = extentOf(dl, cmds[0]);
    const wb::Rect g = f.probe.glyphRect();
    CHECK(e.pos.x == g.x);
    CHECK(e.pos.y == g.y);
    CHECK(e.pos.w == g.w);
    CHECK(e.pos.h == g.h);
    CHECK(hasRgb(dl, {10, 20, 30, 255}));
    f.probe.setSkin("glyph", {}, std::nullopt);
    const wb::DrawList& back = f.paint();
    CHECK(hasRgb(back, kShape));
    CHECK(commandsWith(back, tex(70)).empty());
}

TEST_CASE("markBox is the smallest square holding the shape with the same centre") {
    const wb::Rect r = wb::detail::markBox({10, 20, 8, 4});
    CHECK(r.x == 10);
    CHECK(r.y == 18);
    CHECK(r.w == 8);
    CHECK(r.h == 8);
    const wb::Rect t = wb::detail::markBox({0, 0, 2, 6});
    CHECK(t.x == -2);
    CHECK(t.y == 0);
    CHECK(t.w == 6);
    CHECK(t.h == 6);
}

TEST_CASE("a focus ring skin replaces the stroke") {
    Fixture f;
    const wb::Color ring{9, 8, 7, 255};
    f.theme->rule({.type = "SkinProbe"}, {.focusRing = wb::FocusRing{ring, 2, 1}});
    f.probe.setSkin(wb::PartSkin{.focusRingSkin = nine(80)});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Tab, true, false, {}});
    f.ctx.update(0);
    REQUIRE(f.probe.hasFocus());
    REQUIRE(f.win.focusVisible());
    const wb::DrawList& dl = f.paint();
    const auto cmds = commandsWith(dl, tex(80));
    REQUIRE(cmds.size() == 1);
    const Extent e = extentOf(dl, cmds[0]);
    const wb::Rect b = f.probe.bounds();
    CHECK(e.pos.x == b.x - 3);
    CHECK(e.pos.y == b.y - 3);
    CHECK(e.pos.w == b.w + 6);
    CHECK(e.pos.h == b.h + 6);
    CHECK_FALSE(hasRgb(dl, ring));
    // Without the ring skin the stroke returns.
    f.probe.clearSkins();
    const wb::DrawList& stroke = f.paint();
    CHECK(hasRgb(stroke, ring));
    CHECK(commandsWith(stroke, tex(80)).empty());
}

TEST_CASE("a named skin draws its resolved texture and region-relative sub-rect") {
    Fixture f;
    f.ctx.setTextureResolver([](std::string_view name) -> std::optional<wb::TextureRef> {
        if (name != "atlas") return std::nullopt;
        return wb::TextureRef{tex(90), {64, 64}, {16, 16, 32, 32}, 1};
    });
    wb::NineSlice n;
    n.name = f.ctx.textureName("atlas");
    n.region = {4, 4, 8, 8};
    f.probe.setSkin("box", {}, wb::PartSkin{.skin = n});
    f.ctx.update(0);
    const wb::DrawList& dl = f.paint();
    auto cmds = commandsWith(dl, tex(90));
    REQUIRE(cmds.size() == 1);
    // The region-relative sub-rect: texels 20..28 of 64 (inset by at most half a texel, as the
    // region is scaled and lies inside the texture).
    Extent e = extentOf(dl, cmds[0]);
    CHECK(e.uv.x >= 20.f / 64 - 1e-6f);
    CHECK(e.uv.x <= 20.5f / 64 + 1e-6f);
    CHECK(e.uv.x + e.uv.w >= 27.5f / 64 - 1e-6f);
    CHECK(e.uv.x + e.uv.w <= 28.f / 64 + 1e-6f);
    CHECK(e.uv.y >= 20.f / 64 - 1e-6f);
    CHECK(e.uv.y + e.uv.h <= 28.f / 64 + 1e-6f);

    // No region: the resolved region itself (texels 16..48).
    n.region = {};
    f.probe.setSkin("box", {}, wb::PartSkin{.skin = n});
    const wb::DrawList& whole = f.paint();
    cmds = commandsWith(whole, tex(90));
    REQUIRE(cmds.size() == 1);
    e = extentOf(whole, cmds[0]);
    CHECK(e.uv.x >= 16.f / 64 - 1e-6f);
    CHECK(e.uv.x <= 16.5f / 64 + 1e-6f);
    CHECK(e.uv.x + e.uv.w >= 47.5f / 64 - 1e-6f);
    CHECK(e.uv.x + e.uv.w <= 48.f / 64 + 1e-6f);
}

TEST_CASE("a named skin's relative region is clamped to the resolved region") {
    Fixture f;
    f.ctx.setTextureResolver([](std::string_view) -> std::optional<wb::TextureRef> {
        return wb::TextureRef{tex(92), {64, 64}, {16, 16, 16, 16}, 1};
    });
    wb::NineSlice n;
    n.name = f.ctx.textureName("entry");
    n.region = {8, 8, 32, 32};  // texels 24..56: past the entry's 16..32, into its neighbours
    f.probe.setSkin("box", {}, wb::PartSkin{.skin = n});
    f.ctx.update(0);
    const wb::DrawList& dl = f.paint();
    const auto cmds = commandsWith(dl, tex(92));
    REQUIRE(cmds.size() == 1);
    const Extent e = extentOf(dl, cmds[0]);
    // Texels 24..32 (inset by at most half a texel: the edges lie inside the texture).
    CHECK(e.uv.x >= 24.f / 64 - 1e-6f);
    CHECK(e.uv.y >= 24.f / 64 - 1e-6f);
    CHECK(e.uv.x + e.uv.w <= 32.f / 64 + 1e-6f);
    CHECK(e.uv.y + e.uv.h <= 32.f / 64 + 1e-6f);
    CHECK(e.uv.x + e.uv.w >= 31.5f / 64 - 1e-6f);

}

TEST_CASE("setSkin in a state signal handler keeps that state's transition and triggers") {
    Fixture f;
    auto a = std::make_shared<wb::Animation>();
    a->name = "lift";
    a->tracks = {{.property = wb::AnimProperty::TranslateY, .duration = 1,
                  .keys = {wb::AnimationKey{.at = 0, .value = 3}, wb::AnimationKey{.at = 1, .value = 3}}}};
    f.theme->rule({.type = "SkinProbe", .states = wb::WidgetState::Focused}, {.onEnter = a});
    f.theme->rule(part("box"), {.background = kRed, .transitionSeconds = 1.f, .transitionEase = wb::Ease::Linear});
    f.theme->rule(part("box", wb::WidgetState::Focused), {.background = wb::Color{0, 0, 200, 255}});
    f.ctx.update(0);
    int calls = 0;
    f.probe.focused.connect([&] {
        ++calls;
        f.probe.setSkin("glyph", {}, wb::PartSkin{.mark = nine(70)});
    });
    const auto started = f.ctx.animator().stats().instancesStarted;
    f.probe.focus();
    REQUIRE(calls == 1);
    REQUIRE(f.probe.partStyle(1).mark);  // the skin applies at once
    CHECK(f.probe.partStyle(0).background == kRed);  // the state change waits for the update
    f.ctx.update(0);
    CHECK(f.ctx.animator().stats().instancesStarted == started + 1);
    CHECK(f.probe.renderTransform().translate.y == 3);
    f.ctx.update(0.5f);
    CHECK(f.probe.partStyle(0).background == wb::lerp(kRed, wb::Color{0, 0, 200, 255}, 0.5f));
}

TEST_CASE("setSkin during a running transition retargets it without cutting it short") {
    Fixture f;
    f.theme->rule(part("box"), {.background = kRed, .transitionSeconds = 1.f, .transitionEase = wb::Ease::Linear});
    f.theme->rule(part("box", wb::WidgetState::Hovered), {.background = wb::Color{0, 0, 200, 255}});
    f.ctx.update(0);
    wb::test::setState(f.probe, wb::WidgetState::Hovered);
    f.ctx.update(0);
    f.ctx.update(0.25f);
    f.probe.setSkin("box", wb::WidgetState::Hovered, wb::PartSkin{.skinTint = wb::Color{0, 255, 0, 255}});
    f.ctx.update(0.25f);
    // Half way, as before the setSkin, now toward the new target too.
    CHECK(f.probe.partStyle(0).background == wb::lerp(kRed, wb::Color{0, 0, 200, 255}, 0.5f));
    CHECK(f.probe.partStyle(0).skinTint == wb::lerp(wb::Color{255, 255, 255, 255}, wb::Color{0, 255, 0, 255}, 0.5f));
    f.ctx.update(0.5f);
    CHECK(f.probe.partStyle(0).background == wb::Color{0, 0, 200, 255});
    CHECK(f.probe.partStyle(0).skinTint == wb::Color{0, 255, 0, 255});
}

TEST_CASE("a named skin whose region exceeds the resolved texture is clamped at paint") {
    // sanitize skips the texture-size clamps while a name is set; paint sanitises again once
    // the name resolves to a size.
    Fixture f;
    f.ctx.setTextureResolver([](std::string_view) -> std::optional<wb::TextureRef> {
        return wb::TextureRef{tex(91), {64, 64}, {}, 1};
    });
    wb::NineSlice n;
    n.name = f.ctx.textureName("sheet");
    n.region = {48, 48, 32, 32};
    n.slice = {20, 20, 20, 20};
    f.probe.setSkin("box", {}, wb::PartSkin{.skin = n});
    REQUIRE(f.probe.partStyle(0).skin);
    CHECK(f.probe.partStyle(0).skin->region.w == 32);  // unclamped while named
    f.ctx.update(0);
    const wb::DrawList& dl = f.paint();
    const auto cmds = commandsWith(dl, tex(91));
    REQUIRE_FALSE(cmds.empty());
    float u1 = 0, v1 = 0, u0 = 1, v0 = 1;
    for (std::size_t c : cmds) {
        const Extent e = extentOf(dl, c);
        u0 = std::min(u0, e.uv.x);
        v0 = std::min(v0, e.uv.y);
        u1 = std::max(u1, e.uv.x + e.uv.w);
        v1 = std::max(v1, e.uv.y + e.uv.h);
    }
    CHECK(u1 == 1.f);  // 48 + 16: the texture's edge, not 80
    CHECK(v1 == 1.f);
    CHECK(u0 >= 48.f / 64 - 1e-6f);
    CHECK(v0 >= 48.f / 64 - 1e-6f);
}

TEST_CASE("an unresolved named skin draws nothing and no fallback") {
    Fixture f;
    f.ctx.setTextureResolver([](std::string_view) -> std::optional<wb::TextureRef> { return std::nullopt; });
    f.theme->rule(part("box"), {.background = kRed});
    f.ctx.update(0);
    CHECK(hasRgb(f.paint(), kRed));
    wb::NineSlice n;
    n.name = f.ctx.textureName("missing");
    f.probe.setSkin("box", {}, wb::PartSkin{.skin = n});
    f.ctx.update(0);
    const wb::DrawList& dl = f.paint();
    CHECK_FALSE(hasRgb(dl, kRed));
    CHECK_FALSE(hasTextured(dl));
}

TEST_CASE("a destroyed skin texture draws nothing") {
    Fixture f;
    std::vector<std::byte> px(2 * 2 * 4, std::byte{255});
    const wb::TextureId id = f.ctx.createTexture({2, 2, wb::PixelFormat::RGBA8}, px);
    REQUIRE(id != wb::TextureId::Invalid);
    f.probe.setSkin("box", {}, wb::PartSkin{.skin = nine(static_cast<std::uint32_t>(id), {2, 2})});
    f.ctx.update(0);
    auto formatOf = [&](wb::TextureId t) -> std::optional<wb::PixelFormat> {
        try {
            (void)wb::TestAccess::texturePixels(f.ctx, t);
            return wb::PixelFormat::RGBA8;
        } catch (const std::out_of_range&) {
            return std::nullopt;
        }
    };
    auto planned = [&](const wb::DrawList& dl) {
        std::vector<wb::detail::PlannedDraw> out;
        wb::detail::planDraws(dl, 100, 40, wb::detail::OutputMode::Encoded, 1, formatOf, out);
        return static_cast<std::size_t>(std::ranges::count_if(out, [&](const auto& d) { return d.texture == id; }));
    };
    CHECK(planned(f.paint()) == 1);
    f.ctx.destroyTexture(id);
    f.ctx.update(0);
    const wb::DrawList& dl = f.paint();
    CHECK(planned(dl) == 0);
}

TEST_CASE("part effects draw the part through its own layer") {
    Fixture f;
    f.theme->rule(part("glyph"), {.spread = wb::SpreadEffect{.radius = 4}});
    f.ctx.update(0);
    const wb::DrawList& dl = f.paint();
    const std::uint64_t key = wb::detail::partLayerKey(f.probe.serial(), 2);
    CHECK(key == ((std::uint64_t{2} << 56) | f.probe.serial()));
    CHECK(std::ranges::count_if(dl.layers, [&](const wb::DrawLayer& l) { return l.key == key; }) == 1);
    // The box has no effects: no layer of its own.
    const std::uint64_t boxKey = wb::detail::partLayerKey(f.probe.serial(), 1);
    CHECK(std::ranges::none_of(dl.layers, [&](const wb::DrawLayer& l) { return l.key == boxKey; }));
    // A code skin's effects set the part's whole effects (a layer needs content: the box fills).
    f.theme->rule(part("box"), {.background = kRed});
    f.ctx.update(0);
    f.probe.setSkin("box", {}, wb::PartSkin{.effects = wb::Effects{.spread = wb::SpreadEffect{.radius = 2}}});
    f.probe.setSkin("glyph", {}, wb::PartSkin{.effects = wb::Effects{}});
    const wb::DrawList& again = f.paint();
    CHECK(std::ranges::count_if(again.layers, [&](const wb::DrawLayer& l) { return l.key == boxKey; }) == 1);
    CHECK(std::ranges::none_of(again.layers, [&](const wb::DrawLayer& l) { return l.key == key; }));
}

TEST_CASE("inkBounds grows by the largest part effect reach") {
    Fixture f;
    const wb::Rect b = f.probe.bounds();
    CHECK(f.probe.inkBounds() == b);
    const wb::SpreadEffect small{.radius = 2}, large{.radius = 6};
    f.theme->rule(part("box"), {.spread = small});
    f.theme->rule(part("glyph"), {.spread = large});
    f.ctx.update(0);
    const float reach = wb::detail::spreadReach(large);
    REQUIRE(reach > wb::detail::spreadReach(small));
    const wb::Rect ink = f.probe.inkBounds();
    CHECK(ink.x == doctest::Approx(b.x - reach));
    CHECK(ink.y == doctest::Approx(b.y - reach));
    CHECK(ink.w == doctest::Approx(b.w + 2 * reach));
    CHECK(ink.h == doctest::Approx(b.h + 2 * reach));
}
