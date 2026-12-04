# The icon plumbing of wb_add_app(ICON): which widgetbox_icon to run, and the build rule that runs
# it. Included by WidgetBoxApp.cmake; also used on its own by tests/packaging/nested_tool.
#
#   _wb_app_icon_tool(<out-var>)
#       The command that runs widgetbox_icon, chosen in this order:
#       1. WIDGETBOX_ICON_TOOL (a cache entry or variable): used as it is.
#       2. When not cross-compiling and this build has the widgetbox_icon target (WidgetBox
#          itself, via add_subdirectory): $<TARGET_FILE:widgetbox_icon>, built with the project.
#       3. A nested build at configure time, once per build directory (the path is cached in
#          _WB_ICON_HOST_TOOL): the tool's own CMakeLists is configured and built with no toolchain
#          file, so it runs on the build machine. It is the path of a cross build (Android, iOS)
#          and of every consumer of an installed WidgetBox, which has no widgetbox_icon target.
#          The generator is the consumer's, except Xcode (which would build for iOS), which becomes
#          "Unix Makefiles". A failure is a FATAL_ERROR that names WIDGETBOX_ICON_TOOL.
#       The tool's sources are tools/icon in the source tree and <this directory>/icon when
#       installed (WidgetBoxInstall.cmake copies them, with the headers they need, next to this
#       file). Without ICON nobody calls this, so no tool is built or needed.
#
#   _wb_app_icons(<target> <set> <out-dir> [<stamp-var>])
#       Runs the tool for the app <target>: --set <set> (android, ios or desktop) with the
#       calling wb_add_app's ICON and ICON_BACKGROUND (_wb_ICON, _wb_ICON_BACKGROUND, absolute
#       paths) into <out-dir>, as an add_custom_command whose DEPENDS are the source, the
#       background image and the tool. <stamp-var> receives the output stamp,
#       <out-dir>.<set>-icons.stamp (beside <out-dir>, newer than everything the tool wrote), for
#       the caller's own rules to depend on.
#       It also adds the custom target <target>_icons_<set>, and <target>_icons, one per app,
#       which covers every set generated for that app (the first call creates it and each call
#       adds its set to it). The app itself depends only on the set its own build uses, ios or
#       desktop; the android set is for the generated Gradle project, whose store targets
#       (<target>_apk_debug, _apk, _aab) depend on <target>_icons_android, so a desktop build of
#       the app never generates the Android icons.

# <out> is the directory holding the tool's sources.
function(_wb_app_icon_sources out)
  set(_wb_candidates
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/icon"
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/icon")
  foreach(_wb_candidate IN LISTS _wb_candidates)
    if(EXISTS "${_wb_candidate}/CMakeLists.txt")
      cmake_path(NORMAL_PATH _wb_candidate)
      set(${out} "${_wb_candidate}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  list(JOIN _wb_candidates " or " _wb_text)
  message(FATAL_ERROR "wb_add_app: the icon tool's sources are missing (looked in ${_wb_text}); "
                      "set WIDGETBOX_ICON_TOOL to a widgetbox_icon executable")
endfunction()

function(_wb_app_icon_tool out)
  if(WIDGETBOX_ICON_TOOL)
    set(${out} "${WIDGETBOX_ICON_TOOL}" PARENT_SCOPE)
    return()
  endif()
  if(NOT CMAKE_CROSSCOMPILING AND TARGET widgetbox_icon)
    set(${out} "$<TARGET_FILE:widgetbox_icon>" PARENT_SCOPE)
    return()
  endif()

  if(_WB_ICON_HOST_TOOL AND EXISTS "${_WB_ICON_HOST_TOOL}")
    set(${out} "${_WB_ICON_HOST_TOOL}" PARENT_SCOPE)
    return()
  endif()
  _wb_app_icon_sources(_wb_src)
  set(_wb_dir "${CMAKE_BINARY_DIR}/_wb_icon_host")
  # Xcode would build for iOS (and a nested Xcode project cannot run a host tool at configure time).
  if(CMAKE_GENERATOR STREQUAL "Xcode")
    set(_wb_generator "Unix Makefiles")
  else()
    set(_wb_generator "${CMAKE_GENERATOR}")
  endif()
  set(_wb_exe "")
  if(CMAKE_HOST_WIN32)
    set(_wb_exe ".exe")
  endif()
  # Every configuration puts the tool in <dir>/bin (a per-configuration variable is not given a
  # configuration subdirectory), so the path is the same for Makefiles, Ninja and Visual Studio.
  set(_wb_tool "${_wb_dir}/bin/widgetbox_icon${_wb_exe}")
  set(_wb_configure_args -S "${_wb_src}" -B "${_wb_dir}" -G "${_wb_generator}"
    -DCMAKE_BUILD_TYPE=Release
    "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=${_wb_dir}/bin"
    "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE=${_wb_dir}/bin")
  if(_wb_generator STREQUAL CMAKE_GENERATOR AND CMAKE_MAKE_PROGRAM)
    list(APPEND _wb_configure_args "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}")
  endif()
  # No toolchain file: the tool runs here. An environment one would be applied by CMake too.
  set(_wb_env "${CMAKE_COMMAND}" -E env --unset=CMAKE_TOOLCHAIN_FILE)
  message(STATUS "WidgetBox: building the host icon tool in ${_wb_dir}")
  execute_process(COMMAND ${_wb_env} "${CMAKE_COMMAND}" ${_wb_configure_args}
    RESULT_VARIABLE _wb_rc OUTPUT_VARIABLE _wb_log ERROR_VARIABLE _wb_log)
  if(_wb_rc EQUAL 0)
    execute_process(COMMAND ${_wb_env} "${CMAKE_COMMAND}" --build "${_wb_dir}" --config Release
      RESULT_VARIABLE _wb_rc OUTPUT_VARIABLE _wb_log ERROR_VARIABLE _wb_log)
  endif()
  if(NOT _wb_rc EQUAL 0 OR NOT EXISTS "${_wb_tool}")
    message(FATAL_ERROR "wb_add_app: building the host icon tool (widgetbox_icon) failed (${_wb_rc}):\n"
                        "${_wb_log}\nBuild widgetbox_icon for this machine yourself and set "
                        "WIDGETBOX_ICON_TOOL to its path.")
  endif()
  set(_WB_ICON_HOST_TOOL "${_wb_tool}" CACHE INTERNAL "The host widgetbox_icon built by wb_add_app")
  set(${out} "${_wb_tool}" PARENT_SCOPE)
endfunction()

function(_wb_app_icons target set out_dir)
  if(NOT DEFINED _wb_ICON)
    message(FATAL_ERROR "_wb_app_icons(${target}): no ICON (call it from wb_add_app only)")
  endif()
  _wb_app_icon_tool(_wb_tool)
  # Beside <out-dir>, not in it: aapt2 and actool scan their res/ and .xcassets directories.
  set(_wb_stamp "${out_dir}.${set}-icons.stamp")
  set(_wb_args --set ${set} --source "${_wb_ICON}" --out "${out_dir}")
  set(_wb_depends "${_wb_ICON}")
  if(DEFINED _wb_ICON_BACKGROUND AND NOT _wb_ICON_BACKGROUND STREQUAL "")
    list(APPEND _wb_args --background "${_wb_ICON_BACKGROUND}")
    if(NOT _wb_ICON_BACKGROUND MATCHES "^#")
      list(APPEND _wb_depends "${_wb_ICON_BACKGROUND}")
    endif()
  endif()
  # A tool path from WIDGETBOX_ICON_TOOL or the nested build is a file to depend on; the target
  # file is a generator expression, which also orders the build after widgetbox_icon.
  add_custom_command(OUTPUT "${_wb_stamp}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${out_dir}"
    COMMAND "${_wb_tool}" ${_wb_args}
    COMMAND "${CMAKE_COMMAND}" -E touch "${_wb_stamp}"
    DEPENDS ${_wb_depends} "${_wb_tool}"
    COMMENT "Generating the ${set} icons of ${target}"
    VERBATIM)

  # One <target>_icons per app, extended by every set; the app depends on its own set only.
  if(NOT TARGET ${target}_icons)
    add_custom_target(${target}_icons)
  endif()
  add_custom_target(${target}_icons_${set} DEPENDS "${_wb_stamp}")
  add_dependencies(${target}_icons ${target}_icons_${set})
  if(NOT set STREQUAL "android")
    add_dependencies(${target} ${target}_icons_${set})
  endif()

  if(ARGC GREATER 3)
    set(${ARGV3} "${_wb_stamp}" PARENT_SCOPE)
  endif()
endfunction()

# The desktop icon of <target> (an executable): the 256 px PNG embedded as app_icon.cpp, which
# registers it with wb::sdl3::setAppIcon before main, and on Windows icon.ico as the executable's
# resource (app_icon.rc, "1 ICON", the path relative to the .rc file, so the first and lowest
# icon id: Explorer shows it). Everything is generated in <build dir>/wb-app/<target>.
function(_wb_app_desktop_icon target)
  set(_wb_dir "${CMAKE_CURRENT_BINARY_DIR}/wb-app/${target}")
  _wb_app_icons(${target} desktop "${_wb_dir}" _wb_stamp)
  set(_wb_cpp "${_wb_dir}/app_icon.cpp")
  add_custom_command(OUTPUT "${_wb_cpp}"
    COMMAND "${CMAKE_COMMAND}" "-DPNG=${_wb_dir}/icon-256.png" "-DOUT=${_wb_cpp}"
      -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WidgetBoxAppIconSource.cmake"
    DEPENDS "${_wb_stamp}" "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WidgetBoxAppIconSource.cmake"
    COMMENT "Embedding the icon of ${target}"
    VERBATIM)
  target_sources(${target} PRIVATE "${_wb_cpp}")
  if(WIN32)
    set(_wb_rc "${_wb_dir}/app_icon.rc")
    file(WRITE "${_wb_rc}.tmp" "1 ICON \"icon.ico\"\n")
    file(COPY_FILE "${_wb_rc}.tmp" "${_wb_rc}" ONLY_IF_DIFFERENT)
    file(REMOVE "${_wb_rc}.tmp")
    set_property(SOURCE "${_wb_rc}" PROPERTY OBJECT_DEPENDS "${_wb_stamp}")
    target_sources(${target} PRIVATE "${_wb_rc}")
  endif()
endfunction()
