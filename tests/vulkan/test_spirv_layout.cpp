#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <span>
#include <utility>
#include <vector>

#include "shaders.hpp"
#include "widgetbox/detail/effect_plan.hpp"

using wb::vulkan::detail::ShaderStage;
using wb::vulkan::detail::spirv;

namespace wb::vulkan::test {
// tests/shaders/compiled/custom_tint.frag.spv, embedded by tests/CMakeLists.txt.
extern const unsigned char custom_tint_frag_spv[];
extern const std::size_t custom_tint_frag_spv_size;
}  // namespace wb::vulkan::test

namespace {

constexpr std::uint32_t kMagic = 0x07230203u;
constexpr std::uint32_t kOpTypeStruct = 30, kOpTypePointer = 32, kOpVariable = 59, kOpDecorate = 71,
                        kOpMemberDecorate = 72;
constexpr std::uint32_t kDecorationLocation = 30, kDecorationBinding = 33, kDecorationDescriptorSet = 34,
                        kDecorationOffset = 35;
constexpr std::uint32_t kStorageInput = 1;

struct Layout {
  std::set<std::pair<std::uint32_t, std::uint32_t>> bindings;  // (set, binding)
  std::set<std::uint32_t> inputLocations;
  // The member offsets of the block at (set, binding), in member order.
  std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::size_t>> blockOffsets;
  bool wellFormed = true;
};

// Walks the module's instructions: header of 5 words, then (wordCount << 16 | opcode) each.
Layout scan(std::span<const std::uint32_t> words) {
  Layout out;
  std::map<std::uint32_t, std::uint32_t> set, binding, location;
  std::set<std::uint32_t> inputs;
  std::map<std::uint32_t, std::uint32_t> pointee, variableType;   // pointer -> type, variable -> pointer
  std::map<std::uint32_t, std::uint32_t> memberCount;             // struct -> members
  std::map<std::uint32_t, std::map<std::uint32_t, std::uint32_t>> offsets;  // struct -> member -> offset
  std::size_t i = 5;
  while (i < words.size()) {
    const std::uint32_t count = words[i] >> 16, op = words[i] & 0xffffu;
    if (count == 0 || i + count > words.size()) {
      out.wellFormed = false;
      return out;
    }
    if (op == kOpDecorate && count >= 4) {
      const std::uint32_t target = words[i + 1], decoration = words[i + 2], value = words[i + 3];
      if (decoration == kDecorationDescriptorSet) set[target] = value;
      if (decoration == kDecorationBinding) binding[target] = value;
      if (decoration == kDecorationLocation) location[target] = value;
    }
    if (op == kOpMemberDecorate && count >= 5 && words[i + 3] == kDecorationOffset)
      offsets[words[i + 1]][words[i + 2]] = words[i + 4];
    if (op == kOpTypeStruct && count >= 2) memberCount[words[i + 1]] = count - 2;
    if (op == kOpTypePointer && count >= 4) pointee[words[i + 1]] = words[i + 3];
    if (op == kOpVariable && count >= 4) variableType[words[i + 2]] = words[i + 1];
    if (op == kOpVariable && count >= 4 && words[i + 3] == kStorageInput) inputs.insert(words[i + 2]);
    i += count;
  }
  for (const auto& [id, s] : set) {
    const auto b = binding.find(id);
    const std::pair<std::uint32_t, std::uint32_t> key{s, b == binding.end() ? ~0u : b->second};
    out.bindings.insert(key);
    const auto v = variableType.find(id);
    if (v == variableType.end()) continue;
    const auto t = pointee.find(v->second);
    if (t == pointee.end() || !memberCount.contains(t->second)) continue;
    std::vector<std::size_t>& list = out.blockOffsets[key];
    const auto& members = offsets[t->second];
    for (std::uint32_t m = 0; m < memberCount[t->second]; ++m) {
      const auto o = members.find(m);
      list.push_back(o == members.end() ? ~0u : o->second);
    }
  }
  for (std::uint32_t id : inputs) {
    const auto l = location.find(id);
    if (l != location.end()) out.inputLocations.insert(l->second);
  }
  return out;
}

std::vector<std::uint32_t> words(const unsigned char* bytes, std::size_t size) {
  std::vector<std::uint32_t> out(size / sizeof(std::uint32_t));
  std::memcpy(out.data(), bytes, out.size() * sizeof(std::uint32_t));
  return out;
}

using Bindings = std::set<std::pair<std::uint32_t, std::uint32_t>>;
using Offsets = std::vector<std::size_t>;

}  // namespace

TEST_CASE("the shared SPIR-V uses the descriptor sets the pipeline layout expects") {
  const auto vert = spirv(ShaderStage::Vertex);
  const auto frag = spirv(ShaderStage::Fragment);
  REQUIRE(vert.size() > 5);
  REQUIRE(frag.size() > 5);
  CHECK(vert[0] == kMagic);
  CHECK(frag[0] == kMagic);

  const Layout v = scan(vert);
  const Layout f = scan(frag);
  REQUIRE(v.wellFormed);
  REQUIRE(f.wellFormed);
  CHECK(v.bindings == Bindings{{1u, 0u}});
  CHECK(f.bindings == Bindings{{2u, 0u}, {3u, 0u}});
  CHECK(v.inputLocations == std::set<std::uint32_t>{0u, 1u, 2u});
  // VertexUniforms: vec4 viewport, vec4 turn.
  const Offsets expected{0u, 16u};
  CHECK(v.blockOffsets.at({1u, 0u}) == expected);
}

TEST_CASE("layer.frag binds three samplers at set 2 and LayerUniforms at set 3 with the planner's offsets") {
  using wb::detail::LayerUniforms;
  const auto frag = wb::vulkan::detail::layerFragSpirv();
  REQUIRE(frag.size() > 5);
  CHECK(frag[0] == kMagic);
  const Layout f = scan(frag);
  REQUIRE(f.wellFormed);
  CHECK(f.bindings == Bindings{{2u, 0u}, {2u, 1u}, {2u, 2u}, {3u, 0u}});
  // The same interface as ui.frag, so every backend links it with ui.vert.
  CHECK(f.inputLocations == std::set<std::uint32_t>{0u, 1u, 2u});
  const Offsets expected{offsetof(LayerUniforms, rect),     offsetof(LayerUniforms, color),
                         offsetof(LayerUniforms, spreadColor), offsetof(LayerUniforms, params),
                         offsetof(LayerUniforms, params2),  offsetof(LayerUniforms, mode),
                         offsetof(LayerUniforms, output),   offsetof(LayerUniforms, colorKind),
                         offsetof(LayerUniforms, spreadKind), offsetof(LayerUniforms, params3),
                         offsetof(LayerUniforms, frame)};
  CHECK(f.blockOffsets.at({3u, 0u}) == expected);
  CHECK(expected.back() + 16 == sizeof(LayerUniforms));
}

TEST_CASE("blur.frag binds one sampler and BlurUniforms with the planner's offsets") {
  using wb::detail::BlurUniforms;
  const auto frag = wb::vulkan::detail::blurFragSpirv();
  REQUIRE(frag.size() > 5);
  CHECK(frag[0] == kMagic);
  const Layout f = scan(frag);
  REQUIRE(f.wellFormed);
  CHECK(f.bindings == Bindings{{2u, 0u}, {3u, 0u}});
  CHECK(f.inputLocations == std::set<std::uint32_t>{0u, 1u, 2u});
  const Offsets expected{offsetof(BlurUniforms, dir),     offsetof(BlurUniforms, sigma),
                         offsetof(BlurUniforms, radius),  offsetof(BlurUniforms, srcRect),
                         offsetof(BlurUniforms, mode),    offsetof(BlurUniforms, taps),
                         offsetof(BlurUniforms, first),   offsetof(BlurUniforms, last)};
  CHECK(f.blockOffsets.at({3u, 0u}) == expected);
  CHECK(expected.back() + 4 == sizeof(BlurUniforms));
}

TEST_CASE("custom_effect.glsl declares CustomUniforms with the planner's offsets") {
  using wb::detail::CustomUniforms;
  const auto frag = words(wb::vulkan::test::custom_tint_frag_spv, wb::vulkan::test::custom_tint_frag_spv_size);
  REQUIRE(frag.size() > 5);
  CHECK(frag[0] == kMagic);
  const Layout f = scan(frag);
  REQUIRE(f.wellFormed);
  CHECK(f.bindings == Bindings{{2u, 0u}, {2u, 1u}, {2u, 2u}, {3u, 0u}});
  CHECK(f.inputLocations == std::set<std::uint32_t>{0u, 1u, 2u});
  // GLSL members: rect, layerRect, time, opacity, scale, state, vec4 params[4], version,
  // outputMode (C++ `output`: a reserved word in GLSL), sdrWhiteScale, pad, vec4 pad2[3] (std140
  // arrays stride 16, so the C++ float arrays are vec4 arrays here).
  const Offsets expected{offsetof(CustomUniforms, rect),    offsetof(CustomUniforms, layerRect),
                         offsetof(CustomUniforms, time),    offsetof(CustomUniforms, opacity),
                         offsetof(CustomUniforms, scale),   offsetof(CustomUniforms, state),
                         offsetof(CustomUniforms, params),  offsetof(CustomUniforms, version),
                         offsetof(CustomUniforms, output),  offsetof(CustomUniforms, sdrWhiteScale),
                         offsetof(CustomUniforms, pad),     offsetof(CustomUniforms, pad2)};
  CHECK(f.blockOffsets.at({3u, 0u}) == expected);
  CHECK(offsetof(CustomUniforms, pad2) + 48 == sizeof(CustomUniforms));
}
