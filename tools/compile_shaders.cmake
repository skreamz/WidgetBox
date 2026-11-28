# Regenerates the committed UI shader bytecode from the GLSL sources. Maintainers only:
# builds never need shader tools, because src/shaders/compiled/ is committed.
#
#   cmake [-DCHECK=ON] [-DTOOLS_DIR=<dir>] -P tools/compile_shaders.cmake
#
# CHECK=ON compiles into a temporary directory and fails, listing the files, if any committed
# output differs. TOOLS_DIR (default <repo>/build-shadertools) holds the tool builds and is reused.
# Hosts: Linux x86_64 and Windows x64 (DXC ships no other binaries). Needs git, a C++ compiler
# and network access on first run.
#
# Pinned tools:
#   glslang      https://github.com/KhronosGroup/glslang.git
#                tag vulkan-sdk-1.4.363.0 (16.6.0) = e1b562a8bed273a02f30b59b66a5d499793cede5
#   SPIRV-Cross  https://github.com/KhronosGroup/SPIRV-Cross.git
#                tag vulkan-sdk-1.4.363.0 = f11ba9f0b21ba8fc15153d50a2a1ae31ab1cf8f7
#   DXC v1.9.2609
#     Linux x86_64  linux_dxc_2026_09_28.x86_x64.tar.gz
#                   SHA256 96faadc7f5c282d2ffda49804beb4c3ee38127bc252b723234e3c5cdf7aa39a1
#     Windows x64   dxc_2026_09_29.zip
#                   SHA256 ad31b1fc8443175d204f77a611fdb3ef2ec42759bdc2f1167368de24a4a7e7f1
#
# Stages: WB_SHADERS (src/shaders -> src/shaders/compiled), WB_TEST_SHADERS (tests/shaders ->
# tests/shaders/compiled) and WB_EXAMPLE_SHADERS (examples/game_ui/shaders ->
# examples/game_ui/assets/shaders), all from cmake/WidgetBoxShaderList.cmake. Every stage may
# #include "<file>" (GL_GOOGLE_include_directive) relative to itself or to include/, as an
# application's custom shader includes <widgetbox/shaders/custom_effect.glsl>.
#
# Pipeline, for each stage S:
#   glslang -V --target-env vulkan1.0 -I<repo>/include S -o S.spv
#   spirv-cross S.spv --msl --msl-decoration-binding --output S.msl
#   spirv-cross S.spv --hlsl --shader-model 60 --output S.hlsl
#   dxc -T vs_6_0|ps_6_0 -E main S.hlsl -Fo S.dxil
cmake_minimum_required(VERSION 3.30)

get_filename_component(_repo "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT TOOLS_DIR)
  set(TOOLS_DIR "${_repo}/build-shadertools")
endif()
get_filename_component(TOOLS_DIR "${TOOLS_DIR}" ABSOLUTE BASE_DIR "${_repo}")
include("${_repo}/cmake/WidgetBoxShaderList.cmake")

set(_tag "vulkan-sdk-1.4.363.0")
set(_glslang_commit "e1b562a8bed273a02f30b59b66a5d499793cede5")
set(_spirv_cross_commit "f11ba9f0b21ba8fc15153d50a2a1ae31ab1cf8f7")
set(_dxc_base "https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.9.2609")

function(_wb_run)
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE _rc)
  if(NOT _rc EQUAL 0)
    list(JOIN ARGN " " _cmd)
    message(FATAL_ERROR "command failed (${_rc}): ${_cmd}")
  endif()
endfunction()

# Clones <url> at the pinned tag (once), verifies the commit, builds <target>, and sets <out_var>
# to the built executable <exe_name>.
function(_wb_build_tool name url commit target exe_name out_var)
  set(_src "${TOOLS_DIR}/${name}-src")
  set(_bld "${TOOLS_DIR}/${name}-build")
  if(NOT EXISTS "${_src}/.git")
    file(REMOVE_RECURSE "${_src}")
    message(STATUS "Cloning ${name} ${_tag}")
    _wb_run(git -c advice.detachedHead=false clone --quiet --depth 1 --branch "${_tag}" "${url}" "${_src}")
  endif()
  execute_process(COMMAND git -C "${_src}" rev-parse HEAD
    OUTPUT_VARIABLE _head OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _rc)
  if(NOT _rc EQUAL 0 OR NOT _head STREQUAL commit)
    message(FATAL_ERROR "${name}: ${_src} is at '${_head}', expected ${commit} (tag ${_tag}). "
      "Delete ${_src} to re-clone.")
  endif()
  if(NOT EXISTS "${_bld}/CMakeCache.txt")
    message(STATUS "Configuring ${name}")
    _wb_run(${CMAKE_COMMAND} -S "${_src}" -B "${_bld}" -DCMAKE_BUILD_TYPE=Release ${ARGN})
  endif()
  message(STATUS "Building ${name} (${target})")
  _wb_run(${CMAKE_COMMAND} --build "${_bld}" --config Release --target ${target} --parallel)
  if(CMAKE_HOST_WIN32)
    file(GLOB_RECURSE _exe LIST_DIRECTORIES false "${_bld}/${exe_name}.exe")
  else()
    file(GLOB_RECURSE _exe LIST_DIRECTORIES false "${_bld}/${exe_name}")
  endif()
  list(FILTER _exe EXCLUDE REGEX "/CMakeFiles/")
  list(LENGTH _exe _n)
  if(NOT _n EQUAL 1)
    message(FATAL_ERROR "${name}: expected one built ${exe_name} under ${_bld}, found: ${_exe}")
  endif()
  set(${out_var} "${_exe}" PARENT_SCOPE)
endfunction()

# --- Tools -----------------------------------------------------------------------------------

cmake_host_system_information(RESULT _arch QUERY OS_PLATFORM)
string(TOLOWER "${_arch}" _arch)
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND _arch MATCHES "^(x86_64|amd64)$")
  set(_dxc_archive "linux_dxc_2026_09_28.x86_x64.tar.gz")
  set(_dxc_sha256 "96faadc7f5c282d2ffda49804beb4c3ee38127bc252b723234e3c5cdf7aa39a1")
  set(_dxc_rel "bin/dxc")
elseif(CMAKE_HOST_WIN32 AND _arch MATCHES "^(amd64|x86_64|x64)$")
  set(_dxc_archive "dxc_2026_09_29.zip")
  set(_dxc_sha256 "ad31b1fc8443175d204f77a611fdb3ef2ec42759bdc2f1167368de24a4a7e7f1")
  set(_dxc_rel "bin/x64/dxc.exe")
else()
  message(FATAL_ERROR "compile_shaders.cmake runs on Linux x86_64 or Windows x64 only "
    "(DXC ships no binary for ${CMAKE_HOST_SYSTEM_NAME} ${_arch}).")
endif()

file(MAKE_DIRECTORY "${TOOLS_DIR}")

_wb_build_tool(glslang https://github.com/KhronosGroup/glslang.git ${_glslang_commit}
  glslang-standalone glslang GLSLANG
  -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF -DGLSLANG_ENABLE_INSTALL=OFF)
_wb_build_tool(spirv-cross https://github.com/KhronosGroup/SPIRV-Cross.git ${_spirv_cross_commit}
  spirv-cross spirv-cross SPIRV_CROSS
  -DSPIRV_CROSS_ENABLE_TESTS=OFF -DSPIRV_CROSS_SHARED=OFF)

set(_dxc_dir "${TOOLS_DIR}/dxc")
set(_dxc_file "${TOOLS_DIR}/${_dxc_archive}")
set(DXC "${_dxc_dir}/${_dxc_rel}")
if(NOT EXISTS "${DXC}")
  message(STATUS "Downloading ${_dxc_archive}")
  file(DOWNLOAD "${_dxc_base}/${_dxc_archive}" "${_dxc_file}"
    EXPECTED_HASH SHA256=${_dxc_sha256} STATUS _st)
  list(GET _st 0 _code)
  if(NOT _code EQUAL 0)
    message(FATAL_ERROR "DXC download failed: ${_st}")
  endif()
  file(REMOVE_RECURSE "${_dxc_dir}")
  file(ARCHIVE_EXTRACT INPUT "${_dxc_file}" DESTINATION "${_dxc_dir}")
  if(NOT EXISTS "${DXC}")
    message(FATAL_ERROR "DXC archive ${_dxc_archive} has no ${_dxc_rel}")
  endif()
endif()
if(CMAKE_HOST_WIN32)
  set(_dxc_cmd "${DXC}")
else()
  set(_dxc_cmd ${CMAKE_COMMAND} -E env "LD_LIBRARY_PATH=${_dxc_dir}/lib" "${DXC}")
endif()

# --- Compile ---------------------------------------------------------------------------------

set(_work "${TOOLS_DIR}/work")
if(CHECK)
  file(REMOVE_RECURSE "${TOOLS_DIR}/check")
endif()

# _outputs: "<committed dir>|<written dir>|<file>" per output.
set(_outputs "")
foreach(_group IN ITEMS src tests examples)
  if(_group STREQUAL "src")
    set(_stages ${WB_SHADERS})
  elseif(_group STREQUAL "tests")
    set(_stages ${WB_TEST_SHADERS})
  else()
    set(_stages ${WB_EXAMPLE_SHADERS})
  endif()
  if(_group STREQUAL "examples")
    set(_src_dir "${_repo}/examples/game_ui/shaders")
    set(_out_dir "${_repo}/examples/game_ui/assets/shaders")
  else()
    set(_src_dir "${_repo}/${_group}/shaders")
    set(_out_dir "${_src_dir}/compiled")
  endif()
  if(CHECK)
    set(_dest "${TOOLS_DIR}/check/${_group}")
  else()
    set(_dest "${_out_dir}")
  endif()
  file(MAKE_DIRECTORY "${_dest}" "${_work}")
  foreach(_s IN LISTS _stages)
    if(_s MATCHES "\\.vert$")
      set(_profile vs_6_0)
    else()
      set(_profile ps_6_0)
    endif()
    message(STATUS "Compiling ${_group} shader ${_s}")
    _wb_run("${GLSLANG}" -V --target-env vulkan1.0 "-I${_repo}/include" "${_src_dir}/${_s}"
      -o "${_dest}/${_s}.spv")
    _wb_run("${SPIRV_CROSS}" "${_dest}/${_s}.spv" --msl --msl-decoration-binding --output "${_dest}/${_s}.msl")
    _wb_run("${SPIRV_CROSS}" "${_dest}/${_s}.spv" --hlsl --shader-model 60 --output "${_work}/${_s}.hlsl")
    _wb_run(${_dxc_cmd} -T ${_profile} -E main "${_work}/${_s}.hlsl" -Fo "${_dest}/${_s}.dxil")
    # The committed MSL is LF-only (.gitattributes), whatever the host writes.
    file(READ "${_dest}/${_s}.msl" _msl)
    string(REPLACE "\r\n" "\n" _msl "${_msl}")
    file(WRITE "${_dest}/${_s}.msl" "${_msl}")
    foreach(_ext IN ITEMS spv dxil msl)
      list(APPEND _outputs "${_out_dir}|${_dest}|${_s}.${_ext}")
    endforeach()
  endforeach()
endforeach()

if(CHECK)
  set(_differ "")
  foreach(_o IN LISTS _outputs)
    string(REPLACE "|" ";" _o "${_o}")
    list(GET _o 0 _committed)
    list(GET _o 1 _written)
    list(GET _o 2 _f)
    file(SHA256 "${_written}/${_f}" _new)
    if(EXISTS "${_committed}/${_f}")
      file(SHA256 "${_committed}/${_f}" _old)
    else()
      set(_old "")
    endif()
    if(NOT _new STREQUAL _old)
      file(RELATIVE_PATH _rel "${_repo}" "${_committed}/${_f}")
      list(APPEND _differ "${_rel}")
    endif()
  endforeach()
  if(_differ)
    list(JOIN _differ "\n  " _list)
    message(FATAL_ERROR "Committed shader bytecode is out of date; run "
      "'cmake -P tools/compile_shaders.cmake' and commit. Differing files:\n  ${_list}")
  endif()
  list(LENGTH _outputs _n)
  message(STATUS "All ${_n} compiled shaders are up to date.")
else()
  list(LENGTH _outputs _n)
  message(STATUS "Wrote ${_n} compiled shaders to src/shaders/compiled, tests/shaders/compiled and examples/game_ui/assets/shaders")
endif()
