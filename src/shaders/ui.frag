#version 450
// WidgetBox UI fragment shader (one pipeline, mode chosen per draw), shared by the GPU renderers;
// the uniforms are filled by wb::detail::planDraws (widgetbox/detail/render_plan.hpp). Vulkan
// resource layout as SDL_GPU expects it: sampler at set 2, binding 0; uniform buffer at set 3,
// binding 0.
//
// Modes (flags.x):
//   0 Solid            vertex colour (the built-in white texture is bound but unused)
//   1 TextureRGBA      vertex colour x texture; the texture is premultiplied on upload
//   2 TextureCoverage  R8 coverage multiplies alpha
//   3 Sdf              R8 distance field, 0.5 is the edge
//   4 Shadow           analytic blurred rounded rect, see shadow(), evaluated at vUv (the
//                      offset from the shadow's centre) against shadowRect's size centred at 0
// Output (flags.y, wb::detail::OutputMode):
//   0 Encoded          the sRGB-encoded colour as is, for UNORM targets
//   1 Linear           converted sRGB -> linear before premultiplying, for _SRGB targets, which
//                      re-encode on store
//   2 LinearScaled     linear, then multiplied by params.z (the SDR white scale), for float
//                      targets (scRGB-style linear light, BT.709 primaries, before tonemapping)
// Output is premultiplied: vec4(rgb * a, a), blended with ONE, ONE_MINUS_SRC_ALPHA.

layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor; // straight alpha, sRGB-encoded
layout(location = 2) in vec2 vPos;   // physical px

layout(location = 0) out vec4 outColor;

layout(set = 2, binding = 0) uniform sampler2D tex;

layout(set = 3, binding = 0, std140) uniform FragmentUniforms {
    vec4 shadowRect; // x0, y0, x1, y1 in px
    vec4 params;     // x: corner radius, y: sigma, z: SDR white scale
    ivec4 flags;     // x: mode, y: output
};

// Evan Wallace, "Fast Rounded Rectangle Shadows" (public domain).
vec2 erf2(vec2 x) { vec2 s = sign(x), a = abs(x); x = 1.0 + (0.278393 + (0.230389 + 0.078108 * (a * a)) * a) * a; x *= x; return s - s / (x * x); }
float gaussian(float x, float s) { return exp(-(x * x) / (2.0 * s * s)) / (2.5066282746 * s); }
float boxX(float x, float y, float s, float c, vec2 h) {
    float d = min(h.y - c - abs(y), 0.0); float cu = h.x - c + sqrt(max(0.0, c * c - d * d));
    vec2 i = 0.5 + 0.5 * erf2((x + vec2(-cu, cu)) * (0.70710678 / s)); return i.y - i.x; }
float shadow(vec2 lo, vec2 up, vec2 p, float s, float c) {
    vec2 ce = (lo + up) * 0.5, h = (up - lo) * 0.5; p -= ce; c = min(c, min(h.x, h.y));
    float low = p.y - h.y, high = p.y + h.y, st = clamp(-3.0 * s, low, high), en = clamp(3.0 * s, low, high);
    float stp = (en - st) / 4.0, y = st + stp * 0.5, v = 0.0;
    for (int i = 0; i < 4; i++) { v += boxX(p.x, p.y - y, s, c, h) * gaussian(y, s) * stp; y += stp; }
    return v; }

// Piecewise sRGB EOTF.
vec3 toLinear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

void main() {
    vec4 c = vColor;
    int mode = flags.x;
    if (mode == 1) {
        // The texture is premultiplied, so only the vertex colour is premultiplied here and alpha
        // is never applied twice.
        vec4 t = texture(tex, vUv);
        vec4 p = vec4(c.rgb * c.a * t.rgb, c.a * t.a);
        if (flags.y != 0 && p.a > 0.0) {
            p.rgb = toLinear(min(p.rgb / p.a, vec3(1.0))) * (flags.y == 2 ? params.z : 1.0) * p.a;
        }
        outColor = p;
        return;
    }
    if (mode == 2) {
        c.a *= texture(tex, vUv).r;
    } else if (mode == 3) {
        float d = texture(tex, vUv).r;
        c.a *= clamp((d - 0.5) / max(fwidth(d), 1e-4) + 0.5, 0.0, 1.0);
    } else if (mode == 4) {
        // The shadow is evaluated in its own frame: vUv is the offset from its centre, so a
        // Painter transform that rotates the quad rotates the shadow with it.
        vec2 h = (shadowRect.zw - shadowRect.xy) * 0.5;
        c.a *= shadow(-h, h, vUv, max(params.y, 0.5), params.x);
    }
    if (flags.y != 0) {
        c.rgb = toLinear(c.rgb) * (flags.y == 2 ? params.z : 1.0);
    }
    outColor = vec4(c.rgb * c.a, c.a);
}
