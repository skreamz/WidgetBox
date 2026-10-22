# Helpers shared by the dependency-resolution modules (WidgetBoxTextDeps, WidgetBoxSDL3).
include_guard(GLOBAL)

option(WIDGETBOX_USE_SYSTEM_DEPS "Use installed dependencies (FreeType, HarfBuzz, SDL3) instead of fetching them" OFF)

# Sets <out> to the first of <override>, then the candidate targets, that exists.
function(wb_existing_target out override)
  if(override)
    if(NOT TARGET "${override}")
      message(FATAL_ERROR "WidgetBox: '${override}' is not a target. Define it before add_subdirectory(WidgetBox).")
    endif()
    set(${out} "${override}" PARENT_SCOPE)
    return()
  endif()
  foreach(_wb_candidate IN LISTS ARGN)
    if(TARGET "${_wb_candidate}")
      set(${out} "${_wb_candidate}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  set(${out} "" PARENT_SCOPE)
endfunction()
