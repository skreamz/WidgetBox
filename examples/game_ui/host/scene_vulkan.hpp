#pragma once
// The 3D scene on Vulkan, drawn under the main window's UI by the App's wb::vulkan::Presenter.
#include <cstdint>

#include <widgetbox/backend.hpp>
#include <widgetbox/vulkan.hpp>

#include "host/scene_view.hpp"

namespace game::host {

// Draws the scene of `view` in `window` from the next frame on (Presenter::setScene), with
// `framesInFlight` as the renderer has it. `device`, `presenter` and `view` outlive the scene.
void setSceneVulkan(wb::vulkan::Device& device, wb::vulkan::Presenter& presenter, wb::WindowId window,
                    std::uint32_t framesInFlight, SceneView& view);

}  // namespace game::host
