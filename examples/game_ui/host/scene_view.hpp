#pragma once
// What the program's loop (run.cpp) shares with the scene's drawing (scene_sdl3.cpp and
// scene_vulkan.cpp): the world to draw, and what was drawn of it, for the tour's checks.
#include <cstdint>
#include <optional>

#include <widgetbox/backend.hpp>

#include "core/scene.hpp"
#include "core/world.hpp"

namespace game::host {

struct SceneView {
    explicit SceneView(const GameWorld& w) : world(w), mesh(buildSceneMesh(w)) {}

    const GameWorld& world;
    const SceneMesh mesh;
    // The terminal's window while a HUD has one: the terminal quad samples its texture.
    std::optional<wb::WindowId> terminal{};

    // The scenes drawn: one per frame that got a swapchain image.
    std::uint64_t drawn = 0;
    // The last one: its size, and whether it sampled the terminal.
    std::uint32_t width = 0, height = 0;
    bool terminalSampled = false;
    // How often the depth buffer was made for a new size (the first one included).
    std::uint64_t resizes = 0;
};

}  // namespace game::host
