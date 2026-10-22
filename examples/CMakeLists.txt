# Runnable examples. Each one has a smoke ctest that runs a few headless frames (no GPU, no window).
foreach(_wb_ex IN ITEMS hello_world theme_switcher)
  add_executable(widgetbox_${_wb_ex} ${_wb_ex}/main.cpp)
  target_link_libraries(widgetbox_${_wb_ex} PRIVATE widgetbox::sdl3)
  wb_set_warnings(widgetbox_${_wb_ex})
  if(WIDGETBOX_BUILD_TESTS)
    add_test(NAME example_${_wb_ex}_smoke COMMAND widgetbox_${_wb_ex})
    set_tests_properties(example_${_wb_ex}_smoke PROPERTIES ENVIRONMENT
      "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_SMOKE_ITERATIONS=3")
  endif()
endforeach()

# A host that owns its SDL window, its SDL_GPUDevice and its loop, and embeds WidgetBox with the
# borrowing renderer. Its smoke test draws real frames on a real GPU device: under offscreen the
# windows cannot be claimed, so it draws each one into an offscreen texture instead.
add_executable(widgetbox_embedded embedded/main.cpp)
target_link_libraries(widgetbox_embedded PRIVATE widgetbox::sdl3)
wb_set_warnings(widgetbox_embedded)
if(WIDGETBOX_BUILD_TESTS)
  add_test(NAME example_embedded_smoke COMMAND widgetbox_embedded)
  set_tests_properties(example_embedded_smoke PROPERTIES
    ENVIRONMENT "SDL_VIDEODRIVER=offscreen;WIDGETBOX_EMBEDDED_SMOKE_ITERATIONS=3"
    SKIP_RETURN_CODE 77 LABELS gpu RESOURCE_LOCK gpu TIMEOUT 120)
  # ASan builds: suppress the third-party leaks of SDL video init and the Vulkan driver (see the
  # file). string_append keeps a developer's own LSAN_OPTIONS.
  if("${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*address")
    set_tests_properties(example_embedded_smoke PROPERTIES ENVIRONMENT_MODIFICATION
      "LSAN_OPTIONS=string_append::suppressions=${PROJECT_SOURCE_DIR}/tests/sanitizers/lsan.supp")
  endif()
endif()
