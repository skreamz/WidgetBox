// Installed-package consumer of widgetbox::app_vulkan: wb::App on Vulkan, and on without it.
// check.cmake runs it with a Vulkan loader that does not exist, so no GPU is touched.
#include <cstdio>
#include <memory>

#include <widgetbox/app.hpp>
#include <widgetbox/app_vulkan.hpp>

int main() {
    wb::AppOptions options;
    options.installText = false;
    options.renderer = wb::vulkan::appRenderer({.framesInFlight = 3});
    std::unique_ptr<wb::App> app;
    try {
        app = std::make_unique<wb::App>(options);
    } catch (const wb::vulkan::Unavailable& e) {
        std::printf("app_vulkan consumer: %s\n", e.what());
        options.headless = true;
        app = std::make_unique<wb::App>(options);
    }
    app->iterate(false);
    const bool vulkan = wb::vulkan::deviceOf(*app) && wb::vulkan::rendererOf(*app) && wb::vulkan::presenterOf(*app);
    if (app->frameCount() == 0 || vulkan == options.headless) {
        std::fprintf(stderr, "app_vulkan consumer: no frame, or the wrong renderer\n");
        return 1;
    }
    return 0;
}
