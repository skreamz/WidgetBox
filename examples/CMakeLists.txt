# Runnable examples. Each one has a smoke ctest that runs a few headless frames (no GPU, no window).
# The hello world and the game UI are mobile-ready: wb_add_app builds them for the desktop, Android
# and iOS. The editor shell and the scene editor (a WYSIWYG game-screen editor) are desktop
# wb_add_apps (DESKTOP_ONLY) with an icon. The others (theme switcher, data views, effects, skin and
# game menu galleries, embedded, vulkan embedded, the dashboard, media player and inventory
# showcases, and the code IDE showcase when widgetbox::code is built) are desktop executables.
wb_add_app(widgetbox_hello_world SOURCES hello_world/main.cpp BUNDLE_ID org.widgetbox.hello
  DISPLAY_NAME "WidgetBox Hello" ICON hello_world/icon.svg ICON_BACKGROUND "#1E2A38"
  _WB_INTERNAL_WARNINGS)

# The game example's GPU-free core (camera math, the deterministic world, scene geometry, the fake
# lobby, the screens), on every platform, with its own doctest targets (desktop only, below).
add_library(widgetbox_game_ui_core STATIC
  game_ui/core/controls.cpp game_ui/core/math.cpp game_ui/core/world.cpp game_ui/core/scene.cpp game_ui/core/lobby.cpp
  game_ui/core/textures.cpp
  game_ui/core/game_ui.cpp game_ui/core/screens/main_menu.cpp game_ui/core/screens/lobby_screen.cpp
  game_ui/core/screens/settings_screen.cpp game_ui/core/screens/pause_menu.cpp
  game_ui/core/screens/loading_screen.cpp game_ui/core/screens/hud_screen.cpp
  game_ui/core/screens/chat_panel.cpp game_ui/core/screens/inventory_screen.cpp)
target_include_directories(widgetbox_game_ui_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/game_ui")
target_link_libraries(widgetbox_game_ui_core PUBLIC widgetbox::core)
wb_set_warnings(widgetbox_game_ui_core)

# The game UI (Layer 3g): a 3D arena (the example's own scene shaders) with menus, a lobby, the
# HUD, the chat, the inventory and an in-world terminal over it. The core library above holds
# everything GPU-free; host/ is the program on wb::App: the scene under the UI, on SDL's renderer or
# with --vulkan on wb::vulkan, and --tour, a scripted walkthrough the smoke tests run.
wb_add_app(widgetbox_game_ui
  SOURCES game_ui/host/main.cpp game_ui/host/run.cpp game_ui/host/scene_sdl3.cpp game_ui/host/tour.cpp
  BUNDLE_ID org.widgetbox.gameui ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/game_ui/assets
  DISPLAY_NAME "WidgetBox Game UI" ICON game_ui/icon.svg ICON_BACKGROUND "#14161C"
  ANDROID_SOFT_INPUT pan)
target_link_libraries(widgetbox_game_ui PRIVATE widgetbox_game_ui_core)
# --vulkan: the scene's own render pass under the App's wb::vulkan UI. Without the module it answers
# 77. Not on iOS (the ios job only compiles widgetbox_vulkan, and the simulator runs the headless
# tour).
if(TARGET widgetbox_app_vulkan AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
  target_sources(widgetbox_game_ui PRIVATE game_ui/host/scene_vulkan.cpp)
  target_link_libraries(widgetbox_game_ui PRIVATE widgetbox::app_vulkan)
  target_compile_definitions(widgetbox_game_ui PRIVATE WB_GAME_UI_VULKAN=1)
else()
  target_compile_definitions(widgetbox_game_ui PRIVATE WB_GAME_UI_VULKAN=0)
endif()
wb_set_warnings(widgetbox_game_ui)

if(ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
  return()
endif()

# The game example's doctest targets (desktop only, after the return above): behaviour tests,
# then (second target, as for the core and alloc suites) the allocation cases with the counting
# operator new from tests/alloc.
if(WIDGETBOX_BUILD_TESTS)
  set(_wb_gu_tests "${PROJECT_SOURCE_DIR}/tests/examples/game_ui")
  file(GLOB _wb_gu_test_sources CONFIGURE_DEPENDS "${_wb_gu_tests}/test_*.cpp")
  add_executable(widgetbox_game_ui_tests ${_wb_gu_test_sources} "${PROJECT_SOURCE_DIR}/tests/core/test_main.cpp")
  target_link_libraries(widgetbox_game_ui_tests PRIVATE widgetbox_game_ui_core doctest::doctest)
  target_include_directories(widgetbox_game_ui_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/common")
  target_compile_definitions(widgetbox_game_ui_tests PRIVATE WB_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  wb_set_warnings(widgetbox_game_ui_tests)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # doctest 2.4.12 includes <ciso646>, which libstdc++ flags with #warning.
    target_compile_options(widgetbox_game_ui_tests PRIVATE "-Wno-#warnings")
  endif()
  doctest_discover_tests(widgetbox_game_ui_tests TEST_PREFIX "game_ui: ")
  add_test(NAME widgetbox_game_ui_all COMMAND widgetbox_game_ui_tests)

  # Not under ThreadSanitizer (see tests/CMakeLists.txt: the runtime's operator new cannot be replaced).
  if(NOT "${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*thread")
    file(GLOB _wb_gu_alloc_sources CONFIGURE_DEPENDS "${_wb_gu_tests}/alloc_*.cpp")
    add_executable(widgetbox_game_ui_alloc_tests ${_wb_gu_alloc_sources}
      "${PROJECT_SOURCE_DIR}/tests/alloc/alloc_counter.cpp" "${PROJECT_SOURCE_DIR}/tests/alloc/test_main.cpp")
    target_link_libraries(widgetbox_game_ui_alloc_tests PRIVATE widgetbox_game_ui_core doctest::doctest)
    target_include_directories(widgetbox_game_ui_alloc_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/common"
      "${PROJECT_SOURCE_DIR}/tests/alloc")
    target_compile_definitions(widgetbox_game_ui_alloc_tests PRIVATE WB_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    wb_set_warnings(widgetbox_game_ui_alloc_tests)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      target_compile_options(widgetbox_game_ui_alloc_tests PRIVATE "-Wno-#warnings")
    endif()
    doctest_discover_tests(widgetbox_game_ui_alloc_tests TEST_PREFIX "game_ui alloc: ")
    add_test(NAME widgetbox_game_ui_alloc_all COMMAND widgetbox_game_ui_alloc_tests)
  endif()
endif()

# The scene editor's GPU-free core (desktop only): the scene model, the .wbscene format, the
# canvas, the skin art and the editor itself (its panels and the --tour walkthrough).
add_library(widgetbox_scene_editor_core STATIC scene_editor/core/scene.cpp scene_editor/core/format.cpp
  scene_editor/core/document.cpp scene_editor/core/geometry.cpp scene_editor/core/scene_view.cpp
  scene_editor/core/skin_art.cpp scene_editor/core/editor.cpp
  scene_editor/core/palette.cpp scene_editor/core/hierarchy.cpp scene_editor/core/inspector.cpp
  scene_editor/core/skin_panel.cpp scene_editor/core/tour.cpp)
target_include_directories(widgetbox_scene_editor_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/scene_editor")
target_link_libraries(widgetbox_scene_editor_core PUBLIC widgetbox::core)
target_compile_definitions(widgetbox_scene_editor_core PRIVATE
  WB_SCENE_EDITOR_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/scene_editor/assets")
wb_set_warnings(widgetbox_scene_editor_core)

if(WIDGETBOX_BUILD_TESTS)
  file(GLOB _wb_se_test_sources CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/examples/scene_editor/test_*.cpp")
  add_executable(widgetbox_scene_editor_tests ${_wb_se_test_sources} "${PROJECT_SOURCE_DIR}/tests/core/test_main.cpp")
  target_link_libraries(widgetbox_scene_editor_tests PRIVATE widgetbox_scene_editor_core doctest::doctest)
  target_include_directories(widgetbox_scene_editor_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/common")
  # Each case that writes files gets a folder of its own below this one.
  target_compile_definitions(widgetbox_scene_editor_tests PRIVATE
    WB_SCENE_EDITOR_TEST_TMP="${CMAKE_BINARY_DIR}/tests/tmp/scene_editor")
  wb_set_warnings(widgetbox_scene_editor_tests)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(widgetbox_scene_editor_tests PRIVATE "-Wno-#warnings")
  endif()
  doctest_discover_tests(widgetbox_scene_editor_tests TEST_PREFIX "scene_editor: ")
  add_test(NAME widgetbox_scene_editor_all COMMAND widgetbox_scene_editor_tests)
endif()

# The scene editor: a WYSIWYG designer for game screens (Palette, Hierarchy, the canvases,
# Inspector, Skin, Console in a DockSpace) built on the core library above.
wb_add_app(widgetbox_scene_editor SOURCES scene_editor/host/main.cpp DESKTOP_ONLY
  BUNDLE_ID org.widgetbox.sceneeditor DISPLAY_NAME "WidgetBox Scene Editor"
  ICON scene_editor/icon.svg _WB_INTERNAL_WARNINGS)
target_link_libraries(widgetbox_scene_editor PRIVATE widgetbox_scene_editor_core)

# Every Layer 1 widget and one of each Layer 2d-1 editing widget, styled by hot-reloaded
# .wbtheme files.
add_executable(widgetbox_theme_switcher theme_switcher/main.cpp)
target_link_libraries(widgetbox_theme_switcher PRIVATE widgetbox::sdl3)
wb_set_warnings(widgetbox_theme_switcher)
# The example's .wbtheme files, read in place so edits show live (WIDGETBOX_THEME_DIR overrides).
target_compile_definitions(widgetbox_theme_switcher PRIVATE
  WB_THEME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/theme_switcher/themes")

# The Layer 3a animation demo: a game HUD (ValueBar, Counter, transforms, the animate() builder)
# and a .wbtheme with @animation blocks and triggers, read in place (WIDGETBOX_THEME_DIR overrides).
add_executable(widgetbox_hud_demo hud_demo/main.cpp)
target_link_libraries(widgetbox_hud_demo PRIVATE widgetbox::sdl3)
wb_set_warnings(widgetbox_hud_demo)
target_compile_definitions(widgetbox_hud_demo PRIVATE
  WB_HUD_THEME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/hud_demo")

# The Layer 2a editor chrome (menu bar, context menu, toolbar with its overflow menu, dialog,
# toasts, undo) around a Layer 2c-1 DockSpace of Unity's default panels (tabs, splits, drag to
# dock, floating frames, maximise, a Window menu, saved and restored layouts), at the editor
# density. Layer 2d-1: File > Open... and Save As... through WidgetBox's file dialog. Layer 2d-2:
# the Inspector is a PropertyGrid of the objects selected in the Hierarchy (Multi selection),
# described with PropertyClass<SceneObject>: mixed values, nested objects and arrays, a host
# "curve" editor, a Mesh path field that takes assets dragged from the Project list, search,
# collapsible categories, and one undo entry per gesture (the smoke run browses an in-memory
# file system, never the user's folders). Layer 2f-1: a Script panel, a Lua TextEdit with
# widgetbox::code's CodeEditor and a host language service for the game's Engine API. Layer 2f-2:
# with WB_SHELL_LSP set, Script also talks to that language server (an LspClient). View > Language
# reads assets/fr.strings, WidgetBox's own texts in French.
wb_add_app(widgetbox_editor_shell SOURCES editor_shell/main.cpp DESKTOP_ONLY
  BUNDLE_ID org.widgetbox.editorshell DISPLAY_NAME "WidgetBox Editor Shell"
  ICON editor_shell/icon.svg ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/editor_shell/assets _WB_INTERNAL_WARNINGS)

# The virtualized views as an asset browser: a folder tree, a grid and a table of 100 000 assets
# (edited in place), a feed with rows measured from their text, and a list of 100 000 rows with
# multi-selection, a context menu and rows that drag, at the editor density.
add_executable(widgetbox_data_views data_views/main.cpp)
target_link_libraries(widgetbox_data_views PRIVATE widgetbox::sdl3)
wb_set_warnings(widgetbox_data_views)

# The editor shell's Script panel and the theme switcher's code sample use widgetbox::code when
# it is built (WB_HAVE_CODE=1); with -DWIDGETBOX_CODE=OFF they build without them (0).
foreach(_wb_ex IN ITEMS widgetbox_theme_switcher widgetbox_editor_shell)
  if(TARGET widgetbox_code)
    target_link_libraries(${_wb_ex} PRIVATE widgetbox::code)
    target_compile_definitions(${_wb_ex} PRIVATE WB_HAVE_CODE=1)
  else()
    target_compile_definitions(${_wb_ex} PRIVATE WB_HAVE_CODE=0)
  endif()
endforeach()
# The Script panel talks to a language server when WB_SHELL_LSP names one (the program, never
# split) with WB_SHELL_LSP_ARGS (its options, split on spaces); its workspace root is this
# build-tree folder, created at startup when missing.
if(TARGET widgetbox_code AND WIDGETBOX_CODE_LSP)
  target_compile_definitions(widgetbox_editor_shell PRIVATE
    WB_SHELL_LSP_ROOT="${CMAKE_BINARY_DIR}/tests/tmp/shell-lsp")
endif()

if(WIDGETBOX_BUILD_TESTS)
  # Every example smoke test sets WIDGETBOX_APP_A11Y_CHECK=1: wb::App walks each window's
  # accessibility tree once at the end and logs "wb::App: a11y: <role> at <path> has no name" for
  # each focusable or actionable node without a name (exit code 3). The examples that drive
  # iterate() themselves return their own code, so the log line fails every test through
  # _wb_a11y_fail. The examples that run without wb::App (embedded, vulkan_embedded) ignore the
  # variable. tests/examples/game_ui/test_accessibility.cpp also walks each of game_ui's screens.
  set(_wb_a11y_fail "wb::App: a11y: ")
  foreach(_wb_ex IN ITEMS hello_world theme_switcher editor_shell data_views hud_demo)
    add_test(NAME example_${_wb_ex}_smoke COMMAND widgetbox_${_wb_ex})
    set_tests_properties(example_${_wb_ex}_smoke PROPERTIES ENVIRONMENT
      "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_SMOKE_ITERATIONS=3;WIDGETBOX_APP_A11Y_CHECK=1"
      FAIL_REGULAR_EXPRESSION "${_wb_a11y_fail}" ${_wb_sdl3_tsan_env})
  endforeach()
  # A program without a TextEdit must not link the text editor: general code that names the class
  # (a dynamic_cast is enough) would bring all of it into every program.
  if(CMAKE_NM AND UNIX AND NOT APPLE)
    add_test(NAME example_hello_world_links_no_text_editor COMMAND ${CMAKE_COMMAND}
      -DNM=${CMAKE_NM} -DFILE=$<TARGET_FILE:widgetbox_hello_world>
      -P ${PROJECT_SOURCE_DIR}/tests/tools/check_not_linked.cmake)
  endif()
  # App::loadTheme logs every theme diagnostic: an error or warning in the example's .wbtheme
  # files (with a position, or a whole-file one such as an unreadable theme file) fails the smoke
  # test. A font diagnostic names the font file, not the .wbtheme, so this does not catch it.
  set_tests_properties(example_theme_switcher_smoke PROPERTIES
    FAIL_REGULAR_EXPRESSION "\\.wbtheme(:[0-9]+:[0-9]+)?: (error|warning):|${_wb_a11y_fail}")
  # hud-ready (the HUD animated) then hud-world-ready (the World tab: 6 anchors, a live damage
  # number, a plate click that reached the terminal screen) on the next line, then, later,
  # hud-demo-exit (the screen and the app destroyed). One pattern: CTest passes when ANY listed
  # pass regex matches, so the order is required by a single regex. A pass regex makes ctest
  # ignore the exit code, so sanitizer reports fail through the fail regex. ".*" between the
  # markers: CMake's "." matches a newline, and "(.|\n)*" backtracks exponentially (see below).
  set_tests_properties(example_hud_demo_smoke PROPERTIES
    FAIL_REGULAR_EXPRESSION "\\.wbtheme(:[0-9]+:[0-9]+)?: (error|warning):|ThreadSanitizer|AddressSanitizer|LeakSanitizer|runtime error|${_wb_a11y_fail}"
    PASS_REGULAR_EXPRESSION "hud-ready[^\n]*\n[^\n]*hud-world-ready.*hud-demo-exit")
  # The editor shell's Script panel with the fake language server (tests/tools/fake_lsp_main.cpp):
  # a server squiggle, its completion, Restart Language Server, and a clean shutdown at close.
  if(TARGET widgetbox_fake_lsp)
    add_test(NAME example_editor_shell_lsp_smoke COMMAND widgetbox_editor_shell)
    set_tests_properties(example_editor_shell_lsp_smoke PROPERTIES ENVIRONMENT
      "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_SMOKE_ITERATIONS=3;\
WIDGETBOX_APP_A11Y_CHECK=1;WB_SHELL_LSP=$<TARGET_FILE:widgetbox_fake_lsp>;WB_SHELL_LSP_ARGS=--mode normal"
      FAIL_REGULAR_EXPRESSION "${_wb_a11y_fail}" TIMEOUT 120 ${_wb_sdl3_tsan_env})
  endif()
  # The scene editor: a few headless frames of the whole editor (every focusable or actionable
  # widget named), and --tour, its scripted walk through the user's paths, which saves its scene
  # in the build tree. The tour's pass regex needs its last step and its exit code in order; a
  # pass regex makes ctest ignore the exit code, so failed checks and sanitizer reports fail it
  # through the fail regex.
  add_test(NAME example_scene_editor_smoke COMMAND widgetbox_scene_editor)
  set_tests_properties(example_scene_editor_smoke PROPERTIES ENVIRONMENT
    "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_SMOKE_ITERATIONS=3;WIDGETBOX_APP_A11Y_CHECK=1"
    FAIL_REGULAR_EXPRESSION "${_wb_a11y_fail}" TIMEOUT 120 ${_wb_sdl3_tsan_env})
  add_test(NAME example_scene_editor_tour
    COMMAND widgetbox_scene_editor --tour "${CMAKE_BINARY_DIR}/tests/tmp/scene_editor_tour")
  set_tests_properties(example_scene_editor_tour PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=offscreen" TIMEOUT 120
    FAIL_REGULAR_EXPRESSION "scene-editor-tour-check-failed|runtime error|AddressSanitizer|LeakSanitizer|ThreadSanitizer"
    PASS_REGULAR_EXPRESSION "scene-editor-tour done.*scene-editor-exit code=0" ${_wb_sdl3_tsan_env})
endif()

# The Layer 3c effects gallery: every built-in effect, a backdrop blur over a moving pattern and
# the test custom shader (tests/shaders/custom_tint.frag, embedded in every format), through
# wb::App, on SDL's renderer or with --vulkan on wb::vulkan (widgetbox::app_vulkan; without it
# --vulkan says so and exits with 77). Its smoke tests run 120 frames and exit (--frames 120
# --exit), both with the effects' draw data checked: headless, and on a Vulkan device under the
# offscreen video driver (label gpu, 77 without one).
include(WidgetBoxEmbed)
# What fails a --vulkan smoke of the galleries, the game menu and the game UI besides its own
# checks: the App's warning about a frame that Vulkan refused or a window that it cannot draw (one
# missed image is not logged), and a validation message, also one that comes only while the App is
# destroyed.
set(_wb_vk_app_fail "cannot be drawn|VUID-")
set(_wb_gallery_sources effects_gallery/main.cpp)
foreach(_wb_fmt IN ITEMS spv dxil msl)
  set(_wb_in "${PROJECT_SOURCE_DIR}/tests/shaders/compiled/custom_tint.frag.${_wb_fmt}")
  set(_wb_out "${CMAKE_CURRENT_BINARY_DIR}/generated/gallery_custom_tint_frag_${_wb_fmt}.cpp")
  if(_wb_fmt STREQUAL "msl")
    set(_wb_nul NUL_TERMINATE)
  else()
    set(_wb_nul "")
  endif()
  wb_embed_file(INPUT "${_wb_in}" SYMBOL custom_tint_frag_${_wb_fmt} OUTPUT "${_wb_out}"
    NAMESPACE gallery ${_wb_nul})
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_wb_in}")
  list(APPEND _wb_gallery_sources "${_wb_out}")
endforeach()
add_executable(widgetbox_effects_gallery ${_wb_gallery_sources})
target_link_libraries(widgetbox_effects_gallery PRIVATE widgetbox::sdl3)
if(TARGET widgetbox_app_vulkan)
  target_link_libraries(widgetbox_effects_gallery PRIVATE widgetbox::app_vulkan)
  target_compile_definitions(widgetbox_effects_gallery PRIVATE WB_GALLERY_VULKAN=1)
else()
  target_compile_definitions(widgetbox_effects_gallery PRIVATE WB_GALLERY_VULKAN=0)
endif()
wb_set_warnings(widgetbox_effects_gallery)
if(WIDGETBOX_BUILD_TESTS)
  add_test(NAME example_effects_gallery_smoke COMMAND widgetbox_effects_gallery --frames 120 --exit)
  set_tests_properties(example_effects_gallery_smoke PROPERTIES ENVIRONMENT
    "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_A11Y_CHECK=1"
    FAIL_REGULAR_EXPRESSION "${_wb_a11y_fail}" TIMEOUT 120 ${_wb_sdl3_tsan_env})
  if(TARGET widgetbox_app_vulkan)
    add_test(NAME example_effects_gallery_vulkan_smoke
      COMMAND widgetbox_effects_gallery --vulkan --frames 120 --exit)
    set_tests_properties(example_effects_gallery_vulkan_smoke PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_A11Y_CHECK=1"
      FAIL_REGULAR_EXPRESSION "${_wb_a11y_fail}|${_wb_vk_app_fail}" SKIP_RETURN_CODE 77 LABELS gpu RESOURCE_LOCK gpu TIMEOUT 120 ${_wb_sdl3_tsan_env})
    # ASan builds: the same third-party leaks as example_embedded_smoke (see the file).
    if("${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*address")
      set_tests_properties(example_effects_gallery_vulkan_smoke PROPERTIES ENVIRONMENT_MODIFICATION
        "LSAN_OPTIONS=string_append::suppressions=${PROJECT_SOURCE_DIR}/tests/sanitizers/lsan.supp")
    endif()
  endif()
endif()

# The Layer 3d skin gallery: every game-facing widget skinned from skins.wbtheme (read in place,
# hot reload on): pixel-art buttons with per-state skins, a tick mark, an 8-frame flame flipbook and
# the other textures generated at startup and named through a TextureResolver, and badge.svg drawn
# at the window's scale. Through wb::App, on either renderer as the effects gallery is. Its smoke
# tests run 120 frames and exit (--frames 120 --exit), as the effects gallery's: headless, and on
# a Vulkan device under the offscreen video driver (label gpu, 77 without one). Both check the
# skins' draw data, and a theme diagnostic fails them.
add_executable(widgetbox_skin_gallery skin_gallery/main.cpp)
target_link_libraries(widgetbox_skin_gallery PRIVATE widgetbox::sdl3)
target_compile_definitions(widgetbox_skin_gallery PRIVATE
  WB_SKIN_GALLERY_DIR="${CMAKE_CURRENT_SOURCE_DIR}/skin_gallery")
if(TARGET widgetbox_app_vulkan)
  target_link_libraries(widgetbox_skin_gallery PRIVATE widgetbox::app_vulkan)
  target_compile_definitions(widgetbox_skin_gallery PRIVATE WB_SKIN_GALLERY_VULKAN=1)
else()
  target_compile_definitions(widgetbox_skin_gallery PRIVATE WB_SKIN_GALLERY_VULKAN=0)
endif()
wb_set_warnings(widgetbox_skin_gallery)
if(WIDGETBOX_BUILD_TESTS)
  add_test(NAME example_skin_gallery_smoke COMMAND widgetbox_skin_gallery --frames 120 --exit)
  set_tests_properties(example_skin_gallery_smoke PROPERTIES ENVIRONMENT
    "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_A11Y_CHECK=1" TIMEOUT 120
    FAIL_REGULAR_EXPRESSION "\\.wbtheme(:[0-9]+:[0-9]+)?: (error|warning):|${_wb_a11y_fail}" ${_wb_sdl3_tsan_env})
  if(TARGET widgetbox_app_vulkan)
    add_test(NAME example_skin_gallery_vulkan_smoke
      COMMAND widgetbox_skin_gallery --vulkan --frames 120 --exit)
    set_tests_properties(example_skin_gallery_vulkan_smoke PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_A11Y_CHECK=1"
      FAIL_REGULAR_EXPRESSION "\\.wbtheme(:[0-9]+:[0-9]+)?: (error|warning):|${_wb_a11y_fail}|${_wb_vk_app_fail}"
      SKIP_RETURN_CODE 77 LABELS gpu RESOURCE_LOCK gpu TIMEOUT 120 ${_wb_sdl3_tsan_env})
    # ASan builds: the same third-party leaks as example_embedded_smoke (see the file).
    if("${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*address")
      set_tests_properties(example_skin_gallery_vulkan_smoke PROPERTIES ENVIRONMENT_MODIFICATION
        "LSAN_OPTIONS=string_append::suppressions=${PROJECT_SOURCE_DIR}/tests/sanitizers/lsan.supp")
    endif()
  endif()
endif()

# The code IDE showcase: a compact code editor on a bundled invented project (C++, Lua, Python
# and C# files compiled in as string literals), built from a DockSpace, a TreeView, TextEdits made
# code editors by widgetbox::code with a host language service, a Problems TableView and a
# Console. Built only with widgetbox::code (no binary and no tests without it). Its smoke tests run
# 120 headless frames and check the opening state, and again with --completion (the completion
# list open) and with --find (the find bar open with matches).
if(TARGET widgetbox_code)
  add_executable(widgetbox_code_ide code_ide/main.cpp code_ide/samples.cpp code_ide/starfall_service.cpp)
  target_link_libraries(widgetbox_code_ide PRIVATE widgetbox::sdl3 widgetbox::code)
  wb_set_warnings(widgetbox_code_ide)
  if(WIDGETBOX_BUILD_TESTS)
    foreach(_wb_case IN ITEMS smoke completion find)
      if(_wb_case STREQUAL "smoke")
        set(_wb_flags "")
        set(_wb_name example_code_ide_smoke)
      else()
        set(_wb_flags "--${_wb_case}")
        set(_wb_name example_code_ide_${_wb_case}_smoke)
      endif()
      add_test(NAME ${_wb_name} COMMAND widgetbox_code_ide ${_wb_flags} --frames 120 --exit)
      set_tests_properties(${_wb_name} PROPERTIES ENVIRONMENT
        "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_A11Y_CHECK=1" TIMEOUT 120
        FAIL_REGULAR_EXPRESSION "code-ide-check-failed|${_wb_a11y_fail}" ${_wb_sdl3_tsan_env})
    endforeach()
    # --open with another language: the Python tool becomes the active tab.
    add_test(NAME example_code_ide_open_smoke COMMAND widgetbox_code_ide --open pack_assets.py --frames 60 --exit)
    set_tests_properties(example_code_ide_open_smoke PROPERTIES ENVIRONMENT
      "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_A11Y_CHECK=1" TIMEOUT 120
      FAIL_REGULAR_EXPRESSION "code-ide-check-failed|${_wb_a11y_fail}" ${_wb_sdl3_tsan_env})
  endif()
endif()

# Dashboard (a showcase): a live analytics dashboard with fake data from a seeded generator, its own
# Painter-drawn charts (line/area, bars, donut, sparklines), animated Counters and ValueBars, glass
# cards (backdrop blur, glow) over a gradient, a sortable TableView, a light/dark toggle, and a card
# grid that reflows 4 -> 2 -> 1 columns. Its smoke tests run 240 headless frames, resizing the
# window between them to check the reflow and that every label and card fits, then check the
# data, the table and the layout; again with --tooltip (a tooltip pinned on a chart point), with
# --light --seed 42 and with --font-scale 1.5 (larger text still fits).
# Its Languages card has fonts of its own (dashboard/fonts, with their licences), built in so that the
# program finds them wherever it runs.
set(_wb_dashboard_sources dashboard/main.cpp dashboard/charts.cpp dashboard/data.cpp)
foreach(_wb_font IN ITEMS "hebrew|NotoSansHebrew-Regular.ttf" "arabic|NotoSansArabic-subset.ttf"
    "japanese|NotoSansJP-subset.otf")
  string(REPLACE "|" ";" _wb_font "${_wb_font}")
  list(GET _wb_font 0 _wb_name)
  list(GET _wb_font 1 _wb_file)
  set(_wb_in "${CMAKE_CURRENT_SOURCE_DIR}/dashboard/fonts/${_wb_file}")
  set(_wb_out "${CMAKE_CURRENT_BINARY_DIR}/generated/dashboard_noto_${_wb_name}.cpp")
  wb_embed_file(INPUT "${_wb_in}" SYMBOL noto_${_wb_name} OUTPUT "${_wb_out}" NAMESPACE dashboard)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_wb_in}")
  list(APPEND _wb_dashboard_sources "${_wb_out}")
endforeach()
add_executable(widgetbox_dashboard ${_wb_dashboard_sources})
target_link_libraries(widgetbox_dashboard PRIVATE widgetbox::sdl3)
wb_set_warnings(widgetbox_dashboard)
if(WIDGETBOX_BUILD_TESTS)
  file(GLOB _wb_db_test_sources CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/examples/dashboard/test_*.cpp")
  add_executable(widgetbox_dashboard_tests ${_wb_db_test_sources} dashboard/charts.cpp dashboard/data.cpp
    "${PROJECT_SOURCE_DIR}/tests/core/test_main.cpp")
  target_include_directories(widgetbox_dashboard_tests PRIVATE dashboard)
  target_link_libraries(widgetbox_dashboard_tests PRIVATE widgetbox::core doctest::doctest)
  wb_set_warnings(widgetbox_dashboard_tests)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(widgetbox_dashboard_tests PRIVATE "-Wno-#warnings")
  endif()
  doctest_discover_tests(widgetbox_dashboard_tests TEST_PREFIX "dashboard: ")
  foreach(_wb_case IN ITEMS smoke tooltip light font_scale)
    if(_wb_case STREQUAL "smoke")
      set(_wb_flags "")
      set(_wb_name example_dashboard_smoke)
    elseif(_wb_case STREQUAL "light")
      set(_wb_flags --light --seed 42)
      set(_wb_name example_dashboard_light_smoke)
    elseif(_wb_case STREQUAL "font_scale")
      set(_wb_flags --font-scale 1.5)
      set(_wb_name example_dashboard_font_scale_smoke)
    else()
      set(_wb_flags "--${_wb_case}")
      set(_wb_name example_dashboard_${_wb_case}_smoke)
    endif()
    add_test(NAME ${_wb_name} COMMAND widgetbox_dashboard ${_wb_flags} --frames 240 --exit)
    set_tests_properties(${_wb_name} PROPERTIES ENVIRONMENT
      "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_A11Y_CHECK=1" TIMEOUT 120
      FAIL_REGULAR_EXPRESSION "dashboard-check-failed|${_wb_a11y_fail}" ${_wb_sdl3_tsan_env})
  endforeach()
endif()

# Media player (a showcase): a music player for an invented library (covers generated in code),
# with simulated playback, its own spectrum, SVG icons skinned from media_player.wbtheme (read in
# place with hot reload) and two layouts that switch live at a width threshold: wide (sidebar,
# album grid, now-playing panel, transport bar) and narrow (one view at a time, a tab bar, a
# mini-player, swipes between views). Its GPU-free core (the library, the covers, the layout rule,
# the playback clock and the spectrum) has doctest cases. Its smoke tests run headless frames that
# drive it with wb::TestDriver, resizing the window across the threshold and back, and check the
# layout and the state after each step: from the wide layout, from the narrow one (--narrow), from
# Now Playing (--now-playing), and stepping the width across the threshold both ways (--sweep). A
# theme diagnostic fails them.
add_library(widgetbox_media_player_core STATIC media_player/library.cpp)
target_include_directories(widgetbox_media_player_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/media_player")
target_link_libraries(widgetbox_media_player_core PUBLIC widgetbox::core)
wb_set_warnings(widgetbox_media_player_core)
# The window (player.cpp, smoke.cpp, widgets.cpp) is a library so its tests can build a Player
# in-process; main.cpp holds only the flags and the loop.
add_library(widgetbox_media_player_gui STATIC media_player/player.cpp media_player/smoke.cpp media_player/widgets.cpp)
target_link_libraries(widgetbox_media_player_gui PUBLIC widgetbox_media_player_core widgetbox::sdl3)
target_compile_definitions(widgetbox_media_player_gui PRIVATE
  WB_MEDIA_PLAYER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/media_player")
wb_set_warnings(widgetbox_media_player_gui)
add_executable(widgetbox_media_player media_player/main.cpp)
target_link_libraries(widgetbox_media_player PRIVATE widgetbox_media_player_gui)
wb_set_warnings(widgetbox_media_player)
if(WIDGETBOX_BUILD_TESTS)
  file(GLOB _wb_mp_test_sources CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/examples/media_player/test_*.cpp")
  add_executable(widgetbox_media_player_tests ${_wb_mp_test_sources} "${PROJECT_SOURCE_DIR}/tests/core/test_main.cpp")
  target_link_libraries(widgetbox_media_player_tests PRIVATE widgetbox_media_player_core doctest::doctest)
  wb_set_warnings(widgetbox_media_player_tests)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(widgetbox_media_player_tests PRIVATE "-Wno-#warnings")
  endif()
  doctest_discover_tests(widgetbox_media_player_tests TEST_PREFIX "media_player: ")
  add_test(NAME widgetbox_media_player_all COMMAND widgetbox_media_player_tests)
  # The window's cases (gui_*.cpp): a headless wb::App on the offscreen driver and a real Player.
  file(GLOB _wb_mp_gui_test_sources CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/examples/media_player/gui_*.cpp")
  add_executable(widgetbox_media_player_gui_tests ${_wb_mp_gui_test_sources}
    "${PROJECT_SOURCE_DIR}/tests/sdl3/test_main.cpp")
  target_link_libraries(widgetbox_media_player_gui_tests PRIVATE widgetbox_media_player_gui doctest::doctest)
  wb_set_warnings(widgetbox_media_player_gui_tests)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(widgetbox_media_player_gui_tests PRIVATE "-Wno-#warnings")
  endif()
  doctest_discover_tests(widgetbox_media_player_gui_tests TEST_PREFIX "media_player gui: "
    PROPERTIES TIMEOUT 120 ${_wb_sdl3_tsan_env})
  add_test(NAME widgetbox_media_player_gui_all COMMAND widgetbox_media_player_gui_tests)
  set_tests_properties(widgetbox_media_player_gui_all PROPERTIES TIMEOUT 120 ${_wb_sdl3_tsan_env})
  foreach(_wb_case IN ITEMS smoke narrow now_playing sweep)
    if(_wb_case STREQUAL "smoke")
      set(_wb_flags "")
      set(_wb_name example_media_player_smoke)
    elseif(_wb_case STREQUAL "now_playing")
      set(_wb_flags --now-playing)
      set(_wb_name example_media_player_now_playing_smoke)
    else()
      set(_wb_flags "--${_wb_case}")
      set(_wb_name example_media_player_${_wb_case}_smoke)
    endif()
    add_test(NAME ${_wb_name} COMMAND widgetbox_media_player ${_wb_flags} --frames 360 --exit)
    set_tests_properties(${_wb_name} PROPERTIES ENVIRONMENT
      "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_A11Y_CHECK=1" TIMEOUT 120
      FAIL_REGULAR_EXPRESSION "media-player-check-failed|\\.wbtheme(:[0-9]+:[0-9]+)?: (error|warning):|${_wb_a11y_fail}"
      ${_wb_sdl3_tsan_env})
  endforeach()
endif()

# Inventory (a showcase): a fantasy RPG character and inventory screen for an invented hero, fully
# skinned from inventory.wbtheme (read in place with hot reload) with nine-slice art generated in
# code at startup: a character sheet of ValueBars, a paper-doll of equipment slots, a 48-cell bag
# with category tabs, search and sorting, drag and drop between the bag, the slots and a salvage
# bin, comparison tooltips, rarity glows and shines, and keyboard and pad navigation with button
# prompts. Its GPU-free core (the items, the bag and equipment rules, the stats, the comparison and
# the art) has doctest cases. Its smoke tests run headless frames that drive it through queued
# input and check the state after each step: the full tour (drag and drop, keyboard, pad, tabs,
# search, sorting, a hover tooltip, a compact window), --tooltip, --pad and a resize sweep
# (--sweep). A theme diagnostic fails them.
add_library(widgetbox_inventory_core STATIC inventory/items.cpp inventory/art.cpp)
target_include_directories(widgetbox_inventory_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/inventory")
target_link_libraries(widgetbox_inventory_core PUBLIC widgetbox::core)
wb_set_warnings(widgetbox_inventory_core)
add_executable(widgetbox_inventory inventory/main.cpp inventory/screen.cpp inventory/smoke.cpp inventory/widgets.cpp)
target_link_libraries(widgetbox_inventory PRIVATE widgetbox_inventory_core widgetbox::sdl3)
target_compile_definitions(widgetbox_inventory PRIVATE WB_INVENTORY_DIR="${CMAKE_CURRENT_SOURCE_DIR}/inventory")
wb_set_warnings(widgetbox_inventory)
if(WIDGETBOX_BUILD_TESTS)
  file(GLOB _wb_inv_test_sources CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/examples/inventory/test_*.cpp")
  add_executable(widgetbox_inventory_tests ${_wb_inv_test_sources} "${PROJECT_SOURCE_DIR}/tests/core/test_main.cpp")
  target_link_libraries(widgetbox_inventory_tests PRIVATE widgetbox_inventory_core doctest::doctest)
  wb_set_warnings(widgetbox_inventory_tests)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(widgetbox_inventory_tests PRIVATE "-Wno-#warnings")
  endif()
  doctest_discover_tests(widgetbox_inventory_tests TEST_PREFIX "inventory: ")
  add_test(NAME widgetbox_inventory_all COMMAND widgetbox_inventory_tests)
  foreach(_wb_case IN ITEMS smoke tooltip pad sweep)
    if(_wb_case STREQUAL "smoke")
      set(_wb_flags "")
      set(_wb_name example_inventory_smoke)
    else()
      set(_wb_flags "--${_wb_case}")
      set(_wb_name example_inventory_${_wb_case}_smoke)
    endif()
    add_test(NAME ${_wb_name} COMMAND widgetbox_inventory ${_wb_flags} --frames 600 --exit)
    set_tests_properties(${_wb_name} PROPERTIES ENVIRONMENT
      "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_A11Y_CHECK=1" TIMEOUT 120
      FAIL_REGULAR_EXPRESSION "inventory-check-failed|\\.wbtheme(:[0-9]+:[0-9]+)?: (error|warning):|${_wb_a11y_fail}"
      ${_wb_sdl3_tsan_env})
  endforeach()
endif()

# Game menu (Layer 3e): a ScreenStack of menus driven by a pad, the keyboard or touch, with
# button prompts and touch controls, through wb::App on either renderer as the effects gallery is.
# Its smoke tests drive it with synthetic input after the frames (D-pad, A, LB/RB, a preset, B, the
# touch demo and the virtual stick): headless, and on a Vulkan device under the offscreen video
# driver (label gpu, 77 without one).
add_executable(widgetbox_game_menu game_menu/main.cpp)
target_link_libraries(widgetbox_game_menu PRIVATE widgetbox::sdl3)
if(TARGET widgetbox_app_vulkan)
  target_link_libraries(widgetbox_game_menu PRIVATE widgetbox::app_vulkan)
  target_compile_definitions(widgetbox_game_menu PRIVATE WB_GAME_MENU_VULKAN=1)
else()
  target_compile_definitions(widgetbox_game_menu PRIVATE WB_GAME_MENU_VULKAN=0)
endif()
wb_set_warnings(widgetbox_game_menu)
if(WIDGETBOX_BUILD_TESTS)
  add_test(NAME example_game_menu_smoke COMMAND widgetbox_game_menu --frames 120 --exit)
  set_tests_properties(example_game_menu_smoke PROPERTIES ENVIRONMENT
    "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;WIDGETBOX_APP_A11Y_CHECK=1" TIMEOUT 120
    FAIL_REGULAR_EXPRESSION "game-menu-check-failed|${_wb_a11y_fail}" ${_wb_sdl3_tsan_env})
  if(TARGET widgetbox_app_vulkan)
    add_test(NAME example_game_menu_vulkan_smoke COMMAND widgetbox_game_menu --vulkan --frames 120 --exit)
    set_tests_properties(example_game_menu_vulkan_smoke PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_A11Y_CHECK=1"
      FAIL_REGULAR_EXPRESSION "${_wb_a11y_fail}|${_wb_vk_app_fail}" SKIP_RETURN_CODE 77 LABELS gpu RESOURCE_LOCK gpu TIMEOUT 120 ${_wb_sdl3_tsan_env})
    # ASan builds: the same third-party leaks as example_embedded_smoke (see the file).
    if("${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*address")
      set_tests_properties(example_game_menu_vulkan_smoke PROPERTIES ENVIRONMENT_MODIFICATION
        "LSAN_OPTIONS=string_append::suppressions=${PROJECT_SOURCE_DIR}/tests/sanitizers/lsan.supp")
    endif()
  endif()
endif()

# The game UI's smoke tests (the target is declared above the mobile return).
if(WIDGETBOX_BUILD_TESTS)
  # One ordered pattern over the tour's markers (a pass regex matches anywhere, so the order needs
  # a single regex); a pass regex makes ctest ignore the exit code, so failures and sanitizer
  # reports fail through the fail regex. The headless tour has no resize and no
  # lifecycle step. ".*" between the markers, never "(.|\n)*": CMake's "." already matches a newline,
  # and the ambiguous alternation backtracks exponentially over a long output that does not
  # match (a sanitizer report), so ctest would hang instead of failing.
  set(_wb_gu_fail "${_wb_a11y_fail}|game-ui-check-failed|\\.wbtheme(:[0-9]+:[0-9]+)?: (error|warning):|ThreadSanitizer|AddressSanitizer|LeakSanitizer|runtime error|Validation Error")
  set(_wb_gu_steps "game-tour menu" "game-tour lobby sorted=ping" "game-tour joined"
    "game-tour hud anchors=7 live=[0-9]+" "game-tour camera yaw=" "game-tour fired hits=[1-9][0-9]*" "game-tour chat sent"
    "game-tour pause blur" "game-tour inventory moved" "game-tour settings preset=phone"
    "game-tour controls sprint=@LeftShift fire=Mouse Secondary"
    "game-tour terminal clicked")
  foreach(_wb_gu_kind IN ITEMS headless sdl3 vulkan)
    set(_wb_gu_pass "game-ui-ready renderer=${_wb_gu_kind}")
    set(_wb_gu_kind_steps ${_wb_gu_steps})
    if(NOT _wb_gu_kind STREQUAL "headless")
      list(APPEND _wb_gu_kind_steps "game-tour lifecycle ok" "game-tour resized ok")
    endif()
    list(APPEND _wb_gu_kind_steps "game-tour quit-to-menu" "game-ui-exit code=0")
    foreach(_wb_gu_step IN LISTS _wb_gu_kind_steps)
      string(APPEND _wb_gu_pass ".*${_wb_gu_step}")
    endforeach()
    set(_wb_gu_pass_${_wb_gu_kind} "${_wb_gu_pass}")
  endforeach()
  add_test(NAME example_game_ui_smoke COMMAND widgetbox_game_ui --headless --tour --exit)
  set_tests_properties(example_game_ui_smoke PROPERTIES ENVIRONMENT
    "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_A11Y_CHECK=1" TIMEOUT 120
    FAIL_REGULAR_EXPRESSION "${_wb_gu_fail}" PASS_REGULAR_EXPRESSION "${_wb_gu_pass_headless}"
    ${_wb_sdl3_tsan_env})
  # The tour takes about 1300 frames; the GPU ones wait for each: 360 s are enough at 4 a second.
  add_test(NAME example_game_ui_sdl3_smoke COMMAND widgetbox_game_ui --tour --exit)
  set_tests_properties(example_game_ui_sdl3_smoke PROPERTIES ENVIRONMENT
    "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_A11Y_CHECK=1"
    FAIL_REGULAR_EXPRESSION "${_wb_gu_fail}|cannot be drawn" PASS_REGULAR_EXPRESSION "${_wb_gu_pass_sdl3}"
    SKIP_RETURN_CODE 77 LABELS gpu RESOURCE_LOCK gpu TIMEOUT 360 ${_wb_sdl3_tsan_env})
  # ASan builds: the same third-party leaks as example_embedded_smoke (see the file).
  if("${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*address")
    set_tests_properties(example_game_ui_sdl3_smoke PROPERTIES ENVIRONMENT_MODIFICATION
      "LSAN_OPTIONS=string_append::suppressions=${PROJECT_SOURCE_DIR}/tests/sanitizers/lsan.supp")
  endif()
  if(TARGET widgetbox_app_vulkan)
    add_test(NAME example_game_ui_vulkan_smoke COMMAND widgetbox_game_ui --vulkan --tour --exit)
    set_tests_properties(example_game_ui_vulkan_smoke PROPERTIES ENVIRONMENT
      "SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_A11Y_CHECK=1"
      FAIL_REGULAR_EXPRESSION "${_wb_gu_fail}|${_wb_vk_app_fail}" PASS_REGULAR_EXPRESSION "${_wb_gu_pass_vulkan}"
      SKIP_RETURN_CODE 77 LABELS gpu RESOURCE_LOCK gpu TIMEOUT 360 ${_wb_sdl3_tsan_env})
    if("${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*address")
      set_tests_properties(example_game_ui_vulkan_smoke PROPERTIES ENVIRONMENT_MODIFICATION
        "LSAN_OPTIONS=string_append::suppressions=${PROJECT_SOURCE_DIR}/tests/sanitizers/lsan.supp")
    endif()
  endif()
endif()

# A host that owns its SDL window, its SDL_GPUDevice and its loop, and embeds WidgetBox with the
# borrowing renderer. Its smoke test draws real frames on a real GPU device: under offscreen the
# windows cannot be claimed, so it draws each one into an offscreen texture instead.
add_executable(widgetbox_embedded embedded/main.cpp)
target_link_libraries(widgetbox_embedded PRIVATE widgetbox::sdl3)
wb_set_warnings(widgetbox_embedded)
if(WIDGETBOX_BUILD_TESTS)
  add_test(NAME example_embedded_smoke COMMAND widgetbox_embedded)
  set_tests_properties(example_embedded_smoke PROPERTIES
    ENVIRONMENT "SDL_VIDEODRIVER=offscreen;WIDGETBOX_EMBEDDED_SMOKE_ITERATIONS=3;WIDGETBOX_APP_A11Y_CHECK=1"
    SKIP_RETURN_CODE 77 LABELS gpu RESOURCE_LOCK gpu TIMEOUT 120 ${_wb_sdl3_tsan_env})
  # ASan builds: suppress the third-party leaks of SDL video init and the Vulkan driver (see the
  # file). string_append keeps a developer's own LSAN_OPTIONS.
  if("${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*address")
    set_tests_properties(example_embedded_smoke PROPERTIES ENVIRONMENT_MODIFICATION
      "LSAN_OPTIONS=string_append::suppressions=${PROJECT_SOURCE_DIR}/tests/sanitizers/lsan.supp")
  endif()
endif()

# A Vulkan host (wb::vulkan): its SDL window, swapchain, render pass and command buffers, with a
# scene image and a render-to-image "terminal" window shown as widgets. Its smoke test draws real
# frames into offscreen images on a real Vulkan device (skipped, 77, without one).
if(TARGET widgetbox_vulkan)
  add_executable(widgetbox_vulkan_embedded vulkan_embedded/main.cpp)
  target_link_libraries(widgetbox_vulkan_embedded PRIVATE widgetbox::vulkan widgetbox::sdl3)
  wb_set_warnings(widgetbox_vulkan_embedded)
  if(WIDGETBOX_BUILD_TESTS)
    add_test(NAME example_vulkan_embedded_smoke COMMAND widgetbox_vulkan_embedded)
    set_tests_properties(example_vulkan_embedded_smoke PROPERTIES
      ENVIRONMENT "SDL_VIDEODRIVER=offscreen;WIDGETBOX_VULKAN_EMBEDDED_SMOKE_ITERATIONS=60;WIDGETBOX_APP_A11Y_CHECK=1"
      SKIP_RETURN_CODE 77 LABELS gpu RESOURCE_LOCK gpu TIMEOUT 120 ${_wb_sdl3_tsan_env})
    # ASan builds: the same third-party leaks as example_embedded_smoke (see the file).
    if("${CMAKE_CXX_FLAGS} ${CMAKE_EXE_LINKER_FLAGS}" MATCHES "-fsanitize=[^ ]*address")
      set_tests_properties(example_vulkan_embedded_smoke PROPERTIES ENVIRONMENT_MODIFICATION
        "LSAN_OPTIONS=string_append::suppressions=${PROJECT_SOURCE_DIR}/tests/sanitizers/lsan.supp")
    endif()
  endif()
endif()

# No example smoke or test reaches the developer's real session or accessibility bus
# (cmake/WidgetBoxTestEnv.cmake): wb::App would otherwise register on it.
foreach(_wb_target IN ITEMS widgetbox_game_ui_tests widgetbox_game_ui_alloc_tests widgetbox_media_player_gui_tests)
  if(TARGET ${_wb_target})
    wb_no_real_dbus_discovered(${_wb_target})
  endif()
endforeach()
wb_no_real_dbus_directory()
