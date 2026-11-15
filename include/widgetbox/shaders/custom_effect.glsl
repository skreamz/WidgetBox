// WidgetBox custom effect shader ABI, version 1 (wb::detail::kCustomShaderAbi). MIT licence.
//
// Write a GLSL 450 fragment shader that includes this file and defines main():
//
//   #version 450
//   #extension GL_GOOGLE_include_directive : require
//   #include <widgetbox/shaders/custom_effect.glsl>
//   void main() { outColor = texture(wbLayer, uv) * color; }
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
// Inputs (ui.vert's outputs):
//   uv     0..1 across the layer texture (on a deformed mesh, the undeformed grid's coordinates)
//   color  the vertex colour: white, its alpha the composite's opacity (straight alpha). The
//          composite's opacity is applied only by multiplying by it.
//   wbPos  the vertex position in window pixels (interpolated)
// Output:
//   outColor  premultiplied colour, blended with ONE, ONE_MINUS_SRC_ALPHA.
// Textures (set 2; linear filtering, clamp to edge):
//   binding 0  wbLayer     the layer: premultiplied, sRGB-encoded colour
//   binding 1  wbTexture0  CustomShader::textures[0] (premultiplied; white when Invalid)
//   binding 2  wbTexture1  CustomShader::textures[1]
// Uniforms (set 3, binding 0, std140): the block `wb`, wb::detail::CustomUniforms.
//   wb.rect       the composite's rect x0, y0, x1, y1 in window pixels
//   wb.layerRect  the layer texture's rect x0, y0, x1, y1 in window pixels
//   wb.time       Context::time() at paint, in seconds
//   wb.opacity    the composite's opacity (already in `color`: informational)
//   wb.scale      the raster scale (physical pixels per logical pixel)
//   wb.state      the widget's state bits (0 in ABI 1)
//   wb.params     CustomShader::params as four vec4: params[i] is wb.params[i / 4][i % 4], or
//                 wbParam(i)
//   wb.version    the ABI version, 1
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
    uint pad0;
    uint pad1;
    uint pad2;
    vec4 pad3[3];
} wb;

// CustomShader::params[i], i in 0..15.
float wbParam(int i) { return wb.params[i >> 2][i & 3]; }

#endif
