// wb::App on Vulkan (widgetbox::app_vulkan): AppOptions::renderer = wb::vulkan::appRenderer().
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include "widgetbox/app.hpp"
#include "widgetbox/vulkan.hpp"

namespace wb::vulkan {

/// @addtogroup app
/// @{

/// What appRenderer() makes the App's Device, Renderer and Presenter with.
struct AppRendererOptions {
    /// Turns on Vulkan's validation layer where it is installed (DeviceCreateInfo::validation).
    /// Where it is not, SDL's log gets a warning and the App runs without.
    bool validation = false;
    /// HDR where a window's surface offers it, else SDR (PresenterCreateInfo::hdr).
    bool hdr = false;
    /// What SDR white maps to on an HDR swapchain (PresenterCreateInfo::sdrWhiteScale).
    float sdrWhiteScale = 1.0f;
    /// The physical device to take when it is usable (DeviceCreateInfo::preferredDeviceName).
    std::string preferredDeviceName{};
    /// How many frames the CPU may be ahead of the GPU, 1 to 8 (RendererCreateInfo::framesInFlight).
    std::uint32_t framesInFlight = 2;
    /// On a turned display, draw turned (PresenterCreateInfo::preRotate).
    bool preRotate = true;
    /// Gets each warning and error of Vulkan's debug messenger, from any thread
    /// (DeviceCreateInfo::onMessage). Empty: SDL's log, as a warning or an error of
    /// SDL_LOG_CATEGORY_APPLICATION. The driver calls it, through C: it must not throw. It is also called
    /// while App's constructor and destructor run, so what it uses must exist before the App and
    /// outlive it.
    std::function<void(MessageSeverity, std::string_view)> onMessage{};
};

/// This machine has no Vulkan that can show the App: no loader, no driver, no device of version 1.1
/// that presents to the window, or one that failed to start. what() says which. Thrown by App's
/// constructor when AppOptions::renderer is appRenderer(). As after every constructor that throws,
/// SDL is as it was, so the app can start again with SDL's renderer:
/// @code
/// std::unique_ptr<wb::App> start(wb::AppOptions options) {
///   try {
///     options.renderer = wb::vulkan::appRenderer();
///     return std::make_unique<wb::App>(options);
///   } catch (const wb::vulkan::Unavailable&) {
///     options.renderer = nullptr;
///     return std::make_unique<wb::App>(options);
///   }
/// }
/// @endcode
struct Unavailable : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// Runs wb::App on Vulkan: the value of AppOptions::renderer. The App then draws with a
/// wb::vulkan::Renderer and shows its windows with one Presenter, on a Device it makes itself.
/// SDL loads the Vulkan loader and makes the windows' surfaces (SDL_HINT_VULKAN_LIBRARY names
/// another loader). App::renderer() is null then; ask rendererOf, presenterOf and deviceOf.
///
/// Everything else of the App stays as it is: its loop, its windows, App::setVsync, its lifecycle
/// and its device-loss recovery (see App). App::vsync() is true also when vsync is off and a
/// window's surface offers nothing else. AppOptions::gpuDebug is for SDL's renderer only: use
/// AppRendererOptions::validation.
///
/// A window that is hidden, minimised or occluded is not presented, so the loop never waits for it.
/// A window on the screen that did not get a frame (its swapchain, its surface or an image was
/// missing) gets the next one, which the App asks for by itself, also while the UI is still. While it
/// goes on without, the App tries again less and less often, down to four times a second, and the
/// other windows keep their speed. SDL's log gets one warning when a window starts to fail: a frame
/// that Vulkan refused, or a swapchain or surface that stays away for three frames. The next one comes
/// only after the window got 300 frames in a row, or was well for 10 seconds (a still UI draws none).
/// A window that only lacks an image is not logged. A frame that a scene's `prepare` threw out of reached
/// no window, so the App asks for the next one after it too. (On SDL's renderer it does not: see
/// sdl3::Scene.)
///
/// On phones the App waits for the GPU before it lets the system have the background. On Android it
/// also lets go of every window's swapchain and surface there, and makes new ones on the way back, or
/// before the first frame that finds another native window (an activity made anew). Until the system
/// has given a window its native window it is not drawn, which is no failure. Textures, scenes and
/// the device stay. A device lost in the background is made again after the return.
///
/// It cannot do that for a background event that comes inside a frame: on phones, do not run the App's
/// loop, or pump SDL events, from a scene's callback (prepare, record, deviceLost). On iOS the frame
/// around it is then submitted in the background, for which the system may end the app. On Android SDL's
/// pump stops inside the callback until the app is back, with the surfaces not let go of. Nor may a
/// callback loop until App::suspended(): the event waits for the outer frame, so that never comes.
/// An update or event handler that pumps SDL events is no better on Android: the GPU is idle, but the
/// pump stops inside the handler until the app is back, and until then the surfaces are not let go of
/// and the lifecycle handler has not had DidEnterBackground.
///
/// A game draws its scene with Presenter::setScene, for the window ids of the App (also of a window
/// that is not shown yet).
///
/// The function may make the renderer of one App after another. Throws std::invalid_argument when
/// framesInFlight is not 1 to 8.
std::function<std::unique_ptr<wb::detail::AppRenderer>()> appRenderer(AppRendererOptions options = {});

/// The App's own Renderer, Presenter and Device, or null when it does not run on Vulkan (headless, or
/// another renderer). They live as long as the App and stay the same objects after a lost device; the
/// Device's VkDevice and queue are then new. UI thread only.
///
/// The App presents, claims its windows, pauses and recovers by itself. So leave Presenter's present,
/// addWindow, removeWindow, resize, surfaceLost, setSurface, setVsync, setPaused, releaseDevice and
/// recreate, Renderer's render, takeFrame, releaseDevice and recreate, and Device's surfaces and
/// recreateDevice to it. The rest is yours: scenes, world screens, external images, shaders,
/// renderToImage.
///
/// After a lost device (Lifecycle::DeviceReset): textures, scenes, world screens and registered
/// shaders are there again. Images bound with Renderer::registerExternal and everything else you made
/// on the old VkDevice are not: destroy a scene's objects in Scene::deviceLost, and bind externals
/// again. A target you declared with Renderer::addTarget is there again under its id when it has no
/// VkRenderPass (dynamic rendering). One with a VkRenderPass is retired: declare it anew.
///@{
Renderer* rendererOf(App& app);
Presenter* presenterOf(App& app);
Device* deviceOf(App& app);
///@}

/// @}

}  // namespace wb::vulkan
