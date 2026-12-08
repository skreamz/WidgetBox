# WidgetBox — Design

Date: 2026-10-21
Status: approved by the user (2026-10-21). Implemented: Layers 1–4 (Layer 4 completed 2026-12-05). The layer specs (`2026-10-24-layer2-editor-kit-design.md`, `2026-10-31-layer3-game-kit-design.md`, `2026-11-29-layer4-mobile-polish-design.md`) extend it; open items are in `docs/superpowers/notes/`.

Decisions are marked **(user)** when the user made them and **(designer's call)** when they were made on the user's behalf and can still be changed.

## 1. Intent

WidgetBox is a professional, open-source C++ GUI library that works with any graphics backend and has the same look and feel on every platform.

The user is building a game engine and a game. WidgetBox will be the UI for both:

- the **engine editor**: dense tool UI with docking panels, trees, property inspectors and toolbars
- the **in-game UI**: menus, HUDs and heavily styled screens

Later, the user also wants to build **standalone cross-platform apps** with it. These should look identical everywhere because WidgetBox draws its own widgets instead of using OS-native controls, the way Godot's editor or Blender do. **(user)**

Influences: Dear ImGui (drop-in, works with little setup, backend-agnostic), Unreal Engine's UI (UMG/Slate) and Godot's Control nodes (retained widget trees, editor-grade tooling, skinnable). **(user)**

## 2. Goals

1. **Retained-mode widget tree.** The user builds the UI once. Widgets persist, and only changes are applied. **(designer's call, confirmed by user)**
2. **Callbacks are lambdas or plain functions.** For example, `button.onClick([&]{ ... })`. The user never writes an event loop or dispatches events by hand. **(user)**
3. **Works with any graphics backend.** The core contains no graphics API code. **(user)**
4. **Works out of the box with little setup.** A default backend ships with the library, so a "hello world" window is a few lines. **(user)**
5. **Fully themeable.** This covers simple token changes (colors, fonts) all the way to full image-based reskinning. **(user)**
6. **Cross-platform:** Windows, macOS, Linux, Android and iOS from day one, with game consoles reachable through custom backends. **(user)**
7. **Usable for games, editors and apps** from the same library. **(user)**
8. **Looks modern by default.** The default theme should feel closer to VS Code, Figma or the Unreal 5 editor than to ImGui. **(user, via anti-goal)**

## 3. Non-goals

- **Native OS widgets or a native look.** WidgetBox draws everything itself. **(user)**
- **Immediate-mode API as the primary model.** ImGui-style "redraw every frame from code" is not the main programming model. **(designer's call)**
- **Writing console backends in this project.** Console SDKs are under NDA. The backend interface must make console ports straightforward, but none ship in the repo. **(designer's call)**
- **Screen-reader accessibility in the first layers.** It is out of scope for layers 1–4, but the widget tree should keep enough semantic information (role, label, value, focus) that an accessibility bridge can be added later without redesign. **(designer's call)**
- **Built-in multithreaded UI.** The UI tree is single-threaded. Other threads post work to the UI thread (see §6.3). **(designer's call)**

## 4. Anti-goals: it fails if…

- **…it looks dated or is hard to style, like Dear ImGui.** **(user)** Specifically:
  - styling must not require push/pop calls around widget code
  - the out-of-the-box theme must look polished, with anti-aliasing, rounded corners, soft shadows, crisp text at any DPI and subtle state transitions
- …users must write or own an event loop to get events.
- …it only builds on one compiler, or needs bleeding-edge language features, so that platforms drop out.
- …adding a new graphics backend means touching the core.

## 5. Constraints

| Constraint | Detail |
|---|---|
| Language | **C++26 mode, restricted to features that GCC, Clang and MSVC all support at the time of writing (user).** Static reflection and other partially supported C++26 features must not be required. They may be used later behind an opt-in CMake option once all three compilers support them. "Major compilers" means GCC, Clang, MSVC, **Apple Clang (Xcode)** and the **Android NDK's Clang**, because phones are a target. The usable feature set is what all five support. Each compiler is built with its C++26 flag (`-std=c++2c` / `/std:c++latest`). Pin minimum versions in the README (designer's call). Console toolchains are not gated in CI. Anything they lack is handled by the console port. |
| Build | **CMake (user).** It must be consumable through `add_subdirectory`, `FetchContent` and `find_package` (installed config package). |
| License | **MIT (user).** Every dependency must be MIT-compatible and permit commercial, closed-source use. |
| Platforms | Windows, macOS, Linux, Android and iOS supported by the default backend. Consoles via custom backends. |
| Dependencies | Keep them minimal. The core may depend on text libraries (§6.6) and small permissive image decoders (§6.7). All windowing and graphics dependencies stay in backends. |

## 6. Architecture

### 6.1 Module split (designer's call)

```
widgetbox::core     — widget tree, layout, input routing, focus, theming,
                      text, animation, draw-list generation. No graphics/OS code.
widgetbox::widgets  — the standard widget set (may live in core; builder's choice)
widgetbox::editor   — layer 2 editor kit
widgetbox::game     — layer 3 game kit
widgetbox::sdl3     — default backend: platform (window/input) + renderer (SDL_GPU)
```

Each is a separate CMake target. Users link only what they need.

### 6.2 Backend interface

The core produces **draw data** each frame: vertex and index buffers plus a list of draw commands (texture handle, clip rectangle, index range, optional shader or effect id). This is the same idea as ImGui's `ImDrawData`, extended for richer effects. The design must leave room for:

- textures, including a font atlas the backend uploads and updates incrementally
- clip rectangles, and rounded-rectangle clipping for skinned UI
- a small set of built-in effects: solid, textured, SDF text and shapes, blurred shadow. The backend implements these.
- render-to-texture (a 3D viewport inside an editor panel, or UI drawn onto an in-world surface)

There are two backend roles, defined as abstract interfaces or concepts (builder's choice):

- **Renderer backend:** creates and updates textures, then draws the draw data.
- **Platform backend:** windows, input events (mouse, keyboard, touch, gamepad, text/IME), clipboard, cursors, DPI and display info, and timers.

**Default backend: SDL3 (designer's call).** SDL3 covers windows, input, touch, gamepads and IME on all target PCs and phones. SDL3's GPU API covers Vulkan, Metal and Direct3D 12. SDL3 is zlib-licensed and has official console ports available to licensed developers. The SDL3 renderer must support two modes: **owning** its GPU device (standalone) and **borrowing** a host-supplied device and command buffer, so it can render into an engine's existing frame (embedded). The engine's renderer is still undecided **(user)**, so the renderer interface must not assume WidgetBox owns the device, swapchain or submission. Additional backends (raw Vulkan, OpenGL, D3D11, etc.) are adapters added later.

### 6.3 Two ways to run (designer's call)

**Embedded** (engine, game): the host owns the loop. Each frame it feeds input and calls something like:

```cpp
ui.update(dt);           // processes queued input, runs callbacks, animations, layout
ui.render(renderer);     // or: auto& dd = ui.drawData(); host renders it
```

**Standalone** (apps): WidgetBox owns the window and loop. The user writes no loop:

```cpp
int main() {
    wb::App app{"My App"};
    auto& root = app.window().root();
    root.add<wb::Button>("Click me").onClick([] { /* ... */ });
    return app.run();
}
```

In standalone mode, the app **redraws only when something changes** (input, animation, invalidation). That saves battery on laptops and phones.

**Multiple OS windows (user).** Docked panels in the engine editor must be able to tear off into separate OS windows, and this must work in **embedded mode** too. The foundation (layer 1) must therefore be multi-window from the start:
- Draw data, input, DPI and focus are **per window**.
- The platform interface lets WidgetBox ask the platform layer to create, move, resize and destroy extra OS windows. In embedded mode, the platform layer may be the host's own adapter (similar to Dear ImGui's multi-viewport support).
- The renderer interface can render to multiple targets/swapchains in one frame.
- If a platform can't create extra windows (phones, consoles), torn-off panels fall back to floating panels inside the main window.

Tear-off is **opt-in per panel through the widget's own properties**, for example `panel.setDetachable(true)` **(user)**. Panels without it can still dock and float, but never leave the main window.

**Threading:** callbacks run on the UI thread. A thread-safe `post(fn)` lets other threads schedule work on it.

### 6.4 Widget tree and callbacks

- Parents own their children. A child is created via `parent.add<T>(args...)`, which returns a reference for chaining. The exact ownership and handle model is left to the builder, but it must be safe when a callback removes widgets (including its own) during dispatch.
- Events are exposed as `onX(callable)` (click, change, hover, focus, drag, etc.). A callback may take event details, for example `onChange([](float v){...})`.
- Removing a widget disconnects its callbacks automatically. Subscribing to a widget from outside returns a scoped handle that disconnects when destroyed (designer's call).
- The tree keeps semantic info (role, label, value) for future accessibility (§3).

### 6.5 Layout (designer's call)

- Box layouts (row and column, with stretch factors, alignment and spacing), grid, and anchors/margins (Godot-style) for free-positioned game UI
- size constraints (min, max, preferred) and scroll containers
- **layout units** (platform logical units ÷ user scale; physical pixels = layout × DPI × user scale), so the same UI works on 4K monitors, phones and TVs

### 6.6 Text

The core includes proper text shaping and rendering. This is central to the "not dated" goal.

- **HarfBuzz** (MIT) for shaping: kerning, ligatures, complex scripts, right-to-left
- **FreeType** (FTL, BSD-style with attribution) for rasterization. Glyphs are cached in a dynamic atlas. SDF or MSDF rendering should be used where it helps (scalable game UI) (builder's choice of technique).
- UTF-8 throughout, font fallback chains, and an IME/composition-aware text field
- The default theme ships with an embedded, permissively licensed UI font so text works without setup. Inter is suggested (designer's call).

### 6.7 Theming (user wants all of this)

1. **Design tokens.** Named values: palette, fonts and sizes, spacing scale, corner radius, border widths, shadow presets, transition timings. Built-in **Dark** and **Light** themes.
2. **Per-widget styles.** Styles are set per widget type and per tag or class (e.g. `Button.danger`), with per-state variants: normal, hovered, pressed, focused, disabled, checked/selected.
3. **Full skinning.** Any style property can use images: nine-slice frames, textures, custom fonts and image-based icons.
Image decoding (designer's call): the core includes small permissive decoders, **stb_image** (PNG/JPG, public domain/MIT) and **nanosvg** (SVG icons, zlib), so themes load and render headless (snapshot tests, hot reload) without a backend. Hosts can override this with their own loader callback, for example to use an engine's asset system.
4. **Theme files with hot reload.** Themes can be built in C++ or loaded from a text file. Saving the file updates the running app instantly (designer's call). Format (designer's call): a small CSS-like syntax with selectors such as `Button`, `Button.danger`, `Button:hover`, and token references.
5. **Scoped themes.** Any subtree can use a different theme. For example, the editor uses one theme while the game viewport inside it uses another (designer's call).
6. **Animated state transitions.** Hovering or pressing interpolates properties over time, defined in the theme.

## 7. Delivery layers (user agreed to layering)

Each layer is usable before the next begins. Layers 2 and 3 may proceed in parallel once layer 1 is done.

### Layer 1 — Foundation
- core: tree, callbacks, layout, input routing, focus/keyboard navigation, DPI scaling, invalidation and redraw-on-demand
- text system (§6.6) and theming system (§6.7) with modern Dark/Light defaults
- draw-data output and the backend interfaces
- SDL3 platform and renderer backend
- embedded and standalone modes, multi-window capable (§6.3)
- **Runs on Android and iOS (user)**, not just compiles. This requires app lifecycle handling (suspend/resume, GPU device/surface loss and recreation, re-uploading textures including the font atlas), basic touch, mobile build setup (Gradle/Android Studio project, Xcode project via CMake), and the standalone hello-world running on both. The backend interfaces include lifecycle hooks from the start.
- input: mouse, keyboard, touch (basic tap/drag), gamepad focus navigation
- widgets: Label, Button, Checkbox, Radio, Slider, ProgressBar, TextField (single line), Dropdown/ComboBox, ScrollArea, Image, Panel/Frame, Spacer/Separator, Tooltip
- examples: standalone hello-world app (desktop, Android, iOS), embedded example with a host-owned loop, theme switcher

### Layer 2 — Editor kit
Docking panels with tabs (drag to split, tear-off into separate OS windows where the platform allows), menu bar and context menus, toolbar, tree view, property inspector (designer's call: **adapter-based**. The inspector renders property descriptors the host supplies (name, type, getter/setter, metadata such as range or category). WidgetBox ships a small optional helper for registering C++ types by hand, but it does not own a reflection system), splitter, table/list with sorting and virtualization for large data, multi-line text editor, color picker, numeric drag fields, file dialogs (WidgetBox-drawn), modal dialogs, notifications.

### Layer 3 — Game kit
Rich animation (tweens, sequences), image skinning showcase themes, full gamepad/controller navigation and focus maps, UI scaling presets for TV and handheld, render-to-texture/world-space UI, and an example game menu and HUD.

### Layer 4 — Mobile polish
Gestures (pinch, swipe, long press), momentum scrolling, on-screen keyboard and safe-area handling (notches, rounded corners), and polished store-ready packaging examples. (Basic mobile running is layer 1.)

## 8. Quality bar ("professional")

- **Tests (designer's call):** unit tests for layout, input routing, theming and text. **Snapshot tests** go through a headless software or null renderer, so draw output can be compared without a GPU. CI runs on Windows (MSVC), Linux (GCC, Clang) and macOS (Apple Clang), plus Android and iOS build jobs. Mobile runtime testing runs on emulators/simulators in CI where practical, plus manual device checks per release.
- **Docs:** API reference generated from headers, a getting-started guide and a theming guide.
- **Examples** for each layer.
- **Warnings-clean** at high warning levels on all three compilers.
- **CMake:** `WIDGETBOX_BUILD_EXAMPLES`, `WIDGETBOX_BUILD_TESTS` and `WIDGETBOX_BACKEND_SDL3` options. Dependencies come via `FetchContent` by default, with an option to use system or vcpkg/Conan packages.

## 9. Left to the builder

- exact class names and namespace layout (the `wb::` prefix is a suggestion)
- the widget ownership and handle mechanism, and the callable wrapper type (subject to §6.4 safety rules)
- the backend interface style (virtual interfaces vs concepts)
- the SDF/MSDF vs bitmap glyph strategy
- the exact grammar of the theme file
- the test framework (any MIT-compatible one)
- internal performance strategies (batching, caching, virtualization) as long as large editor UIs stay smooth
