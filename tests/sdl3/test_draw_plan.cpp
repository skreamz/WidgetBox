#include <doctest/doctest.h>

#include <cstddef>
#include <vector>

#include "draw_plan.hpp"

using namespace wb;
using namespace wb::sdl3::detail;

namespace {
std::vector<std::byte> bytes(std::initializer_list<int> v) {
  std::vector<std::byte> out;
  for (int x : v) out.push_back(static_cast<std::byte>(x));
  return out;
}
}  // namespace

TEST_CASE("isSrgbFormat identifies the sRGB formats") {
  CHECK(isSrgbFormat(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB));
  CHECK(isSrgbFormat(SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB));
  CHECK(isSrgbFormat(SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB));
  CHECK(isSrgbFormat(SDL_GPU_TEXTUREFORMAT_ASTC_12x12_UNORM_SRGB));
  CHECK(!isSrgbFormat(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM));
  CHECK(!isSrgbFormat(SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM));
  CHECK(!isSrgbFormat(SDL_GPU_TEXTUREFORMAT_R8_UNORM));
  CHECK(!isSrgbFormat(SDL_GPU_TEXTUREFORMAT_INVALID));
}

TEST_CASE("output mode of each target format") {
  for (const SDL_GPUTextureFormat f :
       {SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT,
        SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT}) {
    CAPTURE(f);
    CHECK(outputModeOf(f) == OutputMode::LinearScaled);
  }
  for (const SDL_GPUTextureFormat f :
       {SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB}) {
    CAPTURE(f);
    CHECK(outputModeOf(f) == OutputMode::Linear);
  }
  // The float formats with fewer channels are not meant as targets: as UNORM.
  for (const SDL_GPUTextureFormat f :
       {SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM,
        SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM,
        SDL_GPU_TEXTUREFORMAT_R8_UNORM, SDL_GPU_TEXTUREFORMAT_R16_FLOAT, SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT,
        SDL_GPU_TEXTUREFORMAT_R32_FLOAT, SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT, SDL_GPU_TEXTUREFORMAT_INVALID}) {
    CAPTURE(f);
    CHECK(outputModeOf(f) == OutputMode::Encoded);
  }
}

TEST_CASE("UploadQueue keeps partial updates in order and a full update supersedes them") {
  UploadQueue q;
  const TextureDesc desc{4, 4, PixelFormat::R8};
  const auto four = bytes({1, 2, 3, 4});
  q.add(TextureId{5}, desc, 1, 1, 2, 2, four);
  q.add(TextureId{5}, desc, 0, 0, 1, 1, std::span(four).first(1));
  REQUIRE(q.pending().size() == 2);
  CHECK(q.pending()[0].x == 1);
  CHECK(q.pending()[1].x == 0);
  CHECK(!q.pending()[0].cycle);
  CHECK(!q.pending()[1].cycle);
  CHECK(q.totalBytes() == 5);
  const std::vector<std::byte> full(16, std::byte{9});
  q.add(TextureId{5}, desc, 0, 0, 4, 4, full);
  REQUIRE(q.pending().size() == 1);
  CHECK(q.pending()[0].cycle);
  CHECK(q.totalBytes() == 16);
  q.clear();
  CHECK(q.pending().empty());
  CHECK(q.totalBytes() == 0);
}

TEST_CASE("UploadQueue full update only supersedes the same texture") {
  UploadQueue q;
  const TextureDesc desc{2, 2, PixelFormat::R8};
  const std::vector<std::byte> one(1, std::byte{1}), full(4, std::byte{2});
  q.add(TextureId{5}, desc, 0, 0, 1, 1, one);
  q.add(TextureId{6}, desc, 0, 0, 2, 2, full);
  REQUIRE(q.pending().size() == 2);
  CHECK(q.pending()[0].id == TextureId{5});
  CHECK(!q.pending()[0].cycle);
  CHECK(q.pending()[1].cycle);
}

TEST_CASE("UploadQueue premultiplies RGBA8 copies and forget drops pending uploads") {
  UploadQueue q;
  const TextureDesc rgba{1, 1, PixelFormat::RGBA8};
  auto src = bytes({255, 0, 0, 128});
  q.add(TextureId{7}, rgba, 0, 0, 1, 1, src);
  REQUIRE(q.pending().size() == 1);
  CHECK(q.pending()[0].pixels == bytes({128, 0, 0, 128}));
  CHECK(src == bytes({255, 0, 0, 128}));  // caller data untouched
  q.add(TextureId{8}, {2, 2, PixelFormat::R8}, 0, 0, 1, 1, std::span(src).first(1));
  q.forget(TextureId{7});
  REQUIRE(q.pending().size() == 1);
  CHECK(q.pending()[0].id == TextureId{8});
  CHECK(q.pending()[0].pixels == bytes({255}));  // R8 is not premultiplied
  CHECK(q.totalBytes() == 1);
}

TEST_CASE("UploadQueue rejects invalid regions and sizes") {
  UploadQueue q;
  const TextureDesc d{4, 4, PixelFormat::R8};
  const std::vector<std::byte> b16(16), b4(4), b3(3);
  CHECK(!q.add(TextureId{1}, d, 0, 0, 2, 2, b3));    // wrong size
  CHECK(!q.add(TextureId{1}, d, 0, 0, 2, 2, b16));   // wrong size
  CHECK(!q.add(TextureId{1}, d, 0, 0, 0, 2, {}));    // w == 0
  CHECK(!q.add(TextureId{1}, d, 0, 0, 2, -2, b4));   // h < 0
  CHECK(!q.add(TextureId{1}, d, -1, 0, 2, 2, b4));   // x < 0
  CHECK(!q.add(TextureId{1}, d, 0, -1, 2, 2, b4));   // y < 0
  CHECK(!q.add(TextureId{1}, d, 3, 0, 2, 2, b4));    // x + w > width
  CHECK(!q.add(TextureId{1}, d, 0, 3, 2, 2, b4));    // y + h > height
  CHECK(!q.add(TextureId{1}, {2, 2, PixelFormat::RGBA8}, 0, 0, 2, 2, b4));  // RGBA8 needs 16
  CHECK(q.pending().empty());
  CHECK(q.totalBytes() == 0);
  CHECK(q.add(TextureId{1}, d, 2, 2, 2, 2, b4));
  CHECK(q.pending().size() == 1);
}

TEST_CASE("UploadQueue add then forget leaves it empty, and forget with nothing is harmless") {
  UploadQueue q;
  q.forget(TextureId{3});
  CHECK(q.pending().empty());
  CHECK(q.totalBytes() == 0);
  const std::vector<std::byte> px(4);
  REQUIRE(q.add(TextureId{3}, {2, 2, PixelFormat::R8}, 0, 0, 2, 2, px));
  q.forget(TextureId{3});
  CHECK(q.pending().empty());
  CHECK(q.totalBytes() == 0);
}
