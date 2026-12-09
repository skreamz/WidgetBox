#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"

namespace {

constexpr float kCell = 16;

// A widget drawn by Widget::paint (its own skin, slot 0) that counts its measures and arranges.
struct Flip : wb::Widget {
    int measures = 0, arranges = 0;
    std::string_view typeName() const override { return "Flip"; }
    wb::Size measure(wb::Size) override {
        ++measures;
        return {64, 32};
    }
    void arrange(wb::Rect r) override {
        ++arranges;
        Widget::arrange(r);
    }
};

wb::TextureId tex(std::uint32_t id) { return static_cast<wb::TextureId>(id); }

// A one-row sheet of `count` 16x16 frames in texture `id`.
wb::NineSlice sheet(std::uint32_t id, std::uint16_t count, float fps = 12, bool loop = true) {
    wb::NineSlice n;
    n.texture = tex(id);
    n.textureSize = {kCell * count, kCell};
    n.region = {0, 0, kCell, kCell};
    n.frames = {.count = count, .fps = fps, .loop = loop};
    return n;
}

wb::PartSkin skinOf(const wb::NineSlice& n) { return {.skin = n}; }

// The first non-empty command drawing texture `id`, or nullopt.
std::optional<std::size_t> commandWith(const wb::DrawList& dl, wb::TextureId id) {
    for (std::size_t i = 0; i < dl.commands.size(); ++i)
        if (dl.commands[i].texture == id && dl.commands[i].indexCount > 0) return i;
    return std::nullopt;
}

// The smallest u among a command's vertices, in texels of a texture `texW` wide.
float minTexelX(const wb::DrawList& dl, std::size_t cmd, float texW) {
    const wb::DrawCmd& c = dl.commands[cmd];
    float u = 1e9f;
    for (std::uint32_t i = 0; i < c.indexCount; ++i) u = std::min(u, dl.vertices[dl.indices[c.indexOffset + i]].uv.x);
    return u * texW;
}

float maxTexelX(const wb::DrawList& dl, std::size_t cmd, float texW) {
    const wb::DrawCmd& c = dl.commands[cmd];
    float u = -1e9f;
    for (std::uint32_t i = 0; i < c.indexCount; ++i) u = std::max(u, dl.vertices[dl.indices[c.indexOffset + i]].uv.x);
    return u * texW;
}

// The frame of a one-row sheet of 16-texel cells that texture `id` is drawn at (its uvs are inset
// by at most half a texel), or -1 when it is not drawn.
int frameShown(const wb::DrawList& dl, wb::TextureId id, float texW) {
    const std::optional<std::size_t> c = commandWith(dl, id);
    if (!c) return -1;
    return static_cast<int>(std::floor(minTexelX(dl, *c, texW) / kCell));
}

// The packed colour of the first vertex of texture `id`'s command.
std::uint32_t vertexColor(const wb::DrawList& dl, wb::TextureId id) {
    const std::optional<std::size_t> c = commandWith(dl, id);
    if (!c) return 0;
    const wb::DrawCmd& cmd = dl.commands[*c];
    return dl.vertices[dl.indices[cmd.indexOffset]].color;
}

struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{64, 32}});
    Flip& flip = win.root().add<Flip>();
    Fixture() {
        flip.setTheme(std::make_shared<wb::Theme>(*wb::themes::dark()));
        ctx.update(0);
    }
    const wb::DrawList& paint() { return ctx.paintWindow(win); }
    // One frame: an update of dt, whether it asked for a redraw, then a paint.
    bool frame(double dt) {
        wb::test::clearRedraw(ctx);
        ctx.update(dt);
        const bool redraw = ctx.needsRedraw();
        paint();
        return redraw;
    }
    int shown(std::uint32_t id, std::uint16_t count) { return frameShown(paint(), tex(id), kCell * count); }
};

}  // namespace

TEST_CASE("a looping flipbook shows the frame for the time since its skin became current") {
    Fixture f;
    f.flip.setSkin("", wb::WidgetState::Hovered, skinOf(sheet(10, 8)));
    f.ctx.update(1.0);
    CHECK(f.ctx.time() == 1.0);
    CHECK(f.shown(10, 8) == -1);
    wb::test::setState(f.flip, wb::WidgetState::Hovered);
    f.ctx.update(0);
    CHECK(f.shown(10, 8) == 0);
    f.ctx.update(0.25);
    CHECK(f.shown(10, 8) == 3);
    // It loops: 0.75 s later is frame 12 mod 8.
    f.ctx.update(0.75);
    CHECK(f.shown(10, 8) == 4);
}

TEST_CASE("a one-shot pressed skin plays once and holds") {
    Fixture f;
    f.flip.setSkin("", wb::WidgetState::Pressed, skinOf(sheet(11, 4, 12, false)));
    f.ctx.update(0.5);
    wb::test::setState(f.flip, wb::WidgetState::Pressed);
    f.ctx.update(0);
    CHECK(f.shown(11, 4) == 0);
    f.ctx.update(1.0 / 6);
    CHECK(f.shown(11, 4) == 2);
    f.ctx.update(1.0 / 12);
    CHECK(f.shown(11, 4) == 3);
    f.ctx.update(10);
    CHECK(f.shown(11, 4) == 3);
}

TEST_CASE("re-entering the pressed state restarts a one-shot") {
    Fixture f;
    f.flip.setSkin("", wb::WidgetState::Pressed, skinOf(sheet(12, 4, 12, false)));
    wb::test::setState(f.flip, wb::WidgetState::Pressed);
    f.ctx.update(0);
    f.ctx.update(2);
    CHECK(f.shown(12, 4) == 3);
    wb::test::setState(f.flip, wb::WidgetState::Normal);
    f.ctx.update(0.1);
    CHECK(f.shown(12, 4) == -1);
    wb::test::setState(f.flip, wb::WidgetState::Pressed);
    f.ctx.update(0.1);
    CHECK(f.shown(12, 4) == 0);
    f.ctx.update(1.0 / 12);
    CHECK(f.shown(12, 4) == 1);
}

TEST_CASE("the same skin across a state change keeps its clock") {
    Fixture f;
    f.flip.setSkin("", {}, skinOf(sheet(13, 8)));
    // Hovered changes only the tint: the image is the same, so its clock runs on.
    f.flip.setSkin("", wb::WidgetState::Hovered, wb::PartSkin{.skinTint = wb::Color{200, 200, 200, 255}});
    f.ctx.update(0.25);
    CHECK(f.shown(13, 8) == 3);
    wb::test::setState(f.flip, wb::WidgetState::Hovered);
    f.ctx.update(0);
    CHECK(f.flip.style().skinTint == wb::Color{200, 200, 200, 255});
    CHECK(f.shown(13, 8) == 3);
    f.ctx.update(0.25);
    CHECK(f.shown(13, 8) == 6);

    // Changed frames are a changed image: the clock restarts.
    wb::NineSlice faster = sheet(13, 8, 24);
    f.flip.setSkin("", {}, skinOf(faster));
    CHECK(f.shown(13, 8) == 0);
}

TEST_CASE("a cross-faded outgoing flipbook holds the frame it showed when the transition began") {
    Fixture f;
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({.type = "Flip"}, {.transitionSeconds = 1});
    f.flip.setTheme(theme);
    f.flip.setSkin("", {}, skinOf(sheet(27, 8)));
    f.flip.setSkin("", wb::WidgetState::Hovered, skinOf(sheet(28, 8)));
    f.ctx.update(0.25);
    CHECK(f.shown(27, 8) == 3);
    wb::test::setState(f.flip, wb::WidgetState::Hovered);
    f.ctx.update(0);
    f.ctx.update(0.25);
    REQUIRE(f.flip.style().skinMix < 1.f);
    REQUIRE(f.flip.style().skinFrom);
    // The outgoing sheet holds frame 3; the incoming one runs on its own clock.
    CHECK(f.shown(27, 8) == 3);
    CHECK(f.shown(28, 8) == 3);
    f.ctx.update(0.25);
    CHECK(f.shown(27, 8) == 3);
    CHECK(f.shown(28, 8) == 6);
}

TEST_CASE("a flipbook requests one redraw per frame change") {
    Fixture f;
    f.flip.setSkin(skinOf(sheet(14, 4)));
    f.ctx.update(0);
    f.paint();
    int redraws = 0;
    for (int i = 0; i < 60; ++i) redraws += f.frame(1.0 / 60) ? 1 : 0;
    CHECK(redraws == 12);
    CHECK(f.shown(14, 4) == 0);  // 12 frames of a 4-frame loop
}

TEST_CASE("a 10-second dt jump lands on the right frame and requests one redraw") {
    Fixture f;
    f.flip.setSkin(skinOf(sheet(15, 7)));
    f.ctx.update(0);
    f.paint();
    CHECK(f.frame(10));
    // floor(10 * 12) = 120, and 120 mod 7 = 1.
    CHECK(f.shown(15, 7) == 1);
    CHECK_FALSE(f.frame(0.01));
    CHECK_FALSE(f.frame(0.01));
}

TEST_CASE("timeUntilNextTimer reports the next frame change") {
    Fixture f;
    f.flip.setSkin(skinOf(sheet(16, 4)));
    f.ctx.update(0);
    f.paint();
    f.frame(0.02);
    std::optional<double> next = f.ctx.timeUntilNextTimer();
    REQUIRE(next);
    CHECK(std::abs(*next - (1.0 / 12 - 0.02)) < 1e-9);

    // A one-shot that finished asks for nothing.
    f.flip.setSkin(skinOf(sheet(16, 4, 12, false)));
    f.frame(0);
    next = f.ctx.timeUntilNextTimer();
    REQUIRE(next);
    CHECK(std::abs(*next - 1.0 / 12) < 1e-9);
    f.frame(1);
    f.frame(0.01);
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
}

TEST_CASE("a flipbook scrolled out of view stops requesting redraws and restarts when painted again") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{100, 100}});
    auto& area = win.root().add<wb::ScrollArea>();
    auto& flip = area.add<Flip>();
    auto& filler = area.add<Flip>();
    flip.layout().minSize = {64, 32};
    filler.layout().minSize = {64, 400};
    flip.setSkin(skinOf(sheet(17, 4)));
    auto frame = [&](double dt) {
        wb::test::clearRedraw(ctx);
        ctx.update(dt);
        const bool redraw = ctx.needsRedraw();
        ctx.paintWindow(win);
        return redraw;
    };
    frame(0);
    int redraws = 0;
    for (int i = 0; i < 10; ++i) redraws += frame(1.0 / 60) ? 1 : 0;
    CHECK(redraws == 2);
    CHECK(flip.isTicking());

    area.setScrollOffset({0, 300});
    frame(0);
    REQUIRE(commandWith(ctx.paintWindow(win), tex(17)) == std::nullopt);
    frame(1.0 / 60);  // its step still sees the paint that drew it
    frame(1.0 / 60);
    CHECK_FALSE(flip.isTicking());
    redraws = 0;
    for (int i = 0; i < 30; ++i) redraws += frame(1.0 / 60) ? 1 : 0;
    CHECK(redraws == 0);
    CHECK(ctx.timeUntilNextTimer() == std::nullopt);

    area.setScrollOffset({0, 0});
    frame(0);
    CHECK(flip.isTicking());
    redraws = 0;
    for (int i = 0; i < 10; ++i) redraws += frame(1.0 / 60) ? 1 : 0;
    CHECK(redraws == 2);
}

TEST_CASE("a hidden flipbook stops ticking") {
    Fixture f;
    f.flip.setSkin(skinOf(sheet(18, 4)));
    f.frame(0);
    f.frame(1.0 / 60);
    CHECK(f.flip.isTicking());
    f.flip.setVisible(false);
    f.frame(1.0 / 60);
    CHECK_FALSE(f.flip.isTicking());
    int redraws = 0;
    for (int i = 0; i < 20; ++i) redraws += f.frame(1.0 / 60) ? 1 : 0;
    CHECK(redraws == 0);
    f.flip.setVisible(true);
    f.frame(0);
    CHECK(f.flip.isTicking());
}

TEST_CASE("a finished one-shot stops ticking") {
    Fixture f;
    f.flip.setSkin(skinOf(sheet(19, 3, 12, false)));
    f.frame(0);
    CHECK(f.flip.isTicking());
    int redraws = 0;
    for (int i = 0; i < 30; ++i) redraws += f.frame(1.0 / 60) ? 1 : 0;
    CHECK(redraws == 2);  // frames 1 and 2
    CHECK_FALSE(f.flip.isTicking());
    CHECK(f.shown(19, 3) == 2);
}

TEST_CASE("Animator time scale 0 does not pause skins") {
    Fixture f;
    f.ctx.animator().setTimeScale(0);
    f.flip.setSkin(skinOf(sheet(20, 4)));
    f.frame(0);
    int redraws = 0;
    for (int i = 0; i < 30; ++i) redraws += f.frame(1.0 / 60) ? 1 : 0;
    CHECK(redraws == 6);
    CHECK(f.shown(20, 4) == 2);  // floor(0.5 * 12) mod 4
    f.frame(0.01);
    const std::optional<double> next = f.ctx.timeUntilNextTimer();
    REQUIRE(next);
    CHECK(std::abs(*next - (7.0 / 12 - 0.51)) < 1e-9);
}

TEST_CASE("SkinTint and SkinFrame tracks apply to the widget's own skin") {
    Fixture f;
    f.flip.setSkin(skinOf(sheet(21, 4)));
    f.frame(0);
    const wb::Color from{255, 0, 0, 255}, to{0, 0, 255, 255};

    SUBCASE("the vertex colour follows the tint") {
        wb::animate(f.flip).duration(1).ease(wb::Ease::Linear).skinTint(from, to);
        f.frame(0);
        CHECK(vertexColor(f.paint(), tex(21)) == from.packABGR());
        f.frame(0.5);
        CHECK(f.flip.style().skinTint == wb::lerp(from, to, 0.5f));
        CHECK(vertexColor(f.paint(), tex(21)) == f.flip.style().skinTint.packABGR());
        f.frame(1);
        CHECK(vertexColor(f.paint(), tex(21)) == to.packABGR());
        // Held after a Hold end, across a skin replacement, until clearAnimatedStyle.
        f.flip.setSkin(skinOf(sheet(22, 4)));
        CHECK(vertexColor(f.paint(), tex(22)) == to.packABGR());
        f.flip.clearAnimatedStyle();
        CHECK(vertexColor(f.paint(), tex(22)) == wb::Color{255, 255, 255, 255}.packABGR());
    }

    SUBCASE("SkinFrame is floored and clamped and held") {
        wb::animate(f.flip).duration(0.1f).skinFrame(2.7f, 2.7f);
        f.frame(0.2);
        CHECK(f.shown(21, 4) == 2);
        f.frame(0.4);  // the clock would show frame 7 mod 4 = 3
        CHECK(f.shown(21, 4) == 2);
        wb::animate(f.flip).duration(0.1f).skinFrame(99, 99);
        f.frame(0.2);
        CHECK(f.shown(21, 4) == 3);
        wb::animate(f.flip).duration(0.1f).skinFrame(-5, -5);
        f.frame(0.2);
        CHECK(f.shown(21, 4) == 0);
        wb::animate(f.flip).duration(0.1f).skinFrame(1, 1);
        f.frame(0.2);
        CHECK(f.shown(21, 4) == 1);
        // Held across a skin replacement (R23).
        f.flip.setSkin(skinOf(sheet(22, 4)));
        CHECK(f.shown(22, 4) == 1);
        f.frame(0.5);
        CHECK(f.shown(22, 4) == 1);
        // clearAnimatedStyle drops it: the clock's frame again (the clock restarted with the skin).
        f.flip.clearAnimatedStyle();
        CHECK(f.shown(22, 4) == 2);  // floor(0.5 * 12) mod 4
    }
}

TEST_CASE("a SkinFrame value stops the clock-driven redraws") {
    Fixture f;
    f.flip.setSkin(skinOf(sheet(23, 4)));
    f.frame(0);
    wb::animate(f.flip).duration(0.05f).skinFrame(1, 1);
    f.frame(0.1);
    f.frame(0.1);
    int redraws = 0;
    for (int i = 0; i < 60; ++i) redraws += f.frame(1.0 / 60) ? 1 : 0;
    CHECK(redraws == 0);
    CHECK_FALSE(f.flip.isTicking());
    CHECK(f.shown(23, 4) == 1);
    // Dropped: the clock drives it again.
    f.flip.clearAnimatedStyle();
    f.frame(0);
    redraws = 0;
    for (int i = 0; i < 60; ++i) redraws += f.frame(1.0 / 60) ? 1 : 0;
    CHECK(redraws == 12);
}

TEST_CASE("a flipbook inside an isolate layer changes the layer's content hash only on frame changes") {
    Fixture f;
    f.flip.setSkin(skinOf(sheet(24, 4)));
    f.flip.setEffects(wb::Effects{.isolate = true});
    f.frame(0);
    std::uint64_t hash = 0;
    int shown = -1, hashChanges = 0, frameChanges = 0;
    for (int i = 0; i < 40; ++i) {
        f.ctx.update(1.0 / 60);
        const wb::DrawList& dl = f.paint();
        REQUIRE(dl.layers.size() == 1);
        const int now = frameShown(dl, tex(24), 4 * kCell);
        if (i > 0) {
            hashChanges += dl.layers[0].contentHash != hash ? 1 : 0;
            frameChanges += now != shown ? 1 : 0;
            CHECK((dl.layers[0].contentHash != hash) == (now != shown));
        }
        hash = dl.layers[0].contentHash;
        shown = now;
    }
    CHECK(frameChanges == 8);
    CHECK(hashChanges == frameChanges);
}

TEST_CASE("skin-frame and skin-tint tracks never relayout") {
    Fixture f;
    f.flip.setSkin(skinOf(sheet(25, 4)));
    f.frame(0);
    const int measures = f.flip.measures, arranges = f.flip.arranges;
    wb::animate(f.flip).duration(0.5f).skinFrame(0, 3).skinTint({0, 0, 0, 255}, {255, 255, 255, 255});
    for (int i = 0; i < 40; ++i) f.frame(1.0 / 60);
    f.flip.clearAnimatedStyle();
    f.frame(1.0 / 60);
    CHECK(f.flip.measures == measures);
    CHECK(f.flip.arranges == arranges);
}

TEST_CASE("a named sheet never selects frames outside the resolved region") {
    Fixture f;
    // The atlas entry holds 3 frames (texels 0..48 of 128); the sheet claims 6, whose last three
    // lie inside the texture but outside the entry.
    f.ctx.setTextureResolver([](std::string_view) -> std::optional<wb::TextureRef> {
        return wb::TextureRef{tex(26), {128, 16}, {0, 0, 48, 16}, 1};
    });
    wb::NineSlice n;
    n.name = f.ctx.textureName("strip");
    n.region = {0, 0, kCell, kCell};
    n.frames = {.count = 6, .fps = 12};
    f.flip.setSkin(skinOf(n));
    f.frame(0);
    std::vector<int> seen;
    for (int i = 0; i < 24; ++i) {
        f.ctx.update(1.0 / 12);
        const wb::DrawList& dl = f.paint();
        const std::optional<std::size_t> c = commandWith(dl, tex(26));
        REQUIRE(c);
        CHECK(maxTexelX(dl, *c, 128) <= 48.f + 1e-3f);
        seen.push_back(frameShown(dl, tex(26), 128));
    }
    // The loop cycles through the 3 frames inside the entry.
    for (std::size_t i = 0; i < seen.size(); ++i) CHECK(seen[i] == static_cast<int>((i + 1) % 3));
}
