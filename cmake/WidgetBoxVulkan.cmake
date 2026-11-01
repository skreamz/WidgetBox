# The Vulkan headers for widgetbox::vulkan (never the loader: the host passes
# vkGetInstanceProcAddr). Sets WB_VULKAN_HEADERS_TARGET and WB_VULKAN_HEADERS_FETCHED.
#
# First match wins:
#   1. WIDGETBOX_VULKAN_HEADERS_TARGET: that existing target, nothing fetched.
#   2. A Vulkan::Headers target the consumer already defined before add_subdirectory(WidgetBox).
#   3. find_package(VulkanHeaders CONFIG QUIET) (the Vulkan-Headers package).
#   4. find_package(Vulkan QUIET)'s Vulkan::Headers (FindVulkan, which also needs the loader).
#   5. The pinned Vulkan-Headers tarball (version, URL and hash in WidgetBoxVulkanPin.cmake), via
#      FetchContent (name widgetbox_vulkan_headers, so FETCHCONTENT_SOURCE_DIR_WIDGETBOX_VULKAN_HEADERS
#      points it at a local copy for offline builds) as the internal target wb_vulkan_headers.
#      Never with WIDGETBOX_USE_SYSTEM_DEPS. The fetched headers are not installed: the installed
#      package finds the consumer's own (WidgetBoxConfig.cmake).
include(FetchContent)
include(WidgetBoxDeps)
include(WidgetBoxVulkanPin)

set(WIDGETBOX_VULKAN_HEADERS_TARGET "" CACHE STRING
  "Existing Vulkan headers target to link instead of finding or fetching Vulkan-Headers (empty: auto)")

set(WB_VULKAN_HEADERS_FETCHED OFF)

wb_existing_target(WB_VULKAN_HEADERS_TARGET "${WIDGETBOX_VULKAN_HEADERS_TARGET}" Vulkan::Headers)
set(_wb_vulkan_source "target ${WB_VULKAN_HEADERS_TARGET}")

if(NOT WB_VULKAN_HEADERS_TARGET)
  find_package(VulkanHeaders CONFIG QUIET)
  if(TARGET Vulkan::Headers)
    set(WB_VULKAN_HEADERS_TARGET Vulkan::Headers)
    set(_wb_vulkan_source "package VulkanHeaders ${VulkanHeaders_VERSION}")
  endif()
endif()

if(NOT WB_VULKAN_HEADERS_TARGET)
  find_package(Vulkan QUIET)
  if(TARGET Vulkan::Headers)
    set(WB_VULKAN_HEADERS_TARGET Vulkan::Headers)
    set(_wb_vulkan_source "package Vulkan ${Vulkan_VERSION}")
  endif()
endif()

if(NOT WB_VULKAN_HEADERS_TARGET)
  if(WIDGETBOX_USE_SYSTEM_DEPS)
    message(FATAL_ERROR "WidgetBox: WIDGETBOX_USE_SYSTEM_DEPS is ON, but no Vulkan headers were found "
      "(the VulkanHeaders package, or FindVulkan's Vulkan::Headers). Install them, name a target with "
      "WIDGETBOX_VULKAN_HEADERS_TARGET, or set WIDGETBOX_BACKEND_VULKAN=OFF.")
  endif()
  if(NOT WB_VULKAN_HEADERS_SHA256)
    message(FATAL_ERROR "WidgetBox: WB_VULKAN_HEADERS_SHA256 is not set in WidgetBoxVulkanPin.cmake")
  endif()
  # Download only (SOURCE_SUBDIR names no CMakeLists.txt): Vulkan-Headers' own project would
  # define Vulkan::Headers in this build, and install(EXPORT) would then resolve the export's
  # $<INSTALL_INTERFACE:Vulkan::Headers> to that non-exported target and fail.
  FetchContent_Declare(widgetbox_vulkan_headers
    URL "${WB_VULKAN_HEADERS_URL}"
    URL_HASH SHA256=${WB_VULKAN_HEADERS_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR widgetbox-headers-only)
  FetchContent_MakeAvailable(widgetbox_vulkan_headers)
  add_library(wb_vulkan_headers INTERFACE)
  target_include_directories(wb_vulkan_headers SYSTEM INTERFACE
    "$<BUILD_INTERFACE:${widgetbox_vulkan_headers_SOURCE_DIR}/include>")
  set(WB_VULKAN_HEADERS_TARGET wb_vulkan_headers)
  set(WB_VULKAN_HEADERS_FETCHED ON)
  set(_wb_vulkan_source "fetched ${WB_VULKAN_HEADERS_VERSION}")
endif()

message(STATUS "WidgetBox: Vulkan headers from ${_wb_vulkan_source}")
