#version 450
#extension GL_GOOGLE_include_directive : require
// WidgetBox layer composite (3c), shared by the GPU renderers with ui.vert and its vertex layout
// unchanged. The uniforms are filled by wb::detail::layerUniforms
// (widgetbox/detail/effect_plan.hpp, LayerUniforms and LayerMode). Resource layout as SDL_GPU
// expects it: samplers at set 2, uniform buffer at set 3, binding 0.
//
// Samplers (linear filtering, clamp to edge; texelFetch ignores the filter):
//   binding 0  the layer texture (slot 0): premultiplied, sRGB-encoded (Encoded output)
//   binding 1  the spread: the blurred layer (slot 2) for Glow and DropShadow, the dilated one
//              (slot 1) for Outline; only its alpha is read. White when the layer has no spread.
//   binding 2  Backdrop mode: the blurred backdrop (slot 3), premultiplied, sRGB-encoded.
//              Otherwise unused (bind white).
// Texture coordinates come from the uniforms' rects, never from textureSize alone, so a pooled
// texture larger than its pass target is read only in its top-left target-sized region (its
// size is used only to normalise linear-filtered lookups).
//
// Modes (u.mode, wb::detail::LayerMode):
//   0 Layer          vUv runs 0..1 over u.rect; samples at texel centres with texelFetch, so a
//                    1:1 composite reproduces the layer exactly.
//   1 LayerDeformed  the same, but vUv on a displaced mesh: linear filtering at vUv.
//   2 Backdrop       vUv is the window pixel; samples binding 2 at vUv - params.yz, clamped to
//                    the captured size params3.yz (a larger pooled slot 3 is never read past
//                    it), source-overs the tint (u.color) and clips to the rounded rect u.rect,
//                    radius params.x.
// In Layer and LayerDeformed, in this order (lengths in layer pixels; s is the raster scale
// params3.x). The texture is sampled at vUv * rect size; the patterns (Dissolve's cells, Shine's
// band) are laid out over u.frame, the widget's unclipped frame, at px = vUv * rect size +
// rect.xy - frame.xy, so they stay with the widget while a clip cuts the rect:
//   1. Tint, Desaturate or Shine (u.colorKind) applies to the layer;
//   2. the spread (u.spreadKind) is drawn under it;
//   3. Dissolve (u.colorKind) applies to that combined result, so a removed cell loses its
//      glow, outline or shadow too (ruling R14).
//   Tint        rgb = mix(rgb, color.rgb, amount)
//   Desaturate  rgb = mix(rgb, luma, amount), luma = Rec. 709 weights on the encoded values
//   Dissolve    cells are 8 logical px square (8 s layer px, ruling R16): a pixel whose cell
//               floor(px / (8 s)) has hashNoise(cell, seed) < amount is removed (a cell left of
//               or above the frame is negative; hashNoise takes its int bits as uint); a kept pixel
//               with a removed cell at 2 s px in any of the 8 directions (axes and diagonals)
//               becomes `color` source-over the combined result, within its alpha.
//   Shine       a band `width` px wide (smoothstep falloff to its edges), perpendicular to
//               (cos angle, sin angle) (y down), crossing the frame from fully before it at
//               position 0 to fully past it at 1; adds color.rgb * color.a * band * content alpha.
//   Spread      the spread's alpha, sampled at the texture's pixel - offset (DropShadow), times
//               spreadColor.a (strength included), clamped to 1, tinted spreadColor.rgb, under
//               the content (destination-over).
// Output (u.outputMode, wb::detail::OutputMode) as in ui.frag: Encoded as is; Linear and
// LinearScaled unpremultiply, convert sRGB -> linear (LinearScaled times params2.x) and
// premultiply again. Then the result is multiplied by the vertex colour (white, alpha the
// composite's opacity): that is the only opacity applied (ruling R7).
// Output is premultiplied, blended with ONE, ONE_MINUS_SRC_ALPHA.

#include "noise.glsl"

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor; // white, alpha = opacity (straight)
layout(location = 2) in vec2 vPos;   // unused; declared so the interface matches ui.frag's

layout(location = 0) out vec4 outColor;

layout(set = 2, binding = 0) uniform sampler2D layerTex;
layout(set = 2, binding = 1) uniform sampler2D spreadTex;
layout(set = 2, binding = 2) uniform sampler2D backdropTex;

layout(set = 3, binding = 0, std140) uniform LayerUniforms {
    vec4 rect;        // x0, y0, x1, y1 in window px
    vec4 color;       // colour effect colour, or the backdrop tint (straight, encoded)
    vec4 spreadColor; // alpha already times strength
    vec4 params;      // Layer: amount, shine width, shine band, seed bits; Backdrop: radius, origin
    vec4 params2;     // SDR white scale, shine angle (radians), spread offset xy
    int mode;
    int outputMode;
    int colorKind;
    int spreadKind;
    vec4 params3;     // raster scale; Backdrop: the captured size (yz)
    vec4 frame;       // Layer modes: the widget's unclipped frame x0, y0, x1, y1 in window px
} u;

// Piecewise sRGB EOTF.
vec3 toLinear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

// Premultiplied, encoded -> the target's output mode.
vec4 applyOutput(vec4 p) {
    if (u.outputMode != 0 && p.a > 0.0) {
        p.rgb = toLinear(min(p.rgb / p.a, vec3(1.0))) * (u.outputMode == 2 ? u.params2.x : 1.0) * p.a;
    }
    return p;
}

// Samples `t` at layer pixel `p` (continuous, 0..size): texelFetch at the texel containing it, or
// linear filtering at it clamped half a texel inside the region. Outside the region: transparent.
vec4 sampleRegion(sampler2D t, vec2 p, vec2 size, bool exact) {
    if (any(lessThan(p, vec2(0.0))) || any(greaterThan(p, size))) return vec4(0.0);
    if (exact) {
        ivec2 i = clamp(ivec2(floor(p)), ivec2(0), max(ivec2(size) - 1, ivec2(0)));
        return texelFetch(t, i, 0);
    }
    vec2 q = clamp(p, vec2(0.5), max(size - 0.5, vec2(0.5)));
    return texture(t, q / vec2(textureSize(t, 0)));
}

bool dissolved(vec2 p, float cellPx, uint seed) {
    uvec2 cell = uvec2(ivec2(floor(p / cellPx)));
    return hashNoise(cell.x, cell.y, seed) < u.params.x;
}

// Dissolve on the combined (spread under content) result.
vec4 dissolve(vec4 c, vec2 px) {
    uint seed = floatBitsToUint(u.params.w);
    float s = u.params3.x > 0.0 ? u.params3.x : 1.0;
    float cellPx = 8.0 * s;
    if (dissolved(px, cellPx, seed)) return vec4(0.0);
    float d = 2.0 * s;
    float e = d * 0.70710678;
    bool edge = dissolved(px + vec2(d, 0.0), cellPx, seed) || dissolved(px - vec2(d, 0.0), cellPx, seed) ||
                dissolved(px + vec2(0.0, d), cellPx, seed) || dissolved(px - vec2(0.0, d), cellPx, seed) ||
                dissolved(px + vec2(e, e), cellPx, seed) || dissolved(px - vec2(e, e), cellPx, seed) ||
                dissolved(px + vec2(e, -e), cellPx, seed) || dissolved(px - vec2(e, -e), cellPx, seed);
    if (edge) c = mix(c, vec4(u.color.rgb, 1.0) * c.a, u.color.a);
    return c;
}

// Tint, Desaturate and Shine; Dissolve is dissolve(), after the spread.
vec4 colorEffect(vec4 c, vec2 px, vec2 size) {
    int kind = u.colorKind;
    float amount = u.params.x;
    if (kind == 0) {
        c.rgb = mix(c.rgb, u.color.rgb * c.a, amount);
    } else if (kind == 1) {
        float luma = dot(c.rgb, vec3(0.2126, 0.7152, 0.0722));
        c.rgb = mix(c.rgb, vec3(luma), amount);
    } else if (kind == 3) {
        vec2 dir = vec2(cos(u.params2.y), sin(u.params2.y));
        vec2 ext = dir * size;
        float lo = min(ext.x, 0.0) + min(ext.y, 0.0);
        float hi = max(ext.x, 0.0) + max(ext.y, 0.0);
        float halfW = 0.5 * max(u.params.y, 0.0);
        float centre = mix(lo - halfW, hi + halfW, u.params.z);
        float d = abs(dot(px, dir) - centre);
        float band = halfW > 0.0 ? 1.0 - smoothstep(0.0, halfW, d) : 0.0;
        c.rgb = min(c.rgb + u.color.rgb * u.color.a * band * c.a, vec3(c.a));
    }
    return c;
}

float roundedRectCoverage(vec2 p, vec4 r, float radius) {
    vec2 centre = (r.xy + r.zw) * 0.5;
    vec2 halfSize = max((r.zw - r.xy) * 0.5, vec2(0.0));
    float rad = clamp(radius, 0.0, min(halfSize.x, halfSize.y));
    vec2 q = abs(p - centre) - halfSize + rad;
    float d = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - rad;
    return clamp(0.5 - d, 0.0, 1.0);
}

void main() {
    vec4 c;
    if (u.mode == 2) {
        vec2 t = vUv - u.params.yz;
        ivec2 captured = max(ivec2(u.params3.yz), ivec2(1));
        ivec2 i = clamp(ivec2(floor(t)), ivec2(0), captured - 1);
        vec4 b = texelFetch(backdropTex, i, 0);
        b = vec4(u.color.rgb * u.color.a, u.color.a) + (1.0 - u.color.a) * b;
        c = b * roundedRectCoverage(vUv, u.rect, u.params.x);
    } else {
        bool exact = u.mode == 0;
        vec2 size = u.rect.zw - u.rect.xy;
        vec2 tx = vUv * size;                      // the layer texture's pixel
        vec2 px = tx + (u.rect.xy - u.frame.xy);   // the frame's pixel: where the patterns are
        c = sampleRegion(layerTex, tx, size, exact);
        if (u.colorKind >= 0 && u.colorKind != 2) c = colorEffect(c, px, u.frame.zw - u.frame.xy);
        if (u.spreadKind >= 0) {
            vec2 offset = u.spreadKind == 2 ? u.params2.zw : vec2(0.0);
            float s = sampleRegion(spreadTex, tx - offset, size, exact && offset == vec2(0.0)).a;
            float sa = clamp(u.spreadColor.a * s, 0.0, 1.0);
            c += (1.0 - c.a) * vec4(u.spreadColor.rgb * sa, sa);
        }
        if (u.colorKind == 2) c = dissolve(c, px);
    }
    c = applyOutput(c);
    outColor = vec4(c.rgb * vColor.rgb, c.a) * vColor.a;
}
