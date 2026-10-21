# WidgetBox

WidgetBox is a professional, open-source C++ GUI library that works with any graphics backend and has the same look and feel on every platform. It is a retained-mode widget tree with lambda callbacks, designed for engine editors, in-game UI and standalone cross-platform apps. It draws its own widgets instead of using OS-native controls.

## Build

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Options: `WIDGETBOX_BUILD_TESTS`, `WIDGETBOX_BUILD_EXAMPLES` (both ON when top-level), `WIDGETBOX_BACKEND_SDL3`.

## Compiler minimums (C++26 mode)

- GCC 15
- Clang 20
- MSVC 19.44
- Apple Clang 17
- Android NDK r28

## License

MIT. See `LICENSE`.
