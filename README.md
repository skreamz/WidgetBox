# WidgetBox

WidgetBox is a professional, open-source C++ GUI library that works with any graphics backend and has the same look and feel on every platform. It is a retained-mode widget tree with lambda callbacks, designed for engine editors, in-game UI and standalone cross-platform apps. It draws its own widgets instead of using OS-native controls.

## Build

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Options: `WIDGETBOX_BUILD_TESTS`, `WIDGETBOX_BUILD_EXAMPLES` (both ON when top-level), `WIDGETBOX_BACKEND_SDL3`, `WIDGETBOX_TEXT` (ON by default, see below), `WIDGETBOX_USE_SYSTEM_DEPS`.

## Text

`widgetbox::core` has no dependencies and ships only a monospace test font. Real text (FreeType shaping via HarfBuzz, with an embedded Inter font) lives in the separate `widgetbox::text` target, which is opt-in: link it and call `wb::text::install(ctx)` to give a `Context` real text. (The upcoming `wb::App` will call it automatically.)

- `WIDGETBOX_TEXT` (default ON): build `widgetbox::text`. With `-DWIDGETBOX_TEXT=OFF` only core is configured and nothing is downloaded.
- `WIDGETBOX_USE_SYSTEM_DEPS` (default OFF): use installed FreeType and HarfBuzz instead of fetching pinned versions with FetchContent. The Inter font is always fetched (it is data).

## Compiler minimums (C++26 mode)

- GCC 15
- Clang 20
- MSVC 19.44
- Apple Clang 17
- Android NDK r28

## Third-party notices

- Inter 4.1 (embedded font): SIL Open Font License 1.1, see `third_party/inter/OFL.txt`.
- HarfBuzz 14.6.0: MIT license, see `third_party/harfbuzz/COPYING`.
- FreeType: Portions of this software are copyright © 2026 The FreeType Project (https://freetype.org). All rights reserved.

## License

MIT. See `LICENSE`.
