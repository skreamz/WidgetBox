#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <vector>

#include "widgetbox/detail/render_plan.hpp"

using namespace wb;
using namespace wb::detail;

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

std::vector<PlannedDraw> plan(const DrawList& l, int w, int h, OutputMode output, float sdrWhiteScale = 1.f) {
  std::vector<PlannedDraw> out;
  planDraws(l, w, h, output, sdrWhiteScale, formats, out);
  return out;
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
  auto d = plan(l, 64, 64, OutputMode::Linear);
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
  for (const auto& p : d) CHECK(p.uniforms.output == 1);
  d = plan(l, 64, 64, OutputMode::Encoded);
  for (const auto& p : d) CHECK(p.uniforms.output == 0);
  CHECK(d[1].indexOffset == 0);
  CHECK(d[1].indexCount == 6);
  CHECK(d[1].scissor.w == 64);
}

TEST_CASE("planDraws skips Textured and SdfText with unknown or Invalid textures") {
  DrawList l = listOf({cmd(Effect::Textured, TextureId{99}), cmd(Effect::Textured, TextureId::Invalid)});
  CHECK(plan(l, 64, 64, OutputMode::Encoded).empty());
  l = listOf({cmd(Effect::SdfText, TextureId{99}), cmd(Effect::SdfText, TextureId::Invalid)});
  CHECK(plan(l, 64, 64, OutputMode::Encoded).empty());
  l = listOf({cmd(Effect::Textured, TextureId{1}), cmd(Effect::Textured, TextureId{99})});
  auto d = plan(l, 64, 64, OutputMode::Encoded);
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
  CHECK(plan(l, 64, 64, OutputMode::Encoded).empty());
  l.commands = {cmd(Effect::Solid, TextureId::Invalid, 58, 6)};  // exactly fits
  CHECK(plan(l, 64, 64, OutputMode::Encoded).size() == 1);
}

TEST_CASE("each planned draw names the command it was planned from") {
  DrawCmd away = cmd(Effect::Solid, TextureId::Invalid, 6);
  away.clip = {100, 100, 10, 10};
  const DrawList l = listOf({cmd(Effect::Solid, TextureId::Invalid, 0, 0), cmd(Effect::Solid, TextureId::Invalid, 0),
                             away, cmd(Effect::Textured, TextureId{3}, 12)});
  const auto out = plan(l, 64, 64, OutputMode::Encoded);
  REQUIRE(out.size() == 2);
  CHECK(out[0].command == 1);
  CHECK(out[1].command == 3);
}

TEST_CASE("planDraws clamps a negative or NaN blur to sigma 0") {
  DrawCmd neg = cmd(Effect::Shadow, TextureId::Invalid);
  neg.shadowRect = {1, 1, 2, 2};
  neg.shadowParams = {3, -10};
  DrawCmd nan = neg;
  nan.shadowParams = {3, std::nanf("")};
  auto d = plan(listOf({neg, nan}), 64, 64, OutputMode::Encoded);
  REQUIRE(d.size() == 2);
  CHECK(d[0].uniforms.params[0] == 3);
  CHECK(d[0].uniforms.params[1] == 0);
  CHECK(d[1].uniforms.params[1] == 0);
}

TEST_CASE("premultiplyRgba8") {
  auto px = bytes({255, 0, 0, 128, 10, 20, 30, 0, 1, 2, 3, 255});
  premultiplyRgba8(px);
  CHECK(px == bytes({128, 0, 0, 128, 0, 0, 0, 0, 1, 2, 3, 255}));
}

TEST_CASE("planDraws reuses the output vector") {
  DrawList l;
  l.indices.assign(60, 0);
  for (std::uint32_t i = 0; i < 10; ++i) l.commands.push_back(cmd(Effect::Solid, TextureId::Invalid, i * 6));
  std::vector<PlannedDraw> out;
  planDraws(l, 64, 64, OutputMode::Encoded, 1.f, formats, out);
  REQUIRE(out.size() == 10);
  const std::size_t capacity = out.capacity();
  const PlannedDraw* data = out.data();
  planDraws(l, 64, 64, OutputMode::Encoded, 1.f, formats, out);
  CHECK(out.size() == 10);
  CHECK(out.capacity() == capacity);
  CHECK(out.data() == data);
}

TEST_CASE("LinearScaled output carries the SDR white scale") {
  DrawList l = listOf({cmd(Effect::Solid, TextureId::Invalid), cmd(Effect::Textured, TextureId{3}),
                       cmd(Effect::SdfText, TextureId{2})});
  auto d = plan(l, 64, 64, OutputMode::LinearScaled, 2.5f);
  REQUIRE(d.size() == 3);
  for (const auto& p : d) {
    CHECK(p.uniforms.output == 2);
    CHECK(p.uniforms.params[2] == 2.5f);
  }
  d = plan(l, 64, 64, OutputMode::Encoded, 2.5f);
  REQUIRE(d.size() == 3);
  for (const auto& p : d) CHECK(p.uniforms.output == 0);
  d = plan(l, 64, 64, OutputMode::Linear, 2.5f);
  REQUIRE(d.size() == 3);
  for (const auto& p : d) CHECK(p.uniforms.output == 1);
}

TEST_CASE("a non-finite or non-positive SDR white scale is 1") {
  const DrawList l = listOf({cmd(Effect::Solid, TextureId::Invalid)});
  for (const float scale : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 0.f,
                            -3.f}) {
    CAPTURE(scale);
    const auto d = plan(l, 64, 64, OutputMode::LinearScaled, scale);
    REQUIRE(d.size() == 1);
    CHECK(d[0].uniforms.params[2] == 1.f);
  }
}

TEST_CASE("the uniform block is 48 bytes with the scale in params.z") {
  static_assert(sizeof(FragmentUniforms) == 48);
  CHECK(offsetof(FragmentUniforms, params) == 16);
  CHECK(offsetof(FragmentUniforms, mode) == 32);
}

TEST_CASE("planDraws without effects skips composites and with effects emits them in order") {
  DrawCmd content = cmd(Effect::Solid, TextureId::Invalid, 0, 6);
  content.layer = 1;
  DrawCmd layer = cmd(Effect::Layer, TextureId::Invalid, 6, 6);
  layer.ref = 1;
  DrawCmd backdrop = cmd(Effect::Backdrop, TextureId::Invalid, 18, 6);
  backdrop.ref = 2;
  DrawCmd dangling = cmd(Effect::Layer, TextureId::Invalid, 24, 6);
  dangling.ref = 3;  // names no entry
  DrawCmd unset = cmd(Effect::Backdrop, TextureId::Invalid, 24, 6);  // ref 0
  DrawList l = listOf({content, layer, cmd(Effect::Solid, TextureId::Invalid, 12, 6), backdrop, dangling, unset});
  l.layers.resize(2);
  l.layers[1].fx.backdrop.radius = 4;
  l.layers[1].fx.backdropRect = {10, 10, 20, 20};

  std::vector<PlannedDraw> out;
  planDraws(l, 64, 64, OutputMode::Linear, 1.f, formats, out);
  REQUIRE(out.size() == 2);
  CHECK(out[0].uniforms.mode == static_cast<std::int32_t>(FragMode::Solid));
  CHECK(out[0].owner == 1);
  CHECK(out[1].indexOffset == 12);
  CHECK(out[1].owner == 0);

  planDraws(l, 64, 64, OutputMode::Linear, 1.f, formats, out, true);
  REQUIRE(out.size() == 4);
  CHECK(out[0].indexOffset == 0);
  CHECK(out[1].uniforms.mode == static_cast<std::int32_t>(FragMode::Layer));
  CHECK(out[1].layer == 0);
  CHECK(out[1].owner == 0);
  CHECK(out[1].indexOffset == 6);
  CHECK(out[1].texture == TextureId::Invalid);
  CHECK(out[1].uniforms.output == 1);
  CHECK(out[2].indexOffset == 12);
  CHECK(out[2].layer == 0);
  CHECK(out[3].uniforms.mode == static_cast<std::int32_t>(FragMode::Backdrop));
  CHECK(out[3].layer == 1);
  CHECK(out[3].indexOffset == 18);
  CHECK(out[3].texture == TextureId::Invalid);
}

TEST_CASE("planDraws with effects skips a composite whose entry is of the other kind") {
  DrawCmd backdrop = cmd(Effect::Backdrop, TextureId::Invalid, 0, 6);
  backdrop.ref = 1;  // a layer entry: empty backdropRect
  DrawCmd layer = cmd(Effect::Layer, TextureId::Invalid, 6, 6);
  layer.ref = 2;  // a backdrop entry
  DrawCmd good = cmd(Effect::Backdrop, TextureId::Invalid, 12, 6);
  good.ref = 2;
  DrawList l = listOf({backdrop, layer, good});
  l.layers.resize(2);
  l.layers[1].fx.backdropRect = {10, 10, 20, 20};
  std::vector<PlannedDraw> out;
  planDraws(l, 64, 64, OutputMode::Encoded, 1.f, formats, out, true);
  REQUIRE(out.size() == 1);
  CHECK(out[0].indexOffset == 12);
  CHECK(out[0].layer == 1);
}

TEST_CASE("planDraws carries the filter and never merges across it") {
  DrawCmd nearest = cmd(Effect::Textured, TextureId{3}, 6);
  nearest.filter = TextureFilter::Nearest;
  DrawCmd nearestAgain = cmd(Effect::Textured, TextureId{3}, 12);
  nearestAgain.filter = TextureFilter::Nearest;
  const DrawList l = listOf({cmd(Effect::Textured, TextureId{3}, 0), nearest, nearestAgain,
                             cmd(Effect::Textured, TextureId{3}, 18)});
  const auto out = plan(l, 64, 64, OutputMode::Encoded);
  REQUIRE(out.size() == 4);
  CHECK(out[0].filter == TextureFilter::Linear);
  CHECK(out[1].filter == TextureFilter::Nearest);
  CHECK(out[2].filter == TextureFilter::Nearest);
  CHECK(out[3].filter == TextureFilter::Linear);
  for (std::size_t i = 0; i < out.size(); ++i) {
    CHECK(out[i].command == i);
    CHECK(out[i].indexOffset == 6 * i);
    CHECK(out[i].indexCount == 6);
  }
  // A draw that samples no texture keeps the default.
  const auto solid = plan(listOf({cmd(Effect::Solid, TextureId::Invalid)}), 64, 64, OutputMode::Encoded);
  REQUIRE(solid.size() == 1);
  CHECK(solid[0].filter == TextureFilter::Linear);
}
