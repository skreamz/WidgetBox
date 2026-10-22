#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>

#include "draw_plan.hpp"

using namespace wb;
using namespace wb::sdl3::detail;

namespace {
std::optional<PixelFormat> formats(TextureId id) {
  if (id == TextureId{2}) return PixelFormat::R8;
  if (id == TextureId{3}) return PixelFormat::RGBA8;
  return std::nullopt;
}

DrawCmd cmd(Effect e, TextureId t, std::uint32_t off = 0, std::uint32_t count = 6) {
  DrawCmd c;
  c.effect = e;
  c.texture = t;
  c.clip = {0, 0, 64, 64};
  c.indexOffset = off;
  c.indexCount = count;
  return c;
}

DrawList listOf(std::initializer_list<DrawCmd> cmds, std::size_t indices = 64) {
  DrawList l;
  l.indices.assign(indices, 0);
  l.commands = cmds;
  return l;
}

std::vector<std::byte> bytes(std::initializer_list<int> v) {
  std::vector<std::byte> out;
  for (int x : v) out.push_back(static_cast<std::byte>(x));
  return out;
}
}  // namespace

TEST_CASE("scissorFor rounds outward and clamps to the target") {
  auto s = scissorFor({10.5f, 10.5f, 20, 20}, 64, 64);
  REQUIRE(s);
  CHECK(s->x == 10);
  CHECK(s->y == 10);
  CHECK(s->w == 21);
  CHECK(s->h == 21);
  s = scissorFor({-5, -5, 1000, 1000}, 64, 32);
  REQUIRE(s);
  CHECK(s->x == 0);
  CHECK(s->y == 0);
  CHECK(s->w == 64);
  CHECK(s->h == 32);
  CHECK(!scissorFor({70, 0, 10, 10}, 64, 64));
  CHECK(!scissorFor({0, 0, 0, 10}, 64, 64));
  CHECK(!scissorFor({std::nanf(""), 0, 10, 10}, 64, 64));
  CHECK(!scissorFor({0, 0, 10, 10}, 0, 64));
}

TEST_CASE("scissorFor tolerates infinite inputs") {
  const float inf = std::numeric_limits<float>::infinity();
  auto s = scissorFor({-inf, -inf, inf, inf}, 64, 64);  // x + w is NaN: rejected
  CHECK(!s);
  s = scissorFor({0, 0, inf, inf}, 64, 48);
  REQUIRE(s);
  CHECK(s->w == 64);
  CHECK(s->h == 48);
}

TEST_CASE("planDraws picks the mode from the effect and the texture format") {
  DrawCmd shadow = cmd(Effect::Shadow, TextureId::Invalid);
  shadow.shadowRect = {16, 16, 32, 32};
  shadow.shadowParams = {8, 8};
  DrawList l = listOf({cmd(Effect::Solid, TextureId::Invalid), cmd(Effect::Textured, TextureId{2}),
                       cmd(Effect::Textured, TextureId{3}), cmd(Effect::SdfText, TextureId{2}),
                       cmd(Effect::SdfText, TextureId{3}), shadow});
  auto d = planDraws(l, 64, 64, true, formats);
  REQUIRE(d.size() == 6);
  CHECK(d[0].uniforms.mode == 0);
  CHECK(d[0].texture == TextureId{1});
  CHECK(d[1].uniforms.mode == 2);
  CHECK(d[1].texture == TextureId{2});
  CHECK(d[2].uniforms.mode == 1);
  CHECK(d[2].texture == TextureId{3});
  CHECK(d[3].uniforms.mode == 3);
  CHECK(d[4].uniforms.mode == 3);
  CHECK(d[4].texture == TextureId{3});
  CHECK(d[5].uniforms.mode == 4);
  CHECK(d[5].texture == TextureId{1});
  CHECK(d[5].uniforms.shadowRect[0] == 16);
  CHECK(d[5].uniforms.shadowRect[1] == 16);
  CHECK(d[5].uniforms.shadowRect[2] == 48);
  CHECK(d[5].uniforms.shadowRect[3] == 48);
  CHECK(d[5].uniforms.params[0] == 8);
  CHECK(d[5].uniforms.params[1] == 4);
  for (const auto& p : d) CHECK(p.uniforms.outputLinear == 1);
  d = planDraws(l, 64, 64, false, formats);
  for (const auto& p : d) CHECK(p.uniforms.outputLinear == 0);
  CHECK(d[1].indexOffset == 0);
  CHECK(d[1].indexCount == 6);
  CHECK(d[1].scissor.w == 64);
}

TEST_CASE("planDraws skips Textured and SdfText with unknown or Invalid textures") {
  DrawList l = listOf({cmd(Effect::Textured, TextureId{99}), cmd(Effect::Textured, TextureId::Invalid)});
  CHECK(planDraws(l, 64, 64, false, formats).empty());
  l = listOf({cmd(Effect::SdfText, TextureId{99}), cmd(Effect::SdfText, TextureId::Invalid)});
  CHECK(planDraws(l, 64, 64, false, formats).empty());
  l = listOf({cmd(Effect::Textured, TextureId{1}), cmd(Effect::Textured, TextureId{99})});
  auto d = planDraws(l, 64, 64, false, formats);
  REQUIRE(d.size() == 1);  // explicit white texture still draws, as RGBA
  CHECK(d[0].texture == TextureId{1});
  CHECK(d[0].uniforms.mode == 1);
}

TEST_CASE("planDraws skips empty, clipped-away and out-of-range commands") {
  DrawCmd away = cmd(Effect::Solid, TextureId::Invalid);
  away.clip = {100, 100, 10, 10};
  DrawList l = listOf({cmd(Effect::Solid, TextureId::Invalid, 0, 0), away,
                       cmd(Effect::Solid, TextureId::Invalid, 60, 6),
                       cmd(Effect::Solid, TextureId::Invalid, 0xFFFFFFFFu, 6)});
  CHECK(planDraws(l, 64, 64, false, formats).empty());
  l.commands = {cmd(Effect::Solid, TextureId::Invalid, 58, 6)};  // exactly fits
  CHECK(planDraws(l, 64, 64, false, formats).size() == 1);
}

TEST_CASE("planDraws clamps a negative or NaN blur to sigma 0") {
  DrawCmd neg = cmd(Effect::Shadow, TextureId::Invalid);
  neg.shadowRect = {1, 1, 2, 2};
  neg.shadowParams = {3, -10};
  DrawCmd nan = neg;
  nan.shadowParams = {3, std::nanf("")};
  auto d = planDraws(listOf({neg, nan}), 64, 64, false, formats);
  REQUIRE(d.size() == 2);
  CHECK(d[0].uniforms.params[0] == 3);
  CHECK(d[0].uniforms.params[1] == 0);
  CHECK(d[1].uniforms.params[1] == 0);
}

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

TEST_CASE("premultiplyRgba8") {
  auto px = bytes({255, 0, 0, 128, 10, 20, 30, 0, 1, 2, 3, 255});
  premultiplyRgba8(px);
  CHECK(px == bytes({128, 0, 0, 128, 0, 0, 0, 0, 1, 2, 3, 255}));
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
