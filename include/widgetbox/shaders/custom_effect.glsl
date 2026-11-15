// WidgetBox custom effect shader ABI, version 1 (wb::detail::kCustomShaderAbi). MIT licence.
//
// Write a GLSL 450 fragment shader that includes this file and defines main():
//
//   #version 450
//   #extension GL_GOOGLE_include_directive : require
//   #include <widgetbox/shaders/custom_effect.glsl>
//   void main() { outColor = wbOutput(texture(wbLayer, uv)) * color.a; }
//
// and compile it yourself, with the include directory of the installed headers, to the formats
// your renderer needs, as tools/compile_shaders.cmake does for the built-in shaders:
//   glslang -V --target-env vulkan1.0 -I<prefix>/include my.frag -o my.frag.spv
//   spirv-cross my.frag.spv --msl --msl-decoration-binding --output my.frag.msl    (entry main0)
//   spirv-cross my.frag.spv --hlsl --shader-model 60 --output my.frag.hlsl
//   dxc -T ps_6_0 -E main my.frag.hlsl -Fo my.frag.dxil
// then register it (wb::sdl3::Renderer::registerShader or wb::vulkan::Renderer::registerShader)
// and name the id in Effects::shader. The shader replaces the layer's composite: the vertex
// shader is WidgetBox's own (ui.vert), drawing the composite's quad, or its displaced mesh when a
// DeformEffect is set alongside.
//
// A custom shader is drawn only for a layer composite (never a backdrop) and only on a renderer
// it is registered with: an id the renderer does not know composites as layer.frag would. It
// replaces the built-in composite: the layer's spread and colour effects are not drawn.
//
// Inputs (ui.vert's outputs):
//   uv     0..1 across the layer texture, wb.layerRect (on a deformed mesh, the undeformed grid's
//          coordinates);
//          linear filtering at uv on an undeformed composite lands on texel centres, so the
//          layer is reproduced exactly
//   color  the vertex colour: white, its alpha the composite's opacity (straight alpha). The
//          pipeline applies no opacity: the composite's opacity is applied only by the shader
//          multiplying by color.a (as layer.frag does)
//   wbPos  the vertex position in window pixels (interpolated)
// Output:
//   outColor  premultiplied colour in the target's output mode, blended with ONE,
//             ONE_MINUS_SRC_ALPHA. Pass the premultiplied, sRGB-encoded result through
//             wbOutput() before writing it (then multiply by color.a): the target may be
//             _SRGB (linear output) or float (linear times the SDR white scale), and inside an
//             enclosing layer it is encoded.
// Textures (set 2; linear filtering, clamp to edge):
//   binding 0  wbLayer     the layer: premultiplied, sRGB-encoded colour (half floats)
//   binding 1  wbTexture0  CustomShader::textures[0] as stored (RGBA8 textures premultiplied on
//                          upload; R8 ones in .r); white when Invalid or not on the renderer
//   binding 2  wbTexture1  CustomShader::textures[1]
// Uniforms (set 3, binding 0, std140): the block `wb`, wb::detail::CustomUniforms, whose member
// names it shares (C++ `output` is `outputMode` here: `output` is reserved in GLSL).
//   wb.rect           the widget's unclipped frame x0, y0, x1, y1 in window pixels (its bounds,
//                     padded by a spread's reach as the layer is): lay patterns out over it, as
//                     wbFramePx() does, so they stay with the widget while a clip cuts the layer
//   wb.layerRect      the layer texture's rect x0, y0, x1, y1 in window pixels: the part of the
//                     padded widget inside the clip, which uv spans (= rect when nothing clips)
//   wb.time           Context::time() at paint, in seconds
//   wb.opacity        the composite's opacity (already in `color`: informational)
//   wb.scale          the raster scale (physical pixels per logical pixel)
//   wb.state          the widget's state bits (0 in ABI 1)
//   wb.params         CustomShader::params as four vec4: params[i] is wb.params[i / 4][i % 4], or
//                     wbParam(i)
//   wb.version        the ABI version, 1
//   wb.outputMode     the target's output: 0 Encoded, 1 Linear, 2 LinearScaled (see wbOutput)
//   wb.sdrWhiteScale  LinearScaled's SDR white scale
// The pad members keep the block's size; do not use them.
#ifndef WIDGETBOX_CUSTOM_EFFECT_GLSL
#define WIDGETBOX_CUSTOM_EFFECT_GLSL

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 color;
layout(location = 2) in vec2 wbPos;

layout(location = 0) out vec4 outColor;

layout(set = 2, binding = 0) uniform sampler2D wbLayer;
layout(set = 2, binding = 1) uniform sampler2D wbTexture0;
layout(set = 2, binding = 2) uniform sampler2D wbTexture1;

layout(set = 3, binding = 0, std140) uniform CustomUniforms {
    vec4 rect;
    vec4 layerRect;
    float time;
    float opacity;
    float scale;
    uint state;
    vec4 params[4];
    uint version;
    uint outputMode;
    float sdrWhiteScale;
    uint pad;
    vec4 pad2[3];
} wb;

// CustomShader::params[i], i in 0..15.
float wbParam(int i) { return wb.params[i >> 2][i & 3]; }

// This fragment's position in the widget's frame, in pixels from wb.rect's top-left (on a deformed
// mesh, where it was before the deform). The frame is wb.rect.zw - wb.rect.xy pixels large.
vec2 wbFramePx() { return wb.layerRect.xy + uv * (wb.layerRect.zw - wb.layerRect.xy) - wb.rect.xy; }

// The piecewise sRGB EOTF.
vec3 wbToLinear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

// A premultiplied, sRGB-encoded colour in the target's output mode, as ui.frag and layer.frag
// convert theirs: Encoded as is; Linear and LinearScaled unpremultiply, convert sRGB -> linear
// (LinearScaled times wb.sdrWhiteScale) and premultiply again.
vec4 wbOutput(vec4 premultipliedEncoded) {
    vec4 p = premultipliedEncoded;
    if (wb.outputMode != 0u && p.a > 0.0) {
        p.rgb = wbToLinear(min(p.rgb / p.a, vec3(1.0))) * (wb.outputMode == 2u ? wb.sdrWhiteScale : 1.0) * p.a;
    }
    return p;
}

#endif
