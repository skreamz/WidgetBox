function(wb_set_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8)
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
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
      # Proxy for MSVC /W4 C4458: GCC's -Wshadow reports a local that hides a member of the class
      # or of a base (Clang's does not). Neither reports one hiding a member of an enclosing
      # class from a nested class, which MSVC also does.
      target_compile_options(${target} PRIVATE -Wshadow)
    endif()
    if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
      target_compile_options(${target} PRIVATE -Wa,-mbig-obj)
    endif()
  endif()
endfunction()
