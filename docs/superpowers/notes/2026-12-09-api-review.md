# Public API review before 1.0 (2026-12-09)

Four read-only reviewers each took a slice of `include/widgetbox/` (95 headers, about 25,000
lines) plus the CMake functions apps use to build. Their full findings, with file:line and
call-site counts, are in `api-review-2026-12-09/` (core, widgets, editor, platform).
Each finding is graded:

- **BREAK-NOW:** changing it after 1.0 breaks users.
- **ADDITIVE-LATER:** can be added after 1.0 without breaking anything.
- **DOC:** a doc comment fix only.

| Slice | BREAK-NOW | ADDITIVE-LATER | DOC |
|---|---|---|---|
| core (widget, context, drawing, text, gestures) | 3 + 1 optional | 12 | 5 |
| widgets | 6 | 11 | 2 |
| editor kit (dock, views, properties, themes) | 5 + 1 optional | 12 | 3 |
| platform (app, sdl3, vulkan, native, code, CMake) | 7 | 9 | 3 |

## BREAK-NOW, by slice

**Core**
- C1. `ImageLoader` gets no SVG raster scale and cannot report an error (same shape as loadFont). Pass a request struct; return a result carrying density and an error.
- C2. `PlatformBackend::setTextInput(WindowId, bool)` has no room for input hints (password, numeric keypad). `setTextInputArea` should take the existing `TextInputArea`.
- C3. `RotateGesture::radians` / `kSlopRadians`: the only radians in the API. Change to degrees.
- C4 (optional). `WidgetState` is an unscoped enum, so `wb::Normal`, `wb::Hovered` and the rest sit in the namespace. About 214 mechanical edits.

**Widgets**
- W1. `TouchButton::setLabel` / `label()` mean visible text, but hide `Widget::setLabel`, the accessible name. Rename to `setText` / `text()`.
- W2. `SpanLayerId` / `DecorationLayerId` are interchangeable `uint16_t` aliases. Make them `enum class` like the other ids.
- W3. Dropdown and ComboBox use an `int` index with -1. Use `std::optional<std::size_t>`, like TabBar and ItemView.
- W4. `Menu::navigateOut` is `Signal<int>` carrying ±1. Use a direction enum.
- W5. `WorldScreen::pointerButton(bool down, …, PointerType)` ignores its `type`. Split into pointerDown and pointerUp, without the unused argument.
- W6. `Minimap::centre()` and the `"centre"` part are the API's only British spelling. Rename to center.

**Editor kit**
- E1. `TreeStore::parentOf` / `indexOf` return valid-looking values for an unknown key. Return `std::optional`.
- E2. ItemView's ~45 protected members become frozen API by accident. Decide: a Passkey constructor, or a doc line putting subclassing outside the 1.0 promise.
- E3. `DockArea`, `DockStack` and `DockFrame` have public constructors, and DockArea has protected data. Use a Passkey and private members.
- E4. `wb::property_class_detail` is published in the API reference. Move it to `wb::detail::property_class`.
- E5. `ViewItem::selected()` (a bool) becomes `isSelected()`.
- E6 (optional). `DockLocation::floatIndex` is an `int` with -1. Change it to `std::optional<std::size_t>`.

**Platform**
- P1. `App::onBack` / `onLifecycle` replace their handler under an `on` name, where `on` elsewhere means "connect another". Rename to `setBackHandler(std::function<bool(Window&)>)` and `setLifecycleHandler`.
- P2. `sdl3::Platform` is configured through public fields (an atomic, three `std::function`s and a bool). Use accessors and `set…Handler` methods.
- P3. Test-only `inject*` methods on both renderers, the Device and the Presenter. Move them behind the existing `detail::*Access` friends.
- P4. vulkan `setExternal` / `hasExternal` become `setExternalTexture` / `hasExternalTexture`, matching sdl3.
- P5. `LspClient::messageShown` / `logged` pass MessageType as an `int`. Use an enum.
- P6. `wb_add_app` on Windows builds a console executable, with no switch and no docs.
- P7. The default `BUNDLE_ID` is `org.widgetbox.<target>`, which puts consumers' store identity under WidgetBox's name.

## Cross-slice observations (controller)
- Durations are seconds everywhere, but the type is `double` in some places and `float` in others (all four slices). This is left as is; widening later is mostly source-compatible. New API uses `double`.
- Bool getters mix bare adjectives with `is`/`has`. The rule for new API: a bare adjective when there is a matching setter, `is`/`has`/`can` for derived queries (the editor slice's observed rule).
- The older Widget and Window setters return `void`, while newer ones return `Widget&`. Changing void to `Widget&` is source-compatible, so it can come later.
- Ids: `enum class X : uintN_t` with `Invalid = 0` is the rule. `WindowId` lacks `Invalid` (additive).

## Release-day items found
- `cmake/WidgetBoxInstall.cmake:200-202` writes `COMPATIBILITY SameMinorVersion` (marked as the 0.x setting). It must become `SameMajorVersion` at the 1.0 tag.

## Decisions (the user, 2026-12-09)
- Do every BREAK-NOW item, including the optional C4 (`WidgetState` scoped) and E6 (`floatIndex` optional).
- P6: `wb_add_app` builds a GUI-subsystem executable on Windows by default; a `CONSOLE` keyword opts into a console.
- P7: `BUNDLE_ID` is required for store packaging and signing; desktop and debug phone builds keep the default with a warning.
- E2: ItemView keeps protected members; a doc line says subclassing ItemView is outside the 1.0 compatibility promise.

## Follow-ups after 1.0
- Windows console children: a GUI-subsystem app (P6's default) started from Explorer has no console, so a console child it starts through `sdl3::ProcessLauncher` (an LSP server) opens a visible console window (src/sdl3/process.cpp starts children with SDL_CreateProcessWithProperties without the background flag; SDL adds CREATE_NO_WINDOW only for background processes, and its background flag also forces the exit code to 0). Documented as a known limit in packaging.md section 5 and code.md. Fix (additive): start Windows children with CREATE_NO_WINDOW without SDL's background semantics (our own CreateProcess path, or an SDL property upstream).
