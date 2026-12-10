#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <string_view>

#include "shaders.hpp"

using wb::sdl3::detail::kShaderFormats;
using wb::sdl3::detail::shaderBlob;
using wb::sdl3::detail::ShaderStage;

namespace {
constexpr ShaderStage kStages[] = {ShaderStage::Vertex, ShaderStage::Fragment, ShaderStage::LayerFragment,
                                   ShaderStage::BlurFragment};

std::string_view text(std::span<const std::uint8_t> code) {
  return {reinterpret_cast<const char*>(code.data()), code.size()};
}
}  // namespace

TEST_CASE("SPIR-V blobs start with the SPIR-V magic") {
  for (auto st : kStages) {
    auto b = shaderBlob(st, SDL_GPU_SHADERFORMAT_SPIRV);
    REQUIRE(b);
    CHECK(b->format == SDL_GPU_SHADERFORMAT_SPIRV);
    REQUIRE(b->code.size() > 20);
    REQUIRE(b->code.size() % 4 == 0);
    // Vulkan reads the code as uint32_t words.
    CHECK(reinterpret_cast<std::uintptr_t>(b->code.data()) % 4 == 0);
    std::uint32_t w;
    std::memcpy(&w, b->code.data(), 4);
    CHECK(w == 0x07230203u);
    CHECK(std::string_view(b->entry) == "main");
  }
}

TEST_CASE("DXIL blobs are DXBC containers") {
  for (auto st : kStages) {
    auto b = shaderBlob(st, SDL_GPU_SHADERFORMAT_DXIL);
    REQUIRE(b);
    CHECK(b->format == SDL_GPU_SHADERFORMAT_DXIL);
    REQUIRE(b->code.size() > 32);
    CHECK(text(b->code).substr(0, 4) == "DXBC");
    // The container header's total size (offset 24) equals the blob size.
    std::uint32_t total;
    std::memcpy(&total, b->code.data() + 24, 4);
    CHECK(total == b->code.size());
    CHECK(std::string_view(b->entry) == "main");
  }
}

TEST_CASE("MSL blobs are NUL-terminated source with main0") {
  for (auto st : kStages) {
    auto b = shaderBlob(st, SDL_GPU_SHADERFORMAT_MSL);
    REQUIRE(b);
    CHECK(b->format == SDL_GPU_SHADERFORMAT_MSL);
    auto src = text(b->code);
    CHECK(src.find("#include <metal_stdlib>") != std::string_view::npos);
    CHECK(src.find(st == ShaderStage::Vertex ? "vertex main0_out main0(" : "fragment main0_out main0(") !=
          std::string_view::npos);
    CHECK(src.find('\0') == std::string_view::npos);
    CHECK(b->code.data()[b->code.size()] == 0);
    CHECK(std::string_view(b->entry) == "main0");
  }
}

TEST_CASE("every stage's blob differs from every other's in every format") {
  for (auto f : {SDL_GPU_SHADERFORMAT_SPIRV, SDL_GPU_SHADERFORMAT_DXIL, SDL_GPU_SHADERFORMAT_MSL}) {
    for (auto a : kStages) {
      for (auto b : kStages) {
        if (a == b) continue;
        auto x = shaderBlob(a, f);
        auto y = shaderBlob(b, f);
        REQUIRE(x);
        REQUIRE(y);
        CHECK(text(x->code) != text(y->code));
      }
    }
  }
}

TEST_CASE("shaderBlob prefers SPIR-V, then DXIL, then MSL, and needs one of them") {
  for (auto st : kStages) {
    CHECK(shaderBlob(st, kShaderFormats)->format == SDL_GPU_SHADERFORMAT_SPIRV);
    CHECK(shaderBlob(st, SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL)->format ==
          SDL_GPU_SHADERFORMAT_SPIRV);
    CHECK(shaderBlob(st, SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL)->format ==
          SDL_GPU_SHADERFORMAT_DXIL);
    CHECK(shaderBlob(st, SDL_GPU_SHADERFORMAT_MSL | SDL_GPU_SHADERFORMAT_METALLIB)->format ==
          SDL_GPU_SHADERFORMAT_MSL);
    CHECK(!shaderBlob(st, SDL_GPU_SHADERFORMAT_METALLIB));
    CHECK(!shaderBlob(st, SDL_GPU_SHADERFORMAT_DXBC | SDL_GPU_SHADERFORMAT_PRIVATE));
    CHECK(!shaderBlob(st, SDL_GPU_SHADERFORMAT_INVALID));
  }
}

// SDL_GPU asks for clip distances, depth clamping, indirect draws' first instance and anisotropy
// by default and refuses a device without them (Mali-G1-Ultra has no shaderClipDistance: "No
// supported SDL_GPU backend found!"). The renderer uses none of them, so it opts out of all four.
TEST_CASE("gpuDeviceProperties asks for no optional feature and every shader format") {
  using wb::sdl3::detail::gpuDeviceProperties;
  const SDL_PropertiesID props = gpuDeviceProperties(true, "vulkan");
  REQUIRE(props != 0);
  CHECK_FALSE(SDL_GetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, true));
  CHECK_FALSE(SDL_GetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, true));
  CHECK_FALSE(SDL_GetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN,
                                     true));
  CHECK_FALSE(SDL_GetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, true));
  CHECK(SDL_GetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, false));
  CHECK(SDL_GetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN, false));
  CHECK(SDL_GetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, false));
  CHECK_FALSE(SDL_GetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXBC_BOOLEAN, false));
  CHECK(SDL_GetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false));
  CHECK(std::string_view{SDL_GetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, "")} == "vulkan");
  SDL_DestroyProperties(props);

  // No driver name: SDL picks one (the property is absent, not empty).
  const SDL_PropertiesID any = gpuDeviceProperties(false, nullptr);
  REQUIRE(any != 0);
  CHECK_FALSE(SDL_HasProperty(any, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING));
  CHECK_FALSE(SDL_GetBooleanProperty(any, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, true));
  SDL_DestroyProperties(any);
}
