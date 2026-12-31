// tests/sdl3/test_app.cpp once more, with every App on Vulkan and drawing into its windows. A case
// that makes an App is skipped where no device presents to them; the others pass as they do there.
#include "app_vk_support.hpp"

#define WB_TEST_APP_OPTIONS(...) wb::vulkan::test::onVulkan(AppOptions{__VA_ARGS__})
#define WB_TEST_APP_RENDERER 1

#include "../sdl3/test_app.cpp"  // NOLINT(bugprone-suspicious-include)
