#pragma once

#include <cstdint>
#include <span>

namespace wb::vulkan::detail {

// The shared shader stages (src/shaders/): ui.vert, ui.frag, and the 3c layer composite
// (layer.frag) and blur (blur.frag) fragment stages, which pair with ui.vert.
enum class ShaderStage : std::uint8_t { Vertex, Fragment, LayerFragment, BlurFragment };

// A shared shader's SPIR-V (embedded from src/shaders/compiled/ at configure time), as the words
// vkCreateShaderModule takes. Entry point "main". The descriptor layout it expects is the SDL3
// GPU API's Vulkan one (Decisions "Shaders"): layer.frag has three combined image samplers at
// set 2 (bindings 0 to 2), blur.frag one; both take their uniform block at set 3, binding 0.
std::span<const std::uint32_t> spirv(ShaderStage stage);

// spirv(ShaderStage::LayerFragment) and spirv(ShaderStage::BlurFragment).
std::span<const std::uint32_t> layerFragSpirv();
std::span<const std::uint32_t> blurFragSpirv();

}  // namespace wb::vulkan::detail
