cmake_minimum_required(VERSION 3.30)
# Compiles platform/android's RecreationLogic.java with tests/mobile/recreation/RecreationModelTest.java
# (no Android classes needed) and runs the model (ctest widgetbox_recreation_model).
#   -DJAVAC=<javac> -DJAVA=<java> -DSOURCE=<repo> -DWORK=<dir>
foreach(_v IN ITEMS JAVAC JAVA SOURCE WORK)
  if(NOT ${_v})
    message(FATAL_ERROR "run_recreation_model: -D${_v}=... missing")
  endif()
endforeach()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
execute_process(COMMAND "${JAVAC}" -d "${WORK}"
    "${SOURCE}/platform/android/app/src/main/java/org/widgetbox/app/RecreationLogic.java"
    "${SOURCE}/tests/mobile/recreation/RecreationModelTest.java"
  RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "run_recreation_model: javac failed (${_rc})")
endif()
execute_process(COMMAND "${JAVA}" -cp "${WORK}" org.widgetbox.app.RecreationModelTest RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "run_recreation_model: the model failed (${_rc})")
endif()
