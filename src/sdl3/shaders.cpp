#include "shaders.hpp"

#include <cstddef>

namespace wb::sdl3::detail {

// Defined in the files wb_embed_file generates (src/sdl3/CMakeLists.txt).
extern const unsigned char ui_vert_spv[];
extern const std::size_t ui_vert_spv_size;
extern const unsigned char ui_frag_spv[];
extern const std::size_t ui_frag_spv_size;
extern const unsigned char ui_vert_dxil[];
extern const std::size_t ui_vert_dxil_size;
extern const unsigned char ui_frag_dxil[];
extern const std::size_t ui_frag_dxil_size;
extern const unsigned char ui_vert_msl[];
extern const std::size_t ui_vert_msl_size;
extern const unsigned char ui_frag_msl[];
extern const std::size_t ui_frag_msl_size;

namespace {

ShaderBlob blob(const unsigned char* data, std::size_t size, const char* entry, SDL_GPUShaderFormat format) {
  return {{data, size}, entry, format};
}

}  // namespace

std::optional<ShaderBlob> shaderBlob(ShaderStage stage, SDL_GPUShaderFormat supported) {
  const bool vertex = stage == ShaderStage::Vertex;
  if (supported & SDL_GPU_SHADERFORMAT_SPIRV) {
    return vertex ? blob(ui_vert_spv, ui_vert_spv_size, "main", SDL_GPU_SHADERFORMAT_SPIRV)
                  : blob(ui_frag_spv, ui_frag_spv_size, "main", SDL_GPU_SHADERFORMAT_SPIRV);
  }
  if (supported & SDL_GPU_SHADERFORMAT_DXIL) {
    return vertex ? blob(ui_vert_dxil, ui_vert_dxil_size, "main", SDL_GPU_SHADERFORMAT_DXIL)
                  : blob(ui_frag_dxil, ui_frag_dxil_size, "main", SDL_GPU_SHADERFORMAT_DXIL);
  }
  if (supported & SDL_GPU_SHADERFORMAT_MSL) {
    return vertex ? blob(ui_vert_msl, ui_vert_msl_size, "main0", SDL_GPU_SHADERFORMAT_MSL)
                  : blob(ui_frag_msl, ui_frag_msl_size, "main0", SDL_GPU_SHADERFORMAT_MSL);
  }
  return std::nullopt;
}

}  // namespace wb::sdl3::detail
