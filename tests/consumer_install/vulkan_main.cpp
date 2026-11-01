// Installed-package consumer of widgetbox::vulkan. It never links the Vulkan loader: without a
// vkGetInstanceProcAddr, Device::create fails with a message.
#include <cstdio>
#include <string>

#include <widgetbox/vulkan.hpp>

int main() {
    std::string error;
    auto device = wb::vulkan::Device::create({}, &error);
    if (device || error.empty()) {
        std::fprintf(stderr, "vulkan consumer: Device::create without a proc addr did not fail with a message\n");
        return 1;
    }
    std::printf("vulkan consumer: %s\n", error.c_str());
    return 0;
}
