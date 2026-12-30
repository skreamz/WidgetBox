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
    vec4 viewport; // xy: target size in px; zw: the target's origin in inPos's pixel space (an
                   // offscreen layer's or capture's window-pixel origin; 0 for a window)
    vec4 turn;     // a column-major 2x2 applied to clip-space xy: the identity, or the turn of a
                   // pre-rotated target (viewport is then its upright size; vPos stays upright)
};

void main() {
    vUv = inUv;
    vColor = inColor;
    vPos = inPos;
    vec2 p = inPos - viewport.zw;
    vec2 ndc = vec2(p.x / viewport.x * 2.0 - 1.0, 1.0 - p.y / viewport.y * 2.0);
    gl_Position = vec4(mat2(turn.xy, turn.zw) * ndc, 0.0, 1.0);
}
