#version 450
#extension GL_GOOGLE_include_directive : require
// A test-only stage (tests only): writes hashNoise(x, y, seed) of src/shaders/noise.glsl, the
// shaders' own copy, as its 24-bit integer value (value * 2^24) split over r, g and b (high byte
// first), so a test reads it back from an RGBA8_UNORM target exactly and compares it with
// wb::detail::hashNoise. Pairs with ui.vert. Compiled by tools/compile_shaders.cmake
// (WB_TEST_SHADERS) into tests/shaders/compiled/.
#include "../../src/shaders/noise.glsl"

layout(location = 0) in vec2 vUv;    // unused; the interface matches ui.vert's outputs
layout(location = 1) in vec4 vColor; // unused
layout(location = 2) in vec2 vPos;   // unused

layout(location = 0) out vec4 outColor;

layout(set = 3, binding = 0, std140) uniform NoiseUniforms {
    uvec4 xySeed; // x, y, seed, unused
} u;

void main() {
    uint v = uint(hashNoise(u.xySeed.x, u.xySeed.y, u.xySeed.z) * 16777216.0);
    outColor = vec4(float((v >> 16u) & 255u), float((v >> 8u) & 255u), float(v & 255u), 255.0) / 255.0;
}
