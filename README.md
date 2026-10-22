# WidgetBox

WidgetBox is a professional, open-source C++ GUI library that works with any graphics backend and has the same look and feel on every platform. It is a retained-mode widget tree with lambda callbacks, designed for engine editors, in-game UI and standalone cross-platform apps. It draws its own widgets instead of using OS-native controls.

## Build

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Options: `WIDGETBOX_BUILD_TESTS`, `WIDGETBOX_BUILD_EXAMPLES` (both ON when top-level), `WIDGETBOX_BACKEND_SDL3` (ON by default), `WIDGETBOX_SDL3_TARGET`, `WIDGETBOX_TEXT` (ON by default), `WIDGETBOX_USE_SYSTEM_DEPS`, `WIDGETBOX_FREETYPE_TARGET` and `WIDGETBOX_HARFBUZZ_TARGET` (see Text, below).

## Text

`widgetbox::core` has no dependencies and ships only a monospace test font. Real text lives in the separate `widgetbox::text` target: HarfBuzz shapes it, FreeType rasterizes it, and the Inter font is embedded. It is opt-in: link it and install it on your `Context`. (The upcoming `wb::App` will call `install` automatically.)

```cmake
target_link_libraries(app PRIVATE widgetbox::text)
```

```cpp
#include <widgetbox/text.hpp>

wb::Context ctx;
wb::text::install(ctx);  // every Label and Button now renders Inter
```

Options:

- `WIDGETBOX_TEXT` (default ON): build `widgetbox::text`. With `-DWIDGETBOX_TEXT=OFF` FreeType and HarfBuzz are never downloaded, but `WIDGETBOX_BACKEND_SDL3` (ON by default) still resolves SDL3, which may download about 15.6 MB. A core-only configure that downloads nothing needs `-DWIDGETBOX_TEXT=OFF -DWIDGETBOX_BACKEND_SDL3=OFF`, plus `-DWIDGETBOX_BUILD_TESTS=OFF` when fully offline (the tests download doctest).
- `WIDGETBOX_FREETYPE_TARGET`, `WIDGETBOX_HARFBUZZ_TARGET` (default empty): link this existing target instead of fetching the library. When they are empty, a target the consumer already defined before `add_subdirectory(WidgetBox)` is reused (`freetype` or `Freetype::Freetype`; `harfbuzz::harfbuzz` or `harfbuzz`), so an engine that already builds FreeType or HarfBuzz gets no second copy. Only what is still missing is fetched. If your HarfBuzz target links FreeType, also set `WIDGETBOX_FREETYPE_TARGET` to that FreeType.
- `WIDGETBOX_BACKEND_SDL3` (default ON): build `widgetbox::sdl3`. SDL3 is resolved in this order: `WIDGETBOX_SDL3_TARGET`, an existing `SDL3::SDL3` target, `find_package(SDL3 3.2.0 CONFIG)`, then the pinned 3.4.18 tarball built static.
- `WIDGETBOX_SDL3_TARGET` (default empty): link this existing target instead of finding or fetching SDL3.
- `WIDGETBOX_USE_SYSTEM_DEPS` (default OFF): use installed FreeType, HarfBuzz and SDL3 instead of fetching pinned versions.

### Downloads and offline builds

Unless a target variable, an existing target or `WIDGETBOX_USE_SYSTEM_DEPS` supplies them, FetchContent downloads the pinned release tarballs, checked by SHA256: FreeType 2.14.3 (about 2.7 MB) and HarfBuzz 14.6.0 (about 20 MB), and, with the SDL3 backend, SDL3 3.4.18 (about 15.6 MB). Inter is vendored in `third_party/inter/`, so it is never downloaded. The tests also fetch doctest and a Hebrew test font.

To configure offline, point FetchContent at local copies of the extracted sources:

```sh
cmake -S . -B build \
  -DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_FREETYPE=/path/to/freetype-2.14.3 \
  -DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_HARFBUZZ_SRC=/path/to/harfbuzz-14.6.0 \
  -DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_SDL3=/path/to/SDL3-3.4.18
```

Or use `WIDGETBOX_USE_SYSTEM_DEPS`, the target variables above, or, for core only, `-DWIDGETBOX_TEXT=OFF -DWIDGETBOX_BACKEND_SDL3=OFF` (and `-DWIDGETBOX_BUILD_TESTS=OFF` to skip the doctest download).

### Redistribution

A binary that links `widgetbox::text` contains the Inter font, so it must ship the SIL Open Font License text (`third_party/inter/OFL.txt`) with it, for example in its notices or about box. FreeType's license requires the credit line below in your documentation.

## Compiler minimums (C++26 mode)

- GCC 15
- Clang 20
- MSVC 19.44
- Apple Clang 17
- Android NDK r28

## Third-party notices

- Inter 4.1 (embedded font, vendored in `third_party/inter/`): SIL Open Font License 1.1, see `third_party/inter/OFL.txt`.
- HarfBuzz 14.6.0: MIT license, see `third_party/harfbuzz/COPYING`.
- SDL3 3.4.18: zlib license.
- FreeType: Portions of this software are copyright © 2026 The FreeType Project (https://freetype.org). All rights reserved.

## License

MIT. See `LICENSE`.
