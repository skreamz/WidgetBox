#version 450
#extension GL_GOOGLE_include_directive : require
// Terminal-textured scene fragment shader, Vulkan host layout: the sampler is set 0, binding 1.
#include "scene_common.glsl"

layout(location = 0) in vec4 vColor;
layout(location = 1) in vec2 vUv;
layout(location = 2) in float vLight;

layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 1) uniform sampler2D terminal;

void main() {
    outColor = sceneShade(vColor * texture(terminal, vUv), vLight);
}
