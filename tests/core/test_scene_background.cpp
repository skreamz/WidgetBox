#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_screen.hpp"

// What the core gives a renderer that draws a game's scene and its world screens:
// RendererBackend::hasScene and FrameOutput::contentHash.

namespace {

// Draws scenes under the windows in `scenes`, and keeps each frame's content hashes.
struct SceneRenderer : wb::test::RecordingRenderer {
    std::set<wb::WindowId> scenes;
    std::vector<std::pair<wb::WindowId, std::uint64_t>> hashes;  // of the last render or prepareFrame

    bool hasScene(wb::WindowId id) const override { return scenes.contains(id); }
    void prepareFrame(std::span<const wb::FrameOutput> outs) override {
        note(outs);
        RecordingRenderer::prepareFrame(outs);
    }
    void render(std::span<const wb::FrameOutput> outs) override {
        note(outs);
        RecordingRenderer::render(outs);
    }
    void note(std::span<const wb::FrameOutput> outs) {
        hashes.clear();
        for (const wb::FrameOutput& o : outs) hashes.emplace_back(o.window, o.contentHash);
    }
    std::optional<std::uint64_t> hash(wb::WindowId id) const {
        for (const auto& [window, h] : hashes)
            if (window == id) return h;
        return std::nullopt;
    }
    std::size_t lastCommands(wb::WindowId id) const {
        for (const Frame& f : renderCalls.back())
            if (f.window == id) return f.drawList.commands.size();
        return SIZE_MAX;
    }
};

}  // namespace

TEST_CASE("a window with a scene paints no background") {
    wb::Context ctx;
    SceneRenderer r;
    ctx.setRenderer(&r);
    wb::Window& game = ctx.createWindow({.size{100, 80}, .clearBackground = true});
    wb::Window& other = ctx.createWindow({.size{100, 80}, .clearBackground = true});
    const auto frame = [&] {
        ctx.update(0);
        ctx.render();
    };
    frame();
    REQUIRE(r.lastCommands(game.id()) == 1);

    r.scenes.insert(game.id());
    frame();
    CHECK(r.lastCommands(game.id()) == 0);
    CHECK(r.lastCommands(other.id()) == 1);  // only the window that has it
    CHECK(game.clearBackground());           // the setting itself stays

    r.scenes.clear();
    frame();
    CHECK(r.lastCommands(game.id()) == 1);

    // Without a renderer there is no scene either.
    r.scenes.insert(game.id());
    ctx.setRenderer(nullptr);
    CHECK(ctx.paintWindow(game).commands.size() == 1);
}

TEST_CASE("contentHash of a world screen") {
    wb::Context ctx;
    SceneRenderer r;
    ctx.setRenderer(&r);
    wb::Window& main = ctx.createWindow({.size{100, 80}, .clearBackground = true});
    auto screen = std::make_unique<wb::WorldScreen>(ctx, wb::WorldScreenDesc{.size{60, 40}});
    auto& panel = screen->content().add<wb::Panel>();
    panel.layout().offsets = {5, 5, 20, 20};
    const wb::WindowId id = screen->window().id();
    const auto frame = [&] {
        ctx.update(0);
        ctx.render();
        return r.hash(id).value_or(0);
    };

    const std::uint64_t first = frame();
    CHECK(first != 0);
    CHECK(r.hash(main.id()) == 0u);  // an OS window has none
    CHECK(frame() == first);         // a still frame

    panel.layout().offsets = {5, 5, 30, 20};
    panel.invalidateLayout();
    const std::uint64_t moved = frame();
    CHECK(moved != first);
    CHECK(frame() == moved);

    screen->invalidateRender();
    const std::uint64_t asked = frame();
    CHECK(asked != moved);
    CHECK(frame() == asked);
    screen->invalidateRender();
    CHECK(frame() != asked);

    // The hosts that draw the screen themselves are not in its way.
    const std::uint64_t before = frame();
    screen->markRendered();
    CHECK_FALSE(screen->needsRender());
    CHECK(frame() == before);
    CHECK_FALSE(screen->needsRender());

    // A prepared frame carries it too.
    ctx.update(0);
    ctx.prepareFrame();
    CHECK(r.hash(id) == before);
}
