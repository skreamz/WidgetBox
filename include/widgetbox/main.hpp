// The app entry point. Every wb_add_app program includes it in exactly one source file: the one
// that defines `int main(int argc, char* argv[])` (main must take those two parameters, because
// SDL renames it to `SDL_main(int, char**)` where it supplies the entry point).
//   - Android and iOS: it makes main SDL's entry point.
//   - Windows: it supplies the WinMain that wb_add_app's GUI-subsystem executable starts from
//     (and, with MSVC, a main for a CONSOLE build), which calls main. Without it the link fails:
//     MSVC reports LNK2019 "unresolved external symbol WinMain", MinGW "undefined reference to
//     WinMain".
//   - Linux and macOS desktop: nothing changes; main stays the entry point.
//
// It is the only WidgetBox header besides sdl3.hpp that includes an SDL header. Build the app
// with wb_add_app (cmake/WidgetBoxApp.cmake), which makes the Android shared library or the iOS
// bundle that SDL's entry point expects.
#pragma once

#include <SDL3/SDL_main.h>
