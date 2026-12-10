#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include <SDL3/SDL_gpu.h>

namespace wb::sdl3::detail {

// The shared shader stages (src/shaders/): ui.vert, ui.frag, and the 3c layer composite
// (layer.frag) and blur (blur.frag) fragment stages, which pair with ui.vert.
enum class ShaderStage { Vertex, Fragment, LayerFragment, BlurFragment };

// One shader stage in one bytecode format. The code is embedded at configure time from
// src/shaders/compiled/. MSL blobs are source text, and code.data()[code.size()] is a NUL
// terminator, as SDL_CreateGPUShader expects.
struct ShaderBlob {
  std::span<const std::uint8_t> code;
  const char* entry;
  SDL_GPUShaderFormat format;
};

// Every format a blob exists for. Pass this to SDL_CreateGPUDevice.
inline constexpr SDL_GPUShaderFormat kShaderFormats =
    SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL;

// The properties SDL_CreateGPUDeviceWithProperties gets: every format in kShaderFormats, the debug
// mode, the driver (none: SDL picks), and none of SDL_GPU's optional device features (clip
// distances, depth clamping, indirect draws' first instance, anisotropy). SDL asks for all four by
// default and refuses a device without one of them; the renderer's shaders and samplers use none,
// and Mali GPUs (Mali-G1-Ultra) have no shaderClipDistance. A custom shader that writes a clip
// distance is therefore not supported. The caller destroys the set; 0 if SDL could not make one.
SDL_PropertiesID gpuDeviceProperties(bool debug, const char* driver);

// The blob for `stage` in the first of SPIR-V, DXIL and MSL that `supported` contains, or nullopt
// if it contains none. The entry point is "main", or "main0" for MSL.
std::optional<ShaderBlob> shaderBlob(ShaderStage stage, SDL_GPUShaderFormat supported);

}  // namespace wb::sdl3::detail
