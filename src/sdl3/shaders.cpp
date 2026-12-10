#include "shaders.hpp"

#include <cstddef>

namespace wb::sdl3::detail {

// Defined in the files wb_embed_file generates (src/sdl3/CMakeLists.txt), one per stage of
// WB_SHADERS (cmake/WidgetBoxShaderList.cmake) and format.
#define WB_SHADER_BLOBS(stem)                       \
  extern const unsigned char stem##_spv[];          \
  extern const std::size_t stem##_spv_size;         \
  extern const unsigned char stem##_dxil[];         \
  extern const std::size_t stem##_dxil_size;        \
  extern const unsigned char stem##_msl[];          \
  extern const std::size_t stem##_msl_size;
WB_SHADER_BLOBS(ui_vert)
WB_SHADER_BLOBS(ui_frag)
WB_SHADER_BLOBS(layer_frag)
WB_SHADER_BLOBS(blur_frag)
#undef WB_SHADER_BLOBS

namespace {

struct Embedded {
  const unsigned char* data;
  std::size_t size;
};

// One stage's blobs in each format.
struct StageBlobs {
  Embedded spv, dxil, msl;
};

#define WB_STAGE_BLOBS(stem) \
  StageBlobs { {stem##_spv, stem##_spv_size}, {stem##_dxil, stem##_dxil_size}, {stem##_msl, stem##_msl_size} }

StageBlobs blobs(ShaderStage stage) {
  switch (stage) {
    case ShaderStage::Vertex: return WB_STAGE_BLOBS(ui_vert);
    case ShaderStage::Fragment: return WB_STAGE_BLOBS(ui_frag);
    case ShaderStage::LayerFragment: return WB_STAGE_BLOBS(layer_frag);
    case ShaderStage::BlurFragment: return WB_STAGE_BLOBS(blur_frag);
  }
  return WB_STAGE_BLOBS(ui_frag);
}

#undef WB_STAGE_BLOBS

ShaderBlob blob(Embedded e, const char* entry, SDL_GPUShaderFormat format) {
  return {{e.data, e.size}, entry, format};
}

}  // namespace

std::optional<ShaderBlob> shaderBlob(ShaderStage stage, SDL_GPUShaderFormat supported) {
  const StageBlobs b = blobs(stage);
  if (supported & SDL_GPU_SHADERFORMAT_SPIRV) return blob(b.spv, "main", SDL_GPU_SHADERFORMAT_SPIRV);
  if (supported & SDL_GPU_SHADERFORMAT_DXIL) return blob(b.dxil, "main", SDL_GPU_SHADERFORMAT_DXIL);
  if (supported & SDL_GPU_SHADERFORMAT_MSL) return blob(b.msl, "main0", SDL_GPU_SHADERFORMAT_MSL);
  return std::nullopt;
}

SDL_PropertiesID gpuDeviceProperties(bool debug, const char* driver) {
  const SDL_PropertiesID props = SDL_CreateProperties();
  if (props == 0) return 0;
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN,
                         (kShaderFormats & SDL_GPU_SHADERFORMAT_SPIRV) != 0);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN,
                         (kShaderFormats & SDL_GPU_SHADERFORMAT_DXIL) != 0);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN,
                         (kShaderFormats & SDL_GPU_SHADERFORMAT_MSL) != 0);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug);
  if (driver != nullptr) SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, driver);
  // SDL before 3.4 has none of these properties and ignores them: it then still requires the four.
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, false);
  return props;
}

}  // namespace wb::sdl3::detail
