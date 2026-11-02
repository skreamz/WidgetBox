# Runs the Vulkan GPU test executable with a Vulkan driver manifest that does not exist (the
# loader then has no driver) and checks its exit code.
# -DEXE=<path> -DEXPECT=<code> -DREQUIRE=ON|OFF (sets or unsets WB_REQUIRE_GPU)
cmake_minimum_required(VERSION 3.30)
if(REQUIRE)
  set(_wb_env WB_REQUIRE_GPU=1)
else()
  set(_wb_env --unset=WB_REQUIRE_GPU)
endif()
execute_process(
  COMMAND ${CMAKE_COMMAND} -E env ${_wb_env} --unset=VK_ICD_FILENAMES --unset=VK_ADD_DRIVER_FILES
    VK_DRIVER_FILES=widgetbox-nonexistent.json SDL_VIDEODRIVER=offscreen "${EXE}"
  RESULT_VARIABLE _wb_rc OUTPUT_VARIABLE _wb_out ERROR_VARIABLE _wb_err)
if(NOT _wb_rc STREQUAL "${EXPECT}")
  message(FATAL_ERROR "expected exit ${EXPECT}, got ${_wb_rc}\n${_wb_out}${_wb_err}")
endif()
message(STATUS "exit ${_wb_rc} as expected: ${_wb_err}")
