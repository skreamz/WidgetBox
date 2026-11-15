#version 450
#extension GL_GOOGLE_include_directive : require
// A test custom effect (tests only): the layer times params[0..3] times CustomShader::textures[0]
// at uv, in the target's output mode (wbOutput), times the vertex colour's alpha (the
// composite's opacity). Compiled by
// tools/compile_shaders.cmake (WB_TEST_SHADERS) into tests/shaders/compiled/.
#include <widgetbox/shaders/custom_effect.glsl>

void main() {
    outColor = wbOutput(texture(wbLayer, uv) * wb.params[0] * texture(wbTexture0, uv)) * color.a;
}
