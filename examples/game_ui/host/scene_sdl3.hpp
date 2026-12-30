#pragma once
// The 3D scene on SDL_GPU, drawn under the main window's UI by the App's wb::sdl3::Renderer.
#include <widgetbox/backend.hpp>
#include <widgetbox/sdl3.hpp>

#include "host/scene_view.hpp"

namespace game::host {

// Draws the scene of `view` in `window` from the next frame on (Renderer::setScene). `view`
// outlives the renderer.
void setSceneSdl3(wb::sdl3::Renderer& renderer, wb::WindowId window, SceneView& view);

}  // namespace game::host
