include(FetchContent)
include(WidgetBoxEmbed)

FetchContent_Declare(wb_inter
  URL https://github.com/rsms/inter/releases/download/v4.1/Inter-4.1.zip
  URL_HASH SHA256=9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(wb_inter)

set(_wb_inter_regular "${wb_inter_SOURCE_DIR}/extras/ttf/Inter-Regular.ttf")
set(_wb_inter_semibold "${wb_inter_SOURCE_DIR}/extras/ttf/Inter-SemiBold.ttf")
set(_wb_inter_license "${wb_inter_SOURCE_DIR}/LICENSE.txt")
file(SHA256 "${_wb_inter_regular}" _wb_h)
if(NOT _wb_h STREQUAL "40d692fce188e4471e2b3cba937be967878f631ad3ebbbdcd587687c7ebe0c82")
  message(FATAL_ERROR "Inter-Regular.ttf SHA256 mismatch: ${_wb_h}")
endif()
file(SHA256 "${_wb_inter_semibold}" _wb_h)
if(NOT _wb_h STREQUAL "78a843fade9d4612a5567302fb595b56976eb5fcebf4fea5a5912d638bafcde3")
  message(FATAL_ERROR "Inter-SemiBold.ttf SHA256 mismatch: ${_wb_h}")
endif()
file(SHA256 "${_wb_inter_license}" _wb_h)
if(NOT _wb_h STREQUAL "262481e844521b326f5ecd053e59b98c8b2da78c8ee1bdbb6e8174305e54935a")
  message(FATAL_ERROR "Inter LICENSE.txt SHA256 mismatch: ${_wb_h}")
endif()

set(_wb_gen "${CMAKE_CURRENT_BINARY_DIR}/generated")
wb_embed_file(INPUT "${_wb_inter_regular}" SYMBOL inter_regular OUTPUT "${_wb_gen}/inter_regular.cpp")
wb_embed_file(INPUT "${_wb_inter_semibold}" SYMBOL inter_semibold OUTPUT "${_wb_gen}/inter_semibold.cpp")

# Later tasks add .cpp files here; CONFIGURE_DEPENDS picks them up.
file(GLOB WB_TEXT_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_library(widgetbox_text STATIC ${WB_TEXT_SOURCES}
  "${_wb_gen}/inter_regular.cpp" "${_wb_gen}/inter_semibold.cpp")
add_library(widgetbox::text ALIAS widgetbox_text)
target_link_libraries(widgetbox_text
  PUBLIC widgetbox::core
  PRIVATE ${WB_FREETYPE_TARGET} ${WB_HARFBUZZ_TARGET})
target_include_directories(widgetbox_text PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(widgetbox_text PUBLIC $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
wb_set_warnings(widgetbox_text)
