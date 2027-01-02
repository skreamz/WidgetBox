cmake_minimum_required(VERSION 3.30)
project(WidgetBox VERSION 0.1.0 LANGUAGES CXX)

if(BUILD_SHARED_LIBS)
  message(STATUS "WidgetBox: BUILD_SHARED_LIBS is ON, but WidgetBox libraries are always static (DLL exports are not supported yet)")
endif()

if(PROJECT_IS_TOP_LEVEL)
  set(_wb_top ON)
else()
  set(_wb_top OFF)
endif()

option(WIDGETBOX_BUILD_TESTS "Build WidgetBox tests" ${_wb_top})
option(WIDGETBOX_BUILD_EXAMPLES "Build WidgetBox examples" ${_wb_top})
option(WIDGETBOX_BACKEND_SDL3 "Build the SDL3 backend and wb::App" ON)
option(WIDGETBOX_NATIVE "Build widgetbox::native (system text size, reduced motion and the keyboard from the OS)" ON)
option(WIDGETBOX_BACKEND_VULKAN "Build the Vulkan renderer (wb::vulkan)" ON)
option(WIDGETBOX_TEXT "Build widgetbox::text (FreeType + HarfBuzz + embedded Inter)" ON)
option(WIDGETBOX_CODE "Build widgetbox::code (lexers, highlighting and language services for TextEdit)" ON)
option(WIDGETBOX_CODE_LSP "Build the LSP client in widgetbox::code (desktop only)" ON)
option(WIDGETBOX_INSTALL "Generate install rules and the WidgetBox CMake package" ${_wb_top})
option(WIDGETBOX_BUILD_MOBILE_SMOKE "Build the mobile smoke app" ${WIDGETBOX_BUILD_TESTS})
option(WIDGETBOX_BUILD_DOCS "Build the API reference site (Doxygen 1.10 or newer; target widgetbox_docs)" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(WidgetBoxWarnings)

# Add new core sources to this list.
set(WIDGETBOX_CORE_SOURCES
  src/core/color.cpp
  src/core/painter.cpp
  src/core/painter_shapes.cpp
  src/core/convex.cpp
  src/core/transform.cpp
  src/core/widget.cpp
  src/core/accessibility.cpp
  src/core/access_tree.cpp
  src/core/widget_visual.cpp
  src/core/easing.cpp
  src/core/animator.cpp
  src/core/animation_builder.cpp
  src/core/hud.cpp
  src/core/world_anchor.cpp
  src/core/transients.cpp
  src/core/minimap.cpp
  src/core/compass.cpp
  src/core/crosshair.cpp
  src/core/world_screen.cpp
  src/core/context.cpp
  src/core/layout.cpp
  src/core/theme.cpp
  src/core/effects.cpp
  src/core/skin.cpp
  src/core/skin_paint.cpp
  src/core/texture_names.cpp
  src/core/themes_builtin.cpp
  src/core/theme_parse.cpp
  src/core/theme_file.cpp
  src/core/image_decode.cpp
  src/core/mono_test_font.cpp
  src/core/font_provider.cpp
  src/core/rich_layout.cpp
  src/core/rich_text.cpp
  src/core/text_layout.cpp
  src/core/bidi.cpp
  src/core/graphemes.cpp
  src/core/line_break.cpp
  src/core/unicode_tables.cpp
  src/core/text_cache.cpp
  src/core/shortcut.cpp
  src/core/plural_rules.cpp
  src/core/strings.cpp
  src/core/strings_file.cpp
  src/core/command.cpp
  src/core/undo.cpp
  src/core/item_model.cpp
  src/core/item_selection.cpp
  src/core/toggles.cpp
  src/core/range_widgets.cpp
  src/core/row_heights.cpp
  src/core/scroll_area.cpp
  src/core/keyboard_avoidance.cpp
  src/core/item_view.cpp
  src/core/item_editor.cpp
  src/core/item_view_heights.cpp
  src/core/item_view_measured.cpp
  src/core/item_view_model.cpp
  src/core/list_view.cpp
  src/core/tree_view.cpp
  src/core/table_view.cpp
  src/core/grid_view.cpp
  src/core/flow_grid.cpp
  src/core/wrap_row.cpp
  src/core/table_header.cpp
  src/core/drag_drop.cpp
  src/core/caret_moves.cpp
  src/core/edit_menu.cpp
  src/core/text_field.cpp
  src/core/input_gate.cpp
  src/core/touch_selection.cpp
  src/core/text_drag.cpp
  src/core/text_document.cpp
  src/core/text_history.cpp
  src/core/text_search.cpp
  src/core/text_segment.cpp
  src/core/text_edit.cpp
  src/core/text_edit_layout.cpp
  src/core/text_edit_spans.cpp
  src/core/text_edit_decorations.cpp
  src/core/text_edit_gutter.cpp
  src/core/text_edit_folding.cpp
  src/core/text_edit_plugins.cpp
  src/core/text_edit_popups.cpp
  src/core/text_find_bar.cpp
  src/core/number_field.cpp
  src/core/combo_box.cpp
  src/core/color_picker.cpp
  src/core/widgets.cpp
  src/core/button_group.cpp
  src/core/date_time.cpp
  src/core/calendar.cpp
  src/core/date_field.cpp
  src/core/label.cpp
  src/core/widget_text.cpp
  src/core/render.cpp
  src/core/render_plan.cpp
  src/core/effect_plan.cpp
  src/core/input.cpp
  src/core/gesture.cpp
  src/core/gesture_arena.cpp
  src/core/focus.cpp
  src/core/focus_nav.cpp
  src/core/gamepad_state.cpp
  src/core/popup.cpp
  src/core/dropdown.cpp
  src/core/menu.cpp
  src/core/menu_bar.cpp
  src/core/splitter.cpp
  src/core/toolbar.cpp
  src/core/tab_bar.cpp
  src/core/tab_view.cpp
  src/core/screen_stack.cpp
  src/core/timer.cpp
  src/core/button_prompt.cpp
  src/core/binding_button.cpp
  src/core/binding_capture.cpp
  src/core/input_binding.cpp
  src/core/input_capture.cpp
  src/core/touch_controls.cpp
  src/core/prompt_glyphs.cpp
  src/core/scale_preset.cpp
  src/core/dock_layout.cpp
  src/core/dock_drag.cpp
  src/core/dock_frame.cpp
  src/core/dock_space.cpp
  src/core/dialog.cpp
  src/core/test_driver.cpp
  src/core/toast.cpp
  src/core/backend.cpp
  src/core/path.cpp
  src/core/file_system.cpp
  src/core/file_dialog.cpp
  src/core/property.cpp
  src/core/property_grid.cpp
  src/core/property_edit.cpp
  src/core/property_editors.cpp
  src/core/property_arrays.cpp
)

# The C++ standard feature every WidgetBox target requires. CMake has no C++26 mode for MSVC
# (Modules/Compiler/MSVC-CXX.cmake stops at cxx_std_23, which it maps to /std:c++latest, MSVC's
# C++26 mode), so MSVC asks for cxx_std_23. A CMake that learns MSVC C++26 takes the first branch.
if("cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
  set(WB_CXX_STANDARD_FEATURE cxx_std_26)
elseif(MSVC)
  set(WB_CXX_STANDARD_FEATURE cxx_std_23)
  message(STATUS "WidgetBox: MSVC gets /std:c++latest (this CMake has no C++26 mode for MSVC)")
else()
  message(FATAL_ERROR "WidgetBox: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} (CMake ${CMAKE_VERSION}) has no C++26 mode; a C++26 compiler is required")
endif()

add_library(widgetbox_core STATIC ${WIDGETBOX_CORE_SOURCES})
add_library(widgetbox::core ALIAS widgetbox_core)
include(GNUInstallDirs)
target_include_directories(widgetbox_core PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(widgetbox_core PUBLIC ${WB_CXX_STANDARD_FEATURE})
set_target_properties(widgetbox_core PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME core)
# Consumers' MSVC must read our sources and headers as UTF-8, not the active code page.
target_compile_options(widgetbox_core PUBLIC $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
wb_set_warnings(widgetbox_core)
# Vendored decoders, used only by src/core/image_decode.cpp: private (never installed or needed by
# consumers) and SYSTEM, which silences warnings in their header-only implementation code.
target_include_directories(widgetbox_core SYSTEM PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/nanosvg")
# The vendored files are pinned (.gitattributes keeps them byte-exact):
#   stb_image.h, stb_image_write.h   nothings/stb@013ac3beddff3dbffafd5177e7972067cd2b5083 (v2.30)
#   nanosvg*.h, LICENSE.txt   memononen/nanosvg@239e102ec2c691f2902e20ace2ed36ee4a35cfe6
#   unicode/LICENSE.txt       www.unicode.org/license.txt, for src/core/unicode_tables.*
foreach(_wb_pin IN ITEMS
    "stb/stb_image.h=594c2fe35d49488b4382dbfaec8f98366defca819d916ac95becf3e75f4200b3"
    "stb/stb_image_write.h=cbd5f0ad7a9cf4468affb36354a1d2338034f2c12473cf1a8e32053cb6914a05"
    "nanosvg/nanosvg.h=e34fd5d084be106cea972d19ce5d27fd96d17ba89f8d06bdceee058420c8b2b0"
    "nanosvg/nanosvgrast.h=79a9c5f4db19debf9f3a648a1589e96d92854f245a5cb4f3d823f263785234d8"
    "nanosvg/LICENSE.txt=e82bc3dd03400aecabe12201219ba14750dbc4b36faab58663a7a6068548d372"
    "unicode/LICENSE.txt=e7a93b009565cfce55919a381437ac4db883e9da2126fa28b91d12732bc53d96")
  string(REPLACE "=" ";" _wb_pin "${_wb_pin}")
  list(GET _wb_pin 0 _wb_pin_file)
  list(GET _wb_pin 1 _wb_pin_hash)
  # Re-run this check (re-configure) whenever the file changes.
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/${_wb_pin_file}")
  file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/third_party/${_wb_pin_file}" _wb_h)
  if(NOT _wb_h STREQUAL _wb_pin_hash)
    message(FATAL_ERROR "third_party/${_wb_pin_file}: SHA256 ${_wb_h} does not match the pin ${_wb_pin_hash}")
  endif()
endforeach()

# Public headers must be pure ASCII, so they compile under any source encoding.
file(GLOB_RECURSE _wb_public_headers CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp" "${CMAKE_CURRENT_SOURCE_DIR}/include/*.h")
foreach(_wb_header IN LISTS _wb_public_headers)
  file(READ "${_wb_header}" _wb_hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" " \\1" _wb_hex "${_wb_hex}")
  if(_wb_hex MATCHES " [89a-f][0-9a-f]")
    message(FATAL_ERROR "${_wb_header}: public headers must be pure ASCII (found a byte >= 0x80)")
  endif()
endforeach()

if(WIDGETBOX_TEXT)
  include(WidgetBoxTextDeps)
  add_subdirectory(src/text)
endif()

# Language servers are child processes, which Android and iOS do not allow: the code module builds
# there without its LSP client (JSON stays).
if(WIDGETBOX_CODE_LSP AND (ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "iOS"))
  message(STATUS "WidgetBox: WIDGETBOX_CODE_LSP forced OFF (no child processes on ${CMAKE_SYSTEM_NAME})")
  set(WIDGETBOX_CODE_LSP OFF CACHE BOOL "Build the LSP client in widgetbox::code (desktop only)" FORCE)
endif()

# After text: widgetbox::code links it (for the embedded code font) when it is built. It never
# needs SDL3.
if(WIDGETBOX_CODE)
  add_subdirectory(src/code)
endif()

# wb::vulkan links core and the Vulkan headers only: never the loader, never SDL.
if(WIDGETBOX_BACKEND_VULKAN)
  include(WidgetBoxVulkan)
  add_subdirectory(src/vulkan)
endif()

# The platform module: OS calls only, no SDL. Before sdl3, which links it (wb::App wires it).
if(WIDGETBOX_NATIVE)
  if(APPLE)
    enable_language(OBJCXX)  # settings_apple.mm
    # CMake's AppleClang OBJCXX module knows standard flags only up to 20, so cxx_std_26 would
    # silently build Objective-C++ as gnu++20: borrow the C++ flags for the levels it lacks.
    foreach(_v 23 26)
      if(NOT DEFINED CMAKE_OBJCXX${_v}_STANDARD_COMPILE_OPTION AND DEFINED CMAKE_CXX${_v}_STANDARD_COMPILE_OPTION)
        set(CMAKE_OBJCXX${_v}_STANDARD_COMPILE_OPTION "${CMAKE_CXX${_v}_STANDARD_COMPILE_OPTION}")
        set(CMAKE_OBJCXX${_v}_EXTENSION_COMPILE_OPTION "${CMAKE_CXX${_v}_EXTENSION_COMPILE_OPTION}")
      endif()
    endforeach()
  endif()
  add_subdirectory(src/native)
endif()

if(WIDGETBOX_BACKEND_SDL3)
  include(WidgetBoxSDL3)
  add_subdirectory(src/sdl3)
  # wb_add_app, for the examples and the mobile smoke app.
  include(WidgetBoxApp)
endif()

# wb::App on wb::vulkan: needs both.
if(TARGET widgetbox_sdl3 AND TARGET widgetbox_vulkan)
  add_subdirectory(src/app_vulkan)
endif()

# Host-only packaging tools (widgetbox_icon). Built for the build machine only: skipped when
# cross-compiling, unless the tests need them. Without the tests the tool is not built by ALL,
# only when an app's ICON rule needs it.
if(WIDGETBOX_BUILD_TESTS)
  add_subdirectory(tools/icon)
elseif(NOT CMAKE_CROSSCOMPILING)
  add_subdirectory(tools/icon EXCLUDE_FROM_ALL)
endif()

# wb_no_real_dbus_discovered and wb_no_real_dbus_directory: no test reaches the real D-Bus.
include(WidgetBoxTestEnv)

# Before the test directories: find_package(Doxygen) runs here, and tests/docs reads DOXYGEN_EXECUTABLE
# when it registers its tests. Needs only PROJECT_SOURCE_DIR and CMAKE_BINARY_DIR, no library target.
if(WIDGETBOX_BUILD_DOCS)
  include(WidgetBoxDocs)
endif()

if(WIDGETBOX_BUILD_TESTS)
  enable_testing()
  # TSan builds: every test that initialises SDL (tests/, tests/mobile, examples/) appends this to
  # its properties, which suppresses the libdbus-internal report from SDL_Init/SDL_Quit (see the
  # file). string_append keeps a developer's own TSAN_OPTIONS. Empty otherwise.
  set(_wb_sdl3_tsan_env "")
  if("${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*thread")
    set(_wb_sdl3_tsan_env ENVIRONMENT_MODIFICATION
      "TSAN_OPTIONS=string_append::suppressions=${PROJECT_SOURCE_DIR}/tests/sanitizers/tsan.supp")
  endif()
  add_subdirectory(tests)
  add_subdirectory(tests/icon)
  add_subdirectory(tests/packaging)
endif()

# After enable_testing(), so its ctests register.
if(WIDGETBOX_BUILD_MOBILE_SMOKE AND TARGET widgetbox_sdl3)
  add_subdirectory(tests/mobile)
endif()

if(WIDGETBOX_BUILD_EXAMPLES AND TARGET widgetbox_sdl3)
  add_subdirectory(examples)
endif()

if(WIDGETBOX_INSTALL)
  include(WidgetBoxInstall)
endif()
