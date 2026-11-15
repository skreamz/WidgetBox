#version 450
// WidgetBox separable Gaussian blur and disc dilate (3c), shared by the GPU renderers with
// ui.vert and its vertex layout unchanged (a quad over the pass target). The uniforms are
// filled by wb::detail::blurUniforms (widgetbox/detail/effect_plan.hpp, BlurUniforms). Resource
// layout as SDL_GPU expects it: the source at set 2, binding 0 (linear filtering, clamp to
// edge); the uniform buffer at set 3, binding 0.
//
// A pass reads its source and writes its destination over the same pass target, both textures'
// top-left at the target's origin and the viewport at the destination's origin, so a fragment's
// gl_FragCoord.xy is also its source texel's centre. Sample positions clamp to srcRect (texel
// centres inside it), so a pooled texture larger than the target is never read outside it.
//
// Modes (mode):
//   0 Gaussian  along `dir`, sigma = `sigma`: the centre texel, then `taps - 1` linear-filtered
//               pairs per side (texels 2k - 1 and 2k at their weighted offset), weights
//               exp(-x^2 / (2 sigma^2)) normalised to 1. All four premultiplied channels blur.
//               A sigma below 1e-3 copies the source.
//   1 Dilate    the maximum alpha over a disc of `radius` texels: each texel within
//               min(taps, 64) on both axes weighs clamp(radius + 0.5 - distance, 0, 1), so the
//               disc's edge is antialiased. Writes the alpha to all four channels (white,
//               premultiplied); layer.frag reads only the alpha.

layout(location = 0) in vec2 vUv;    // unused; the interface matches ui.frag's
layout(location = 1) in vec4 vColor; // unused
layout(location = 2) in vec2 vPos;   // unused

layout(location = 0) out vec4 outColor;

layout(set = 2, binding = 0) uniform sampler2D src;

layout(set = 3, binding = 0, std140) uniform BlurUniforms {
    vec2 dir;
    float sigma;
    float radius;
    vec4 srcRect; // x0, y0, x1, y1 in texels
    int mode;
    int taps;
    int pad0;
    int pad1;
} u;

vec4 sampleAt(vec2 p) {
    vec2 lo = u.srcRect.xy + 0.5;
    vec2 hi = max(u.srcRect.zw - 0.5, lo);
    return texture(src, clamp(p, lo, hi) / vec2(textureSize(src, 0)));
}

void main() {
    vec2 p = gl_FragCoord.xy;
    if (u.mode == 1) {
        int r = clamp(u.taps, 0, 64);
        ivec2 c = ivec2(floor(p));
        ivec2 lo = ivec2(u.srcRect.xy);
        ivec2 hi = ivec2(u.srcRect.zw) - 1;
        float m = 0.0;
        for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
                float w = clamp(u.radius + 0.5 - length(vec2(dx, dy)), 0.0, 1.0);
                ivec2 q = c + ivec2(dx, dy);
                if (w <= 0.0 || any(lessThan(q, lo)) || any(greaterThan(q, hi))) continue;
                m = max(m, texelFetch(src, q, 0).a * w);
            }
        }
        outColor = vec4(m);
        return;
    }
    vec4 acc = sampleAt(p);
    if (u.sigma < 1e-3) {
        outColor = acc;
        return;
    }
    float k2 = 1.0 / (2.0 * u.sigma * u.sigma);
    float sum = 1.0;
    int taps = clamp(u.taps, 1, 49);
    for (int k = 1; k < taps; ++k) {
        float i = float(2 * k - 1);
        float g1 = exp(-i * i * k2);
        float g2 = exp(-(i + 1.0) * (i + 1.0) * k2);
        float w = g1 + g2;
        if (w <= 0.0) break;
        float off = (i * g1 + (i + 1.0) * g2) / w;
        acc += w * (sampleAt(p + u.dir * off) + sampleAt(p - u.dir * off));
        sum += 2.0 * w;
    }
    outColor = acc / sum;
}
