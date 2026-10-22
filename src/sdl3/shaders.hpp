#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include <SDL3/SDL_gpu.h>

namespace wb::sdl3::detail {

enum class ShaderStage { Vertex, Fragment };

// One stage of the UI shader (src/sdl3/shaders/ui.{vert,frag}) in one bytecode format. The code
// is embedded at configure time from src/sdl3/shaders/compiled/. MSL blobs are source text, and
// code.data()[code.size()] is a NUL terminator, as SDL_CreateGPUShader expects.
struct ShaderBlob {
  std::span<const std::uint8_t> code;
  const char* entry;
  SDL_GPUShaderFormat format;
};

// Every format a blob exists for. Pass this to SDL_CreateGPUDevice.
inline constexpr SDL_GPUShaderFormat kShaderFormats =
    SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL;

// The blob for `stage` in the first of SPIR-V, DXIL and MSL that `supported` contains, or nullopt
// if it contains none. The entry point is "main", or "main0" for MSL.
std::optional<ShaderBlob> shaderBlob(ShaderStage stage, SDL_GPUShaderFormat supported);

}  // namespace wb::sdl3::detail
