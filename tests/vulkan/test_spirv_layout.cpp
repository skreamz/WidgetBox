#include <doctest/doctest.h>

#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <utility>

#include "shaders.hpp"

using wb::vulkan::detail::ShaderStage;
using wb::vulkan::detail::spirv;

namespace {

constexpr std::uint32_t kMagic = 0x07230203u;
constexpr std::uint32_t kOpVariable = 59, kOpDecorate = 71;
constexpr std::uint32_t kDecorationLocation = 30, kDecorationBinding = 33, kDecorationDescriptorSet = 34;
constexpr std::uint32_t kStorageInput = 1;

struct Layout {
  std::set<std::pair<std::uint32_t, std::uint32_t>> bindings;  // (set, binding)
  std::set<std::uint32_t> inputLocations;
  bool wellFormed = true;
};

// Walks the module's instructions: header of 5 words, then (wordCount << 16 | opcode) each.
Layout scan(std::span<const std::uint32_t> words) {
  Layout out;
  std::map<std::uint32_t, std::uint32_t> set, binding, location;
  std::set<std::uint32_t> inputs;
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
    if (op == kOpVariable && count >= 4 && words[i + 3] == kStorageInput) inputs.insert(words[i + 2]);
    i += count;
  }
  for (const auto& [id, s] : set) {
    const auto b = binding.find(id);
    out.bindings.insert({s, b == binding.end() ? ~0u : b->second});
  }
  for (std::uint32_t id : inputs) {
    const auto l = location.find(id);
    if (l != location.end()) out.inputLocations.insert(l->second);
  }
  return out;
}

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
  using Bindings = std::set<std::pair<std::uint32_t, std::uint32_t>>;
  CHECK(v.bindings == Bindings{{1u, 0u}});
  CHECK(f.bindings == Bindings{{2u, 0u}, {3u, 0u}});
  CHECK(v.inputLocations == std::set<std::uint32_t>{0u, 1u, 2u});
}
