// The app entry point. Include in the one source file that defines
// `int main(int argc, char* argv[])`. On Android and iOS this makes it SDL's entry point; on
// desktop it is harmless.
//
// It is the only WidgetBox header besides sdl3.hpp that includes an SDL header. Build the app
// with wb_add_app (cmake/WidgetBoxApp.cmake), which makes the Android shared library or the iOS
// bundle that SDL's entry point expects.
#pragma once

#include <SDL3/SDL_main.h>
