# Core slice API review (widget, context, geometry, event, painter, text, backend, animation, gesture, accessibility, ...)

BREAK-NOW: 4 (the 4th, WidgetState, is optional: the owner decides)
ADDITIVE-LATER: 12
DOC: 5

---

## BREAK-NOW

### B1. `ImageLoader` cannot receive the raster scale or report an error (the loadFont problem again)
- `include/widgetbox/image.hpp:60`
  `using ImageLoader = std::function<std::optional<DecodedImage>(const std::string& path)>;`
- Today: when a host sets `ThemeFileOptions::imageLoader` (theme_file.hpp:171), SVGs are **not** rasterised at the
  window scale. src/core/theme_file.cpp:269 sets `isSvg = !options_.imageLoader && ...`, so the density is forced to 1.
  The guides document this as a limitation (theming.md:431 and skinning.md:248). A loader also cannot say why it failed.
  `loadFont` (theme_file.hpp:178) gets a message back; this loader can only return nullopt.
- Proposed: `std::function<std::optional<DecodedImage>(const ImageRequest&)>`, where
  `struct ImageRequest { std::string path; float svgScale = 1; }` can gain fields later. The result needs a way to report a
  density and an error message, for example `std::expected<DecodedImage, std::string>` or a result struct with
  `float density`.
- Why now: this is the same shape as the loadFont item the v1 triage moved to Must
  (docs/superpowers/notes/2026-12-08-v1-triage.md:25). It is a `std::function` field, so adding an argument or changing the
  return type later stops every existing loader lambda from compiling. The cheap alternative is to add a second field, such
  as `imageLoaderEx`, later. Either way, decide before 1.0.
- Cost: 7 sites. theme_file.hpp:171; theme_file.cpp:269-283 (3 uses); tests/core/test_theme_file.cpp:506 and 956;
  docs/guides/theming.md:440. This overlaps the theme_file slice.

### B2. `PlatformBackend::setTextInput(WindowId, bool)` has no room for input hints; `setTextInputArea` does not use `TextInputArea`
- `include/widgetbox/backend.hpp:198` `virtual void setTextInput(WindowId, bool /*active*/) {}`
- `include/widgetbox/backend.hpp:206` `virtual void setTextInputArea(WindowId, Rect /*areaLogical*/, float /*cursorOffset*/) {}`
- text_field.hpp:113 already says a platform "secure input" hint (a password keyboard, no IME) is not sent. On phones a
  NumberField wants the numeric keypad and a password field wants no autocorrect. SDL3 supports all of these through
  `SDL_StartTextInputWithProperties`. Every such hint would have to go through this virtual, so its signature has to grow.
  `setTextInputArea` also spells out `(Rect, float)`, while widget.hpp:144 already has `struct TextInputArea { Rect rect; float cursorX; }`,
  which names the same field differently (`cursorX` vs `cursorOffset`).
- Proposed: `virtual void setTextInput(WindowId, const TextInputOptions* /*null: stop*/)`, or keep the bool and add a
  `const TextInputOptions&`, where `TextInputOptions { kind (Text/Number/Password/Email...), multiline, autocorrect ... }`.
  Also `virtual void setTextInputArea(WindowId, const TextInputArea&)`, with `TextInputArea` moved to backend.hpp or
  event.hpp. On the widget side, a new virtual `textInputOptions()` can be added later.
- Why now: these are virtuals that every embedded host overrides. Changing the signature later breaks each override
  (`override` stops compiling). An additive path exists: a new overload whose default forwards to the old one. It would
  leave two overlapping virtuals forever, and the change is cheap now.
- Cost: overriders are sdl3.hpp:545 and 560 with src/sdl3/platform.cpp:360 and 369, tests/core/test_support.hpp:261-262,
  tests/core/test_mobile.cpp:252, tests/alloc/test_alloc_touch_selection.cpp:43-44 and tests/core/test_ime.cpp:390.
  Callers are src/core/focus.cpp:143, 147, 154 and 176, and src/core/backend.cpp:120 and 181. About 15 sites.

### B3. `RotateGesture::radians`: the only angle in the API not in degrees
- `include/widgetbox/gesture.hpp:422-425` has `float radians; float velocity; ///< radians per second`.
  gesture.hpp:431 has `kSlopRadians = 0.1f`.
- Every other angle is in degrees: `RenderTransform::rotate` (transform.hpp:42), `Affine2::rotation(float degrees)`
  (transform.hpp:20), `AnimationBuilder::rotate(fromDegrees, toDegrees)` (animation.hpp:380), `ColorEffect::angle`
  (effects.hpp:51), Minimap and Compass headings (minimap.hpp:91 and 226), and world_anchor.hpp:181. The common use, a
  rotate gesture driving `setRenderTransform({.rotate = g.radians})`, compiles silently and is wrong by a factor of 57.
- Proposed: rename the field to `degrees` (velocity in degrees per second) and `kSlopRadians` to `kSlopDegrees` (about 5.73).
- Why now: a field rename or unit change later breaks or silently miscomputes every handler.
- Cost: 9 sites. tests/core/test_gesture_multitouch.cpp:268, 287, 305, 308 and 366; docs/guides/gestures.md:24;
  gesture.cpp:514 and 533 (internals).

### B4. Optional, the owner decides: `WidgetState` is an unscoped enum at namespace scope
- `include/widgetbox/widget.hpp:92` `enum WidgetState : std::uint8_t { Normal = 0, Hovered = 1, Pressed = 2, Focused = 4, Disabled = 8, Checked = 16 };`
  It comes with three `operator|` overloads, two of which accept any integral (widget.hpp:99-109).
- This puts `wb::Normal`, `wb::Hovered`, `wb::Pressed`, `wb::Focused`, `wb::Disabled` and `wb::Checked` into the namespace.
  It has already constrained design once: accessibility.hpp:46-47 says "A struct of flags, not a bit mask: WidgetState's
  unscoped Disabled, Focused and Checked live in namespace wb". Users with `using namespace wb;` also get collisions with
  their own `Normal` and `Disabled`. Every other enum in the slice is an `enum class`. The only other unscoped enums in
  include/ are nested in classes (command.hpp:73, dialog.hpp:215, dock.hpp:405).
- Proposed: `enum class WidgetState : std::uint8_t` with a small `WidgetStates` flags type (or keep `std::uint8_t` masks with
  `operator|` on the enum class). Callers write `WidgetState::Hovered`.
- Why now: there is no additive path. Scoping it later breaks every unqualified use.
- Cost: high, about 214 unqualified uses in include/src/tests/examples (Hovered 58, Pressed 32, Focused 26,
  Disabled 40, Checked 58). The change is mechanical. If the owner accepts the namespace pollution permanently, drop this item.

---

## ADDITIVE-LATER

### A1. Fluent-setter return types are inconsistent on Widget and Window
- These return `void`, at widget.hpp:349-371, 383, 438-445, 487, 495, 579 and 656: `setVisible`, `setEnabled`,
  `setHitTestVisible`, `setTag`, `setLabel`, `setAccessibleName`, `setAccessibleDescription`, `setAccessibleRole`,
  `setAccessibilityHidden`, `setRenderTransform`, `setOpacity`, `setAnimatableProperty` and `setTheme`.
- The setters next to them return `Widget&`: `setTooltip` (394), `setContextMenu` (428), `setDragSource` (465), `setEffects`
  (509), `setSafeAreaBleed` (515), `setSkin` (549), `setFocusNeighbor` (610) and `setFocusGroup` (618).
- On Window, `setCloseHandler` returns `Window&` (context.hpp:236), while `setClearBackground`, `setTitle`, `setScreenRect`,
  `setSafeInsets`, `setRespectSafeArea` and `setKeyboardAvoidance` return void.
- Changing void to `Widget&` or `Window&` is source-compatible, apart from member-function-pointer users, so this can wait.
  Do it in one sweep.

### A2. `Widget::layout()`: the non-const accessor invalidates layout even when it is only read (footgun)
- widget.hpp:650 `LayoutParams& layout() { invalidateLayout(); return layout_; }`
- A custom container that reads `child->layout().stretch` in `measure()` or `arrange()` gets the non-const overload, because
  `children()` gives non-const `Widget`s. That marks the window dirty during layout, so the window relayouts and redraws
  every frame and never idles. The library had to work around this itself: src/core/layout.cpp:29 says "Read-only access:
  the non-const Widget::layout() would invalidate layout mid-arrange", and splitter.cpp:149 uses `std::as_const`.
- Renaming the mutable accessor would touch about 920 `layout().` sites (155 in examples, README and guides), which is not
  worth it. Instead, add a read accessor (`layoutParams() const`, or a free `paramsOf`), warn about this in the doc comment,
  and optionally ignore invalidation of the subtree being arranged. All of that is additive.

### A3. `FontProvider` virtuals take `(family, size, scale)` positionally
- font.hpp:65-81 has `metrics`, `measure`, `shape` and `caretStops`, all `(…, std::string_view family, float size, float scale, …)`.
- text.hpp:66-67 lists "font weight/style selection beyond family names" as deferred. Shaping language and direction are
  other likely additions. Each would change the signature of a user-overridden virtual.
- There are two additive routes. Weight can go in family names, as "Inter SemiBold" already does. Or add new virtuals that
  take a `const FontSpec&`, whose defaults forward to the old ones. Bundling the triple into a `FontSpec` struct now would
  be cleaner. Cost: 4 virtuals, implemented by MonoTestFont, FontSystem and tests/core/test_paint.cpp:114 and 129, plus the
  TextCache keys and callers. Grade it BREAK-NOW if the owner wants a clean seam.

### A4. `WindowId` has no named invalid value
- backend.hpp:21 `enum class WindowId : std::uint32_t {};`. Its siblings have one: `TextureId::Invalid` (texture_id.hpp:16),
  `TimerId::Invalid` (context.hpp:66) and `ShaderId::Invalid` (effects.hpp:105). `WindowId{}` is already used as "none"
  (accessibility.hpp:152 and 181), and ids start at 1 (`nextId_ = 1`). Adding `Invalid = 0` is additive.

### A5. `PlatformBackend::supportsMultipleWindows()` is a pure virtual rather than a `PlatformCapabilities` flag
- backend.hpp:162, beside `capabilities()` (backend.hpp:239), which holds every other optional service. It can be folded in
  additively: add a flag and give the virtual a default. Keep it as it is for 1.0.

### A6. `Shortcut` takes `bool apple` parameters
- shortcut.hpp:36, 39 and 42: `text(bool apple)`, `matches(const KeyEvent&, bool apple)` and `hasCommandModifier(bool apple)`.
  `Context::appleModifiers()` is a bool too (context.hpp:1158). If display styles grow (for example text vs symbols on
  Apple), add overloads that take a `ShortcutStyle` enum. That is additive.

### A7. `Shortcut`'s modifier fields do not reuse `Modifiers`, and their order differs
- `Modifiers { shift, ctrl, alt, super }` (event.hpp:27) vs `Shortcut { key, primary, ctrl, alt, shift, super }`
  (shortcut.hpp:28). Designated initialisers must follow each order (`Shortcut{.key = k, .primary = true, .shift = s}`,
  text_edit_popups.cpp:272). Reordering would break; leave the order and document it. Noted for consistency only.

### A8. `TransientLayer` spawn overloads are ambiguous with braced points
- transients.hpp:113-122: `spawnNumber(Vec2…)` and `spawnNumber(Vec3…)`, and the same for Text and Icon. `spawnNumber({x, y}, 5)`
  does not compile, which the doc admits. The failure is a compile error, not a silent misbehaviour, so add distinct names
  (`spawnNumberAt(Vec3)` or `spawnWorldNumber`) later if wanted. 63 call sites in src and tests.

### A9. `Widget::label()` returns `std::string_view` while its siblings return `const std::string&`
- widget.hpp:382, vs `tag()` (372), `tooltip()` (395), `Window::title()` (context.hpp:267) and `Command::label()`
  (command.hpp:116). Changing to `const std::string&` later is source-compatible in practice.

### A10. Bool getters mix `is`/`has` prefixes with bare adjectives
- `isTicking()`, `isDragSource()`, `isFallbackFloating()` and `hasFocus()`, vs `visible()`, `enabled()`, `exiting()`,
  `suspended()`, `dragActive()`, `dragSticky()` and `framePrepared()`. Aliases can be added later; pick one rule for new API.

### A11. `ImageAsset` and `loadImage` both have an empty state
- `loadImage` returns `std::optional<ImageAsset>` (image.hpp:102), while `ImageAsset` already has an empty state and
  `explicit operator bool` (image.hpp:84). This is harmless; leave it.

### A12. `Cursor` is nested in `PlatformBackend` but is widget-facing
- `Widget::cursor()` returns `PlatformBackend::Cursor` (widget.hpp:706). A namespace-scope `wb::Cursor` with
  `using Cursor = wb::Cursor;` kept in PlatformBackend is additive.

---

## DOC

### D1. `Window::setClearBackground` says "(default false)"
- context.hpp:256. That is wrong for windows with an OS window: `clearBackground_ = desc.clearBackground.value_or(w->platformWindow_)`
  (src/core/context.cpp:253). WindowDesc::clearBackground (backend.hpp:38-41) documents this correctly. Say "default:
  WindowDesc::clearBackground".

### D2. `Event` variant growth
- event.hpp:154 says code that `std::visit`s an Event exhaustively must handle every alternative. Adding an alternative
  (a pinch or magnify event, a window or focus event) would break such visitors. State the policy explicitly: new
  alternatives may be added in minor versions, so visitors need a catch-all. Otherwise every new event type becomes a 2.0
  change. The same applies to appending enumerators to `Key`, `GamepadButton`, `AccessRole`, `Role` and
  `PlatformBackend::Cursor` (switches without a default).

### D3. effects.hpp uses "logical pixels" for what the rest of the API calls "layout units"
- effects.hpp:19 ("Units are logical pixels unless stated") and effects.hpp:142. context.hpp:94-108 defines "platform
  logical units" as something different (before userScale). These effect lengths are layout units: Painter multiplies them
  by the raster scale. Say "layout units".

### D4. Internal milestone names in a public enum
- widget.hpp:80-88: the `Role` enumerator comments read "The editor chrome (Layer 2a-2)", "(Layer 2b)", "(Layer 2c)" and so
  on. Those are plan milestone names; replace them with plain group names.

### D5. `Context::windows()` does not say how long the span stays valid
- context.hpp:819 `std::span<Window* const> windows() const`. It is invalidated by createWindow and by a destroyWindow that
  runs outside dispatch, so iterating it while destroying windows is a footgun. Say so, as `gamepads()` does
  (context.hpp:996).

---

## Other (one line each, not API)
- `detail::PartSlot` appears in the protected `Widget::slotStyle(detail::PartSlot)` (widget.hpp:858). It is only a
  `std::uint8_t` alias and is used once by a subclass (touch_controls.cpp:303), so it is a cosmetic leak; it could become `std::size_t`.
- `AnimationTrack::custom` doubles as the ShaderParam index, written as a string "0".."15" (animation.hpp:36-41). This is
  stringly typed, but it is theme-data facing, so leave it.
- `Role` (widget.hpp:77), `AccessRole` and `typeName()` are three "what kind" answers. The only logic that reads `Role`
  is dialog.cpp:47. Keeping it costs little; removing it later would break 52 overrides, so keep it.
- detail/*.hpp: no non-detail public header includes `widgetbox/detail/effect_plan.hpp`, `render_plan.hpp` or
  `text_layout.hpp`, and none of their types appear in non-detail signatures. They are effectively private (used by the
  renderer targets). effects.hpp declares `detail::sanitize`, `spreadReach`, `deformReach`, `hashNoise`, `deformOffset` and
  `nextShaderId` in a public header. These are referenced by public doc comments and needed by the renderer libraries, and
  they are clearly marked detail.

---

## Conventions observed (for cross-checking slices)
- **Getters and setters:** no `get` prefix. Setters are `setX`; some return `Derived&` (newer API, layouts, focus and
  effects setters), but the older Widget and Window setters return void (A1). Bool getters are mostly bare adjectives
  (`visible()`, `enabled()`); a few use `is` or `has` (A10).
- **Signals:** public `Signal<...>` members named in the past tense (`destroyed`, `focused`, `blurred`, `tapped`, `panned`,
  `rotated`, `gamepadConnected`, `textureReloadFailed`) or as `xChanged` (`keyboardChanged`, `inputFamilyChanged`,
  `scalePresetChanged`, `systemSettingsChanged`, `inputRedirectChanged`), plus `backRequested`. Arguments are passed by
  value or `const T&` (gesture payload structs). There is no `valueChanged`-style prefixing.
- **Ownership:** the Context owns windows, widgets own their children (`add<T>()` returns `T&`), recognisers are owned by
  their widget (`unique_ptr` overload). Backends, haptics and the accessibility bridge are raw, non-owning pointers (null
  clears). The font provider is a `unique_ptr`, themes are `shared_ptr<const Theme>`, animations are
  `shared_ptr<const Animation>`. ImageAsset owns a texture and holds a `Context*`.
- **Ids:** `enum class X : uintN_t { Invalid = 0 }` for TextureId, TimerId and ShaderId. WindowId and TransientKindId are
  `{}` with 0 meaning none or default (A4).
- **Optional vs sentinel:** `std::optional` is used for "unset" overrides (`setFocusGroup`, `setEffects`,
  `setAccessibleRole`, `keyboardRect`) and for nullable returns. Sentinels remain in `FontSystem::addFont` (-1),
  `AccessInfo` (-1 fields), `Widget::npos` and `focusGroup()`, which returns a pointer although the setter takes an optional.
- **Units:** layout units (logical, divided by userScale) for widget geometry; "platform logical units" for
  Window::size, safe insets and queued events; physical pixels in DrawList. Angles are degrees everywhere except
  RotateGesture (B3). Durations are seconds, but the types are mixed: `double` for Context time, timers, gesture settings,
  double-click and nav repeat, and `float` for animations, Tween, tick dt, theme transitions, `kMaxExitSeconds` and
  `sleepTicking`.
- **Enums:** almost all are `enum class`, the newer ones with `: std::uint8_t` and the older ones (PointerType, Key,
  GamepadButton, WindowKind, PixelFormat, Align, Role, PathStyle, Cursor) with no fixed type. The one unscoped
  namespace-level enum is WidgetState (B4). Enums are appended to, never renumbered (GamepadButton and AnimProperty say so).
- **Option structs:** aggregates with default member initialisers. Fields are appended for designated-init stability
  (WindowDesc says so at backend.hpp:42). Nested StartOptions use two overloads instead of a `= {}` default (GCC).
- **Virtual interfaces:** non-pure virtuals with defaults for anything optional ("custom backends still compile");
  arguments are positional rather than request structs (B2, A3).
- **Doc style:** every public member has a `///` contract, including threading, reentrancy and "runs no user code" notes.
  `@cond WB_INTERNAL` hides detail friends.
- **[[nodiscard]]:** essentially unused (5 uses in all of include/), so its absence is consistent and was not reported per function.
