#version 450
#extension GL_GOOGLE_include_directive : require
// Scene vertex shader, Vulkan host layout: set 0, binding 0 is a UNIFORM_BUFFER_DYNAMIC (one
// 256-byte-aligned entry per draw).
#include "scene_common.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inColor;
layout(location = 3) in vec2 inUv;

layout(location = 0) out vec4 vColor;  // vertex colour times tint, sRGB-encoded
layout(location = 1) out vec2 vUv;
layout(location = 2) out float vLight;

layout(set = 0, binding = 0) uniform Scene {
    SceneUniforms u;
};

void main() {
    vec4 world = u.model * vec4(inPos, 1.0);
    gl_Position = u.viewProj * world;
    vec3 n = normalize(mat3(u.model) * inNormal);
    vColor = inColor * u.tint;
    vUv = inUv;
    vLight = sceneLight(n, u.lightDir.xyz);
}
