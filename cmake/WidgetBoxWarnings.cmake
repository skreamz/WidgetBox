function(wb_set_warnings target)
  if(MSVC)
    # Headers included with angle brackets (the standard library, SDL, vendored libraries) are
    # external and warning-free, as system headers are under GCC and Clang. Without this, /W4
    # reports conversions inside std templates, e.g. <optional> when an int is assigned to a
    # std::optional<float> such as LayoutParams::preferred.w.
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8
      /external:anglebrackets /external:W0)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      # Proxies for MSVC /W4 C4244, C4267, C4305, C4389 and C4456-C4457. -Wshadow-uncaptured-local
      # also catches what NDK clang reports under -Wshadow (a lambda local shadowing an outer
      # structured binding); init-captures must not reuse the name they move from.
      target_compile_options(${target} PRIVATE
        -Wshorten-64-to-32 -Wimplicit-int-conversion -Wimplicit-float-conversion
        -Wimplicit-int-float-conversion -Wsign-compare -Wshadow -Wshadow-uncaptured-local)
    endif()
    if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
      target_compile_options(${target} PRIVATE -Wa,-mbig-obj)
    endif()
  endif()
endfunction()
