#version 450
#extension GL_GOOGLE_include_directive : require
// A test custom effect (tests only): colours the layer's coverage by the fragment's window
// position, wbPos over params[0..1] (the window's size) in red and green. Compiled by
// tools/compile_shaders.cmake (WB_TEST_SHADERS) into tests/shaders/compiled/.
#include <widgetbox/shaders/custom_effect.glsl>

void main() {
    outColor = wbOutput(vec4(wbPos / wb.params[0].xy, 0.5, 1.0) * texture(wbLayer, uv).a) * color.a;
}
