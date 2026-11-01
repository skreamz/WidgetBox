#include "shaders.hpp"

#include <cstddef>
#include <cstring>
#include <vector>

namespace wb::vulkan::detail {

// Defined in the files wb_embed_file generates (src/vulkan/CMakeLists.txt).
extern const unsigned char ui_vert_spv[];
extern const std::size_t ui_vert_spv_size;
extern const unsigned char ui_frag_spv[];
extern const std::size_t ui_frag_spv_size;

namespace {

// The embedded bytes are copied into words once, so no byte array is read as uint32_t.
std::vector<std::uint32_t> words(const unsigned char* bytes, std::size_t size) {
  std::vector<std::uint32_t> out(size / sizeof(std::uint32_t));
  std::memcpy(out.data(), bytes, out.size() * sizeof(std::uint32_t));
  return out;
}

}  // namespace

std::span<const std::uint32_t> spirv(ShaderStage stage) {
  static const std::vector<std::uint32_t> vert = words(ui_vert_spv, ui_vert_spv_size);
  static const std::vector<std::uint32_t> frag = words(ui_frag_spv, ui_frag_spv_size);
  return stage == ShaderStage::Vertex ? std::span<const std::uint32_t>(vert) : std::span<const std::uint32_t>(frag);
}

}  // namespace wb::vulkan::detail
