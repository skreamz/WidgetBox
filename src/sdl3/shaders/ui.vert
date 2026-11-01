#version 450
// WidgetBox UI vertex shader. Vulkan resource layout as SDL_GPU expects it:
// vertex uniform buffer at set 1, binding 0.

layout(location = 0) in vec2 inPos;   // physical px
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColor; // UBYTE4_NORM: straight alpha, sRGB-encoded

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;
layout(location = 2) out vec2 vPos;   // physical px (ui.frag no longer reads it: shadows use vUv)

layout(set = 1, binding = 0) uniform VertexUniforms {
    vec4 viewport; // xy: target size in px
};

void main() {
    vUv = inUv;
    vColor = inColor;
    vPos = inPos;
    gl_Position = vec4(inPos.x / viewport.x * 2.0 - 1.0, 1.0 - inPos.y / viewport.y * 2.0, 0.0, 1.0);
}
