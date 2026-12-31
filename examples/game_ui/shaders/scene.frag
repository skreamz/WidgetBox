#version 450
#extension GL_GOOGLE_include_directive : require
// Untextured scene fragment shader; no resources, so it serves both the SDL and the Vulkan scene.
#include "scene_common.glsl"

layout(location = 0) in vec4 vColor;
layout(location = 1) in vec2 vUv;
layout(location = 2) in float vLight;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = sceneShade(vColor, vLight);
}
