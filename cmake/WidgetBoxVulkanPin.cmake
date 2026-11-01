# The pinned Vulkan-Headers release: the one source of its version, URL and hash, used by
# WidgetBoxVulkan.cmake when no Vulkan headers are found. The tag is the Vulkan SDK the shader
# tools are pinned to (tools/compile_shaders.cmake). Plain variables only, so script mode
# (cmake -P) can include it too.
set(WB_VULKAN_HEADERS_VERSION 1.4.363.0)
set(WB_VULKAN_HEADERS_URL
  "https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/vulkan-sdk-${WB_VULKAN_HEADERS_VERSION}.tar.gz")
set(WB_VULKAN_HEADERS_SHA256 4a078be12bef21cfebc09d878b77a63cff9d68f899254a0b00d0e37ef73e7f7e)
