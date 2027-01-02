# widgetbox::code: lexers, incremental highlighting, editing plug-ins and language services for
# TextEdit, built on its public hooks, and one private one for the phone keyboard's defaults. Its
# sources include widgetbox/... public headers, the standard library and their own files; there is
# no src/core include path and no platform backend.
include(WidgetBoxEmbed)

# Later tasks add .cpp files here; CONFIGURE_DEPENDS picks them up.
file(GLOB WB_CODE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
# The LSP client (lsp_*.cpp) is desktop only (WIDGETBOX_CODE_LSP; forced OFF on Android and iOS).
if(NOT WIDGETBOX_CODE_LSP)
  list(FILTER WB_CODE_SOURCES EXCLUDE REGEX "/lsp_[^/]*$")
endif()

# The code font: JetBrains Mono Regular 2.304 (SIL OFL 1.1), copied byte-exact with its OFL text
# from the JetBrains Runtime's lib/fonts. Embedded only when widgetbox::text is built, because
# only wb::text::FontSystem can register a face.
set(_wb_code_font_sources "")
if(TARGET widgetbox_text)
  set(_wb_mono_dir "${PROJECT_SOURCE_DIR}/third_party/jetbrains-mono")
  set(_wb_mono_regular "${_wb_mono_dir}/JetBrainsMono-Regular.ttf")
  foreach(_wb_pin IN ITEMS
      "JetBrainsMono-Regular.ttf=a0bf60ef0f83c5ed4d7a75d45838548b1f6873372dfac88f71804491898d138f"
      "OFL.txt=cba21c71f3727ba46904a35430c384cedc1e7fcdbb2b8ac0aae093af729290f6")
    string(REPLACE "=" ";" _wb_pin "${_wb_pin}")
    list(GET _wb_pin 0 _wb_pin_file)
    list(GET _wb_pin 1 _wb_pin_hash)
    # Re-run this check (re-configure) whenever the file changes.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_wb_mono_dir}/${_wb_pin_file}")
    file(SHA256 "${_wb_mono_dir}/${_wb_pin_file}" _wb_h)
    if(NOT _wb_h STREQUAL _wb_pin_hash)
      message(FATAL_ERROR "third_party/jetbrains-mono/${_wb_pin_file}: SHA256 ${_wb_h} does not match the pin ${_wb_pin_hash}")
    endif()
  endforeach()
  set(_wb_gen "${CMAKE_CURRENT_BINARY_DIR}/generated")
  wb_embed_file(INPUT "${_wb_mono_regular}" SYMBOL code_font_regular OUTPUT "${_wb_gen}/code_font_regular.cpp"
    NAMESPACE wb::code::detail)
  list(APPEND _wb_code_font_sources "${_wb_gen}/code_font_regular.cpp")
endif()

add_library(widgetbox_code STATIC ${WB_CODE_SOURCES} ${_wb_code_font_sources})
add_library(widgetbox::code ALIAS widgetbox_code)
set_target_properties(widgetbox_code PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME code)
target_link_libraries(widgetbox_code PUBLIC widgetbox::core)
target_compile_features(widgetbox_code PUBLIC ${WB_CXX_STANDARD_FEATURE})
if(TARGET widgetbox_text)
  target_link_libraries(widgetbox_code PUBLIC widgetbox::text)
  target_compile_definitions(widgetbox_code PUBLIC WB_CODE_HAS_FONT=1)
else()
  target_compile_definitions(widgetbox_code PUBLIC WB_CODE_HAS_FONT=0)
endif()
if(WIDGETBOX_CODE_LSP)
  # One I/O thread per language server.
  find_package(Threads REQUIRED)
  target_link_libraries(widgetbox_code PUBLIC Threads::Threads)
  target_compile_definitions(widgetbox_code PUBLIC WB_CODE_HAS_LSP=1)
  # The clientInfo.version the LSP client sends in initialize.
  set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/lsp_client.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
    WB_CODE_VERSION="${PROJECT_VERSION}")
else()
  target_compile_definitions(widgetbox_code PUBLIC WB_CODE_HAS_LSP=0)
endif()
target_compile_options(widgetbox_code PUBLIC $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
wb_set_warnings(widgetbox_code)
