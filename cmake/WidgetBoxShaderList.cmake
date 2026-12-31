# The shader stages tools/compile_shaders.cmake compiles, each to .spv, .msl and .dxil:
# - WB_SHADERS: src/shaders/<stage> -> src/shaders/compiled/, embedded by src/sdl3 and src/vulkan;
# - WB_TEST_SHADERS: tests/shaders/<stage> -> tests/shaders/compiled/, used only by the tests;
# - WB_EXAMPLE_SHADERS: examples/game_ui/shaders/<stage> -> examples/game_ui/assets/shaders/ (scene_common.glsl
#   is include-only).
# Plain variables only, so script mode (cmake -P) can include it.
set(WB_SHADERS ui.vert ui.frag layer.frag blur.frag)
set(WB_TEST_SHADERS custom_position.frag custom_tint.frag hash_noise.frag)
set(WB_EXAMPLE_SHADERS scene_sdl.vert scene_vk.vert scene.frag scene_tex_sdl.frag scene_tex_vk.frag)
