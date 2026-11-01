#pragma once

#include <cstdint>
#include <span>

namespace wb::vulkan::detail {

enum class ShaderStage : std::uint8_t { Vertex, Fragment };

// The shared UI shader's SPIR-V (src/shaders/ui.{vert,frag}, embedded from
// src/shaders/compiled/ at configure time), as the words vkCreateShaderModule takes. Entry point
// "main". The descriptor layout it expects is the SDL3 GPU API's Vulkan one (Decisions
// "Shaders").
std::span<const std::uint32_t> spirv(ShaderStage stage);

}  // namespace wb::vulkan::detail
