# Runs the GPU test executable with a GPU driver that does not exist and checks its exit code.
# -DEXE=<path> -DEXPECT=<code> -DREQUIRE=ON|OFF (sets or unsets WB_REQUIRE_GPU)
cmake_minimum_required(VERSION 3.30)
if(REQUIRE)
  set(_wb_env WB_REQUIRE_GPU=1)
else()
  set(_wb_env --unset=WB_REQUIRE_GPU)
endif()
execute_process(
  COMMAND ${CMAKE_COMMAND} -E env ${_wb_env} SDL_GPU_DRIVER=widgetbox-nonexistent "${EXE}"
  RESULT_VARIABLE _wb_rc OUTPUT_VARIABLE _wb_out ERROR_VARIABLE _wb_err)
if(NOT _wb_rc STREQUAL "${EXPECT}")
  message(FATAL_ERROR "expected exit ${EXPECT}, got ${_wb_rc}\n${_wb_out}${_wb_err}")
endif()
message(STATUS "exit ${_wb_rc} as expected: ${_wb_err}")
