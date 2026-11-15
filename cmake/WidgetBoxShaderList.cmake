# The shader stages tools/compile_shaders.cmake compiles, each to .spv, .msl and .dxil:
# - WB_SHADERS: src/shaders/<stage> -> src/shaders/compiled/, embedded by src/sdl3 and src/vulkan;
# - WB_TEST_SHADERS: tests/shaders/<stage> -> tests/shaders/compiled/, used only by the tests.
# Plain variables only, so script mode (cmake -P) can include it.
set(WB_SHADERS ui.vert ui.frag layer.frag blur.frag)
set(WB_TEST_SHADERS custom_tint.frag hash_noise.frag)
