# Runs the mobile smoke app on the desktop, headless under the offscreen video driver, for a few
# continuous frames. cmake -DAPP=<widgetbox_mobile_smoke> -P run_desktop_smoke.cmake
# Passes only with exit code 0 and the final marker, so a crash after the marker still fails.
cmake_minimum_required(VERSION 3.30)
if(NOT APP)
  message(FATAL_ERROR "usage: cmake -DAPP=<widgetbox_mobile_smoke> -P run_desktop_smoke.cmake")
endif()
set(ENV{SDL_VIDEODRIVER} offscreen)
set(ENV{WIDGETBOX_APP_HEADLESS} 1)
# Both pipes into one variable: SDL logs to stderr.
execute_process(
  COMMAND "${APP}" --wb-smoke-continuous --wb-smoke-exit-after=5
  RESULT_VARIABLE _wb_rc OUTPUT_VARIABLE _wb_out ERROR_VARIABLE _wb_out
  TIMEOUT 50)

set(_wb_errors "")
if(NOT _wb_rc STREQUAL "0")
  list(APPEND _wb_errors "exit code ${_wb_rc}, expected 0")
endif()
# Whole lines: main's start (once per process; the Android script counts it across an activity
# re-creation), the first frame, the geometry it logs, the TextEdit laid out and painted, the
# highlighted TextEdit painted with its keyword (at once without widgetbox::code), the skinned
# checkbox's tick mark in the draw data (headless: no pixel readback), the input family (desktop:
# keyboard-mouse), the virtual stick's value after an injected touch drag, a button prompt's glyph
# in the draw data, the HUD's world anchor placed at the window's centre with its transient live,
# the minimap's green map in the draw data (headless: no pixel readback), the app's asset read
# through the base path (the test runs in an empty directory), the system settings at startup
# (the desktop reports no text scale or reduced motion; the appearance is whatever SDL says), and
# the final marker.
foreach(_wb_marker IN ITEMS
    "WB_SMOKE main-start"
    "WB_SMOKE frames=1"
    "WB_SMOKE skin-mark skipped \\(headless, drawn\\)"
    "WB_SMOKE input-family=keyboard-mouse"
    "WB_SMOKE gesture-defaults long-press=0\\.50 double-tap=0\\.50 slop=8 overscroll=bounce haptics=1"
    "WB_SMOKE selection-handles=teardrop"
    "WB_SMOKE touch-stick ok value=0\\.[0-9][0-9],0\\.00"
    "WB_SMOKE prompt ok"
    "WB_SMOKE hud ok anchor=[0-9]+,[0-9]+ transients=1"
    "WB_SMOKE minimap ok \\(headless, drawn\\)"
    "WB_SMOKE asset ok bytes=19"
    "WB_SMOKE size=[0-9]+x[0-9]+ dpi=[0-9.]+ safe=[0-9]+,[0-9]+,[0-9]+,[0-9]+"
    "WB_SMOKE textedit-ready"
    "WB_SMOKE code-ready"
    "WB_SMOKE settings text-scale=1\\.00 reduced-motion=[01] appearance=[a-z]+"
    "WB_SMOKE quit code=0")
  if(NOT _wb_out MATCHES "${_wb_marker}(\r?\n|$)")
    list(APPEND _wb_errors "no line matching '${_wb_marker}'")
  endif()
endforeach()

if(_wb_errors)
  list(JOIN _wb_errors "\n  " _wb_text)
  message(FATAL_ERROR "mobile smoke failed:\n  ${_wb_text}\n--- output ---\n${_wb_out}")
endif()
message(STATUS "mobile smoke passed:\n${_wb_out}")
