# WidgetBox Layer 3f: HUD and World UI (world-anchored widgets and edge indicators, pooled transient elements, minimap and compass, and UI rendered into the world with injected input) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:**
- Name plates, quest markers and health bars follow 3D positions through the host's camera, using the host's projection callback.
- A target that is off-screen or behind the camera either hides or becomes an edge indicator clamped inside the safe area, with an arrow pointing toward it. Distance can fade or scale it.
- Damage numbers and pop-ups come from a fixed pool. They need no per-element allocation and no relayout, and hundreds can be live at once.
- A minimap shows a masked, rotating map texture with markers. A compass is a scrolling strip with cardinal labels and markers. The map content is the host's.
- A WidgetBox window becomes a screen inside the 3D world.
  - The host renders it into an image and turns ray hits into texture coordinates, which WidgetBox treats as a pointer.
  - Gamepad and keyboard focus can enter the screen and leave it with back.
  - The host can tell when the screen's drawing changed, so it re-renders only then.
- A reference HUD proves the whole kit allocates nothing per frame, never relayouts in steady state, and paints within budget.

(design §2 goal 8 (all but the bars, counters and touch controls, which shipped in 3a and 3e), goal 9, §6 "3f" and "World projection", and §8's reference HUD.)

**Architecture:**
- **Everything is a core widget or a GPU-free helper.** No renderer gains a shader or a draw-data feature.
  - The one new drawing primitive, `Painter::imagePolygon`, emits textured triangles, which both renderers already draw.
  - A world screen is an ordinary logical `Window`. The host draws it into its own image with the existing paths: SDL3 `RenderTarget`, or Vulkan `renderToImage`.
- **World anchors are placed by render transform, never by layout.**
  - `WorldAnchorLayer` wraps each anchored widget in an internal slot. Each slot is laid out once at its measured size.
  - `reproject()` calls the host's `WorldProjector` once per anchor. It then sets each slot's translate, scale and opacity. A moving marker only repaints.
  - The user's widget keeps its own transform and opacity free for its own animations.
- **Transients are not widgets.** `TransientLayer` is one widget holding a fixed-capacity array of entries: a number, a short text or an icon, plus motion.
  - It ticks while entries live, and paints them with cached glyph runs, one per character for numbers, as `Counter` does.
- **World screens** add three small pieces of core state:
  - `Window::contentHash()`, a lazily computed FNV-1a over the last painted `DrawList`;
  - `Context::redirectInput(Window*)`, which sends keyboard and gamepad input queued for any window to a world screen;
  - `WorldScreen`, a helper owning the window, a content root that catches back, and pointer state for ray input.

**Tech Stack:** As 3e:
- the C++26 common subset, CMake 4.4, Ninja, doctest 2.4.12;
- Vulkan-Headers `vulkan-sdk-1.4.363.0` and the Vulkan 1.1 floor;
- SDL 3.4.18 (pinned), with lavapipe and the validation layer in CI;
- NDK r30.

No new shader and no new dependency. Compilers: GCC 16.2, Clang 23, AppleClang and MSVC (CI).

**Spec:** `docs/superpowers/specs/2026-10-31-layer3-game-kit-design.md`. This plan implements:
- §2 goal 8:
  - anchoring inside the safe area, through `Canvas` anchors with Task 1's `Canvas::setSafeArea`, and Task 3's edge clamping;
  - world-anchored widgets and edge indicators;
  - transients;
  - minimap and compass;
- §2 goal 9 in full;
- §2 goal 1 "fast and crisp" for every new widget;
- §4 "a HUD with animated bars, a hundred damage numbers and a dozen world markers takes visible frame time, or causes hitches";
- §5 (core GPU-free, bounds counted, injectable clock, the Android rule);
- §6 "3f", "World projection" and "Input follows what the player sees";
- §8:
  - the reference HUD budget;
  - "Behaviour tests for … world anchoring and edge clamping, and pointer injection into world UI";
  - crispness at scales 1x to 3x;
  - renderer parity;
  - the three checkers.

**Depends on** 3e, merged to `main` (6ff900d, CI green). The branch is `layer3f`.

## Global Constraints

- **Inherited from 3e's Global Constraints** (verbatim in intent):
  - the C++26 subset;
  - the library bans: `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected`, `std::span::at`, and any C++23 library feature missing from the NDK's or Apple's libc++;
  - MIT; ASCII-only public headers; `-Werror`;
  - doctest test names contain no `;`; no enumerator is named `None`;
  - every new target calls `wb_set_warnings`;
  - module boundaries: core stays GPU-free and OS-free; SDL code stays in `wb::sdl3`; Vulkan code stays in `wb::vulkan`;
  - bounds are counted, never wall-clock. All motion and lifetimes come from `update(dt)` (animation time, `dt * timeScale`), which tests drive.
- **Android:** Android testing runs only through `cmake -DJOB=android -P tools/ci/run.cmake` on the isolated test emulator. Never run a bare adb. Never touch emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never move, rename or delete an AVD. Never push or trigger a workflow.
- **MSVC is CI-only. Use these local proxies:**
  - GCC builds with `-Wshadow`, and every task must be clean under it.
  - No local may be named after a member, whether inherited or of an enclosing class. Never name a local `focused`, `blurred`, `destroyed`, `pressed`, `released`, `held`, `moved`, `scrolled`, `left` or `backRequested` inside `Widget` subclasses, their `Impl`s or `WorldScreen`.
  - A public float field that takes literals is a plain `float` (infinity means "off"), never `std::optional<float>`.
  - No implicit narrowing: `static_cast` where float meets int, and where 64 bits meet 32 bits (C4244/C4267).
  - Never use `%zu` or other C99 length modifiers in `SDL_Log` or printf-style formats. Cast to `unsigned long long` and use `%llu`.
  - A test target that calls `std::getenv` uses `SDL_getenv` or gets `_CRT_SECURE_NO_WARNINGS`.
- **The distro-SDL lesson from 3e:** the `lavapipe` CI job builds against Ubuntu's SDL 3.4.2, not the pinned 3.4.18. Use no SDL symbol newer than 3.4.2 in tests or library code. If one is needed, guard it with `SDL_VERSION_ATLEAST(3, 4, 3)` at least, never `(3, 4, 0)`.
- **Existing behaviour is the default.** Nothing existing changes unless a world screen redirects input or a new widget is used. Every existing test passes unchanged, and layout and paint stay byte-identical.
- **Nothing allocates per steady-state frame**, measured with 3a's convention (30 warm-up frames, then 120 measured frames). This covers:
  - `reproject()` of an unchanged anchor set;
  - transient spawns and expiry within capacity;
  - minimap and compass paint, and marker moves;
  - `WorldScreen` pointer input;
  - `contentHash()`.

  Growth may allocate: adding anchors, kinds or markers; `setCapacity`; the first shape of each new string or glyph size.
- **Lifetime:**
  - Every widget pointer this layer stores is watched through the widget's `destroyed` signal or owned through the widget tree.
  - The redirect target is cleared before its window is destroyed.
  - The projector and the transients' user data are user code. They may throw or remove widgets, and the layer stays consistent (Review Focus 2).
- **Builds and verification** (3b to 3e rules):
  - Each verification step first confirms that `cmake --build <dir>` exited 0. A failed build leaves ctest running stale binaries, which pass falsely.
  - Use `--no-tests=error`.
  - Send sanitizer and GPU output to a log. Check `echo $?` and `grep -c "runtime error"`, and for TSan `grep -c "WARNING: ThreadSanitizer"`.
  - Local jobs: `cmake -DJOB=<default|shaders|nocode|tsan|libcxx|lavapipe|android> -P tools/ci/run.cmake`. For gcc-15, add `-DCC=gcc-15 -DCXX=g++-15 -DBUILD_DIR=build-ci-gcc15`.
  - The `lavapipe` job runs here with `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json` (RADV).
  - Report a step that was not run as **not run**.
  - Never build into an existing `build-*` directory a job does not own. The `default` job owns `build-ci-default`. Iterate with `cmake --build build-ci-default`, then `build-ci-default/tests/widgetbox_core_tests -sf="*<file>.cpp"`.

## Review Focus

1. **Projections at the edges of reason.**
   - Cases:
     - a target exactly at the camera (distance 0);
     - a target directly behind it;
     - a projector returning NaN or ±1e30 coordinates, or `nullopt`;
     - a target that crosses from in front to behind in one frame;
     - a window resized between `reproject()` calls.
   - Expected:
     - no NaN ever reaches a transform or opacity;
     - NaN and `nullopt` hide the anchor (Edge mode too);
     - behind always reads as off-screen, so a behind target is never drawn mid-screen;
     - huge values clamp to the edge;
     - a resize re-places every anchor from its cached projection at the next layout, without calling the projector.
   - Tests (Tasks 2 and 3):
     - "a NaN or nullopt projection hides the anchor in both modes";
     - "a behind-camera target is never on screen and clamps to the bottom edge";
     - "a resize re-places anchors from the cached projection without projecting".
2. **User code inside `reproject()`.**
   - Cases: the projector throws, removes the anchored widget, removes the layer, or adds an anchor.
   - Expected:
     - an exception propagates, and anchors not yet projected keep their previous placement;
     - a removed widget's slot is never touched again;
     - an added anchor is placed at the next `reproject()`;
     - ASan stays clean.
   - Tests (Task 2):
     - "a projector that removes its anchor or the layer is safe";
     - "a throwing projector leaves the rest placed as before".
3. **Transient overload and odd time.**
   - Cases:
     - 1000 spawns into a 256 pool in one frame;
     - a spawn with a NaN position;
     - an unknown kind id;
     - a 10-second dt spike;
     - `timeScale` 0;
     - the layer hidden while entries live, then shown.
   - Expected:
     - overflow replaces the oldest, with no allocation;
     - NaN and an unknown kind are dropped (`spawn*` returns false);
     - a dt spike expires entries rather than flinging them;
     - time scale 0 freezes them;
     - a hidden layer neither ticks nor paints, and resumes where it was.
   - Tests (Task 4):
     - "overflow replaces the oldest and allocates nothing";
     - "bad spawns are dropped";
     - "a dt spike expires instead of overshooting".
4. **A world screen losing its ray, its focus or itself.**
   - Cases:
     - the ray leaves mid-press (a drag off the screen);
     - the ray misses while hovering;
     - the screen is destroyed while it holds the input redirect;
     - the screen is destroyed from a handler inside it;
     - two screens each call `enterFocus()`;
     - back is pressed with a popup open inside the screen.
   - Expected:
     - a press always gets its release, at the last position;
     - a hover miss sends one `Leave`;
     - destroying the screen clears the redirect, so input returns to the window the host addresses;
     - the last `enterFocus()` wins, and the other screen's `hasFocus()` is false;
     - back closes the popup first and leaves only on the next back.
   - Tests (Task 7):
     - "a press keeps its release when the ray leaves";
     - "destroying a focused screen returns input to its source";
     - "back closes an open popup before leaving".
5. **Minimap and compass with degenerate settings.**
   - Cases:
     - range 0 or NaN;
     - a NaN heading;
     - no map texture;
     - a marker exactly at the centre;
     - a field of view of 360;
     - a heading crossing 359° to 1°;
     - a 1×1 widget.
   - Expected:
     - invalid values are ignored, keeping the last good value;
     - with no map only the background and markers draw;
     - a centre marker sits under the player arrow;
     - labels scroll continuously across north with no jump;
     - a 360 field of view shows each label once;
     - nothing divides by zero.
   - Tests:
     - Task 5: "invalid range and heading keep the last good value";
     - Task 6: "labels move continuously across north".

---

## Decisions

### Shared types and the polygon primitive (Task 1)

- **`struct Vec3 { float x = 0, y = 0, z = 0; friend bool operator==(const Vec3&, const Vec3&) = default; };`** in `include/widgetbox/geometry.hpp`, next to `Vec2`.
- **Projection** (`include/widgetbox/world_anchor.hpp`, the spec's "host callback from a 3D position to a screen position plus a visible / behind camera flag"):
  - `struct Projection { Vec2 viewport{}; bool behind = false; float distance = 0; };`
    - `viewport` is the point as a fraction of the WidgetBox window: (0, 0) top-left, (1, 1) bottom-right, possibly outside that range.
    - The documented recipe is `x = clip.x / |clip.w| * 0.5 + 0.5`, `y = 0.5 - clip.y / |clip.w| * 0.5`, `behind = clip.w <= 0`. Dividing by |w| keeps left as left for behind points.
    - `distance` is in the host's world units and is used only by fade, scale and `maxDistance`.
  - `using WorldProjector = std::function<std::optional<Projection>(Vec3)>;`. `nullopt` means "cannot project": the anchor hides.
  - Fractions, not pixels: the host needs no knowledge of dpi or `userScale`, and the same convention is used for `WorldScreen` ray hits (Task 7).
- **`void Painter::imagePolygon(TextureId tex, std::span<const Vec2> points, std::span<const Vec2> uvs, Color tint = {255, 255, 255, 255});`**
  - The polygon is convex, in layout units under the current transform, in either winding.
  - Mismatched sizes, fewer than 3 points or more than 256 points draw nothing, as do a non-finite point and `TextureId` Invalid.
  - It is drawn as a fan, in `TextureRGBA` mode with linear filtering, with the same 1-pixel antialiasing fringe as `fillPolygon`. Fringe vertices take their edge vertex's uv and alpha 0.
  - It reuses the painter's scratch, so it does not allocate in steady state.
- **`std::uint64_t detail::measureCalls()`** (`src/core/widget.cpp`, declared in `src/core/animation_detail.hpp` with the other test hooks; `test_support.hpp` forwards it):
  - It is a process-wide relaxed counter of `measure()` calls made by `measureCached` misses.
  - Every "repaints only" and "never relayouts" test in this plan reads it before and after, and expects no change.
- **`detail::clipConvex(std::span<const Vec2> subject, std::span<const Vec2> clip, std::vector<Vec2>& out)`** (`src/core/convex.{hpp,cpp}`):
  - Sutherland-Hodgman clipping of a convex polygon by a convex polygon. It writes into `out`, keeping capacity.
  - An empty result means no overlap. The minimap uses it (Task 5).

- **`Canvas& Canvas::setSafeArea(bool on);`** and **`bool safeArea() const;`** (default false). The spec asks for "anchoring to screen corners and edges inside the safe area":
  - With it on, the Canvas places its children by anchors and offsets against its bounds intersected with `window()->safeRect()`, mapped into its frame, instead of its whole bounds.
  - This is what a HUD needs when the app turns `respectSafeArea` off so the 3D scene fills the screen, while corner widgets keep clear of notches and TV overscan.
  - A safe-inset change already bumps the layout epoch (3e), so the Canvas follows it.

### World anchors (Task 2)

- **API** (`include/widgetbox/world_anchor.hpp`):
  - `enum class Offscreen : std::uint8_t { Hide, Edge };`
  - The anchor settings:

    ```cpp
    struct WorldAnchor {
        Vec3 position{};
        Vec2 pivot{0.5f, 1.0f};   // the point of the widget placed on the target, as fractions
        Vec2 offset{};            // layout units, added after the pivot
        Offscreen offscreen = Offscreen::Hide;
        float fadeNear = inf, fadeFar = inf;    // opacity 1 at <= near, 0 at >= far
        float scaleNear = inf, scaleFar = inf;  // scale 1 at <= near, minScale at >= far
        float minScale = 1;
        float maxDistance = inf;                // beyond it the anchor hides
    };
    ```

    Here `inf` is `std::numeric_limits<float>::infinity()`. A pair whose near is not below far, or that is not finite, is off.
  - `class WorldAnchorLayer : public Widget` has these members:
    - setup:
      - `WorldAnchorLayer();` (not hit-test visible, like Canvas);
      - `WorldAnchorLayer& setProjector(WorldProjector p);`
    - adding and updating anchors:
      - `template <class T, class... A> T& addAnchored(const WorldAnchor& a, A&&... args);`
      - `bool setAnchor(const Widget& w, const WorldAnchor& a);`
      - `bool setAnchorPosition(const Widget& w, Vec3 p);` (the hot path: no allocation)
      - `const WorldAnchor* anchorOf(const Widget& w) const;`
      - `std::size_t anchorCount() const;`

      The setters return false, and `anchorOf` returns null, for a widget not added through `addAnchored`.
    - `void reproject();`
    - edge-indicator setup and queries (Task 3):
      - `WorldAnchorLayer& setEdgeInset(float units);` (default 24);
      - `bool onScreen(const Widget& w) const;`, `bool atEdge(const Widget& w) const;`
      - `float edgeAngle(const Widget& w) const;` (degrees, 0 = right, clockwise; NaN when not at the edge)
    - the overrides: `measure` (the available size, so it fills like a stretched child), `arrange`, `typeName` "WorldAnchorLayer", `styleParts` {"arrow"}, and `paintContent` (arrows, Task 3).
- **Slots.**
  - `addAnchored` creates a `detail::AnchorSlot` (a plain Widget declared in the header's `detail` namespace) as a child of the layer, then the user's widget inside it.
  - The slot stores the anchor, the last `Projection` and its placement state. Lookups go through `w.parent()`, with no map.
  - When the user's widget is removed or destroyed, the slot's `childDetached` removes the slot, deferred, as `ScreenStack` does (3e R5).
  - The layer arranges each slot at (0, 0) with its measured size (`measureCached`), so layout runs only when a widget's own size changes.
- **`reproject()`:**
  - It first copies the slot pointers into a scratch vector, keeping capacity. Each slot is watched for destruction, so user code that removes one is safe.
  - For each live, visible slot it calls the projector, caches the result, and places the slot.
  - If the projector throws, the remaining slots keep their previous placement and the exception propagates.
  - With no projector, everything hides.
  - The host calls it once per frame after moving its camera or targets. Nothing calls it on a timer, so a paused game (time scale 0) still tracks, and an idle editor costs nothing.
- **Placement** (also run from `arrange()` from the cached projections, never calling the projector):
  1. Hide if there is no projection, any field is NaN, `distance > maxDistance`, or (in Hide mode) the point is behind or outside the layer's bounds.
  2. Otherwise the target point is `viewport * window.layoutSize()`, mapped into the layer's frame with `mapFromWindow`.
  3. The slot's `RenderTransform` is `translate = target + offset - pivot * size`, `scale = s` (both axes), `origin = pivot`.
  4. Its opacity is the fade value.
  5. "Hide" means `setVisible(false, Transition::Immediate)`. It is restored, Immediate, when placed again.
- **Counted bound:**
  - Moving, fading and scaling anchors calls no `measure()` anywhere.
  - Hiding or showing an anchor calls none outside the layer: ancestors re-arrange from cache. Test it with `CountingLeaf` siblings.

### Edge indicators (Task 3)

- **When:** an `Offscreen::Edge` anchor whose point is behind, or outside the clamp rect.
- **The clamp rect** is the layer's bounds intersected with `window.safeRect()` (mapped into the layer frame), inset by `edgeInset`.
- **The direction** is `d = target - centre(clampRect)`.
  - When behind: `d = {d.x, |d.y| + clampRect.h}`, so it points down (turn around), keeping the side.
  - If |d| < 1e-4, `d = {0, 1}`.
- **The edge point** is `centre + d * t`, where `t = min(halfW / |d.x|, halfH / |d.y|)` (an axis with zero d is skipped).
- **The widget** is placed with its centre at the edge point, ignoring pivot and offset at the edge, then shifted to lie fully inside the clamp rect.
- **The arrow** is part "arrow", drawn by the layer's `paintContent` at `centre + d * t'`.
  - `t'` puts the arrow on the boundary of `clampRect` inflated by `edgeInset / 2`.
  - It is rotated to `edgeAngle = atan2(d.y, d.x)` in degrees.
  - Its size is the part's `minSize`, else 12×12 units.
  - The default look is a filled triangle pointing along +x, in the part's background (built-in `$primary`). A part skin (3d) replaces it, rotated with it.
  - Arrows draw under the slots, since `paintContent` runs before the children.
- **Distance fade and scale** also apply at the edge.
- **Query state:** `onScreen` means placed and not at the edge; `atEdge` means placed at the edge.

### Transient elements (Task 4)

- **API** (`include/widgetbox/transients.hpp`):
  - A kind:

    ```cpp
    struct TransientKind {
        float seconds = 0.9f;
        Vec2 velocity{0, -48};      // layout units per second
        Vec2 gravity{0, 0};         // units per second squared
        float spread = 0;           // a random extra x velocity in [-spread, spread]
        float popScale = 1.5f, popSeconds = 0.12f;  // scale eases from popScale to 1 (OutCubic)
        float fadeFrom = 0.6f;      // fraction of the life where opacity starts falling to 0
        Color color{0, 0, 0, 0};    // alpha 0: the layer's style().foreground
        float fontScale = 1;
        bool plusSign = false;      // spawnNumber: '+' before positive values
    };
    ```
  - `enum class TransientKindId : std::uint16_t {};`. Id 0 is the default kind, which always exists.
  - `class TransientLayer : public Widget` has these members:
    - constants: `static constexpr std::size_t kDefaultCapacity = 256, kMaxText = 23;`
    - kinds:
      - `TransientKindId addKind(const TransientKind& k);`
      - `bool setKind(TransientKindId id, const TransientKind& k);`
    - setup:
      - `TransientLayer& setCapacity(std::size_t n);` allocates once and is clamped to [1, 4096]. Shrinking keeps the newest.
      - `TransientLayer& setProjector(WorldProjector p);`
      - `TransientLayer& setSeed(std::uint32_t s);`
    - spawning (`pos` is in the layer's frame):
      - `bool spawnNumber(Vec2 pos, std::int64_t value, TransientKindId k = {});`
      - `bool spawnText(Vec2 pos, std::string_view text, TransientKindId k = {});`
      - `bool spawnIcon(Vec2 pos, TextureId tex, Rect uv, Size size, TransientKindId k = {});`
      - the same three with `Vec3 world` in place of `Vec2 pos`. These follow their world point through the projector, with their motion added in layout units.
    - `void reproject();`
    - queries: `std::size_t liveCount() const;`, `std::size_t capacity() const;`, `void clear();`
    - the overrides: `typeName` "TransientLayer", `role` `Role::Generic`, `tick`, `paintContent`, and `measure` (the available size).
- **Spawn rules.**
  - A spawn fails (returns false) for:
    - a non-finite position;
    - an unknown kind;
    - an Invalid texture;
    - a non-positive or non-finite size;
    - (world) no projector, or a projection that is `nullopt`, NaN or behind.
  - At capacity, the oldest live entry is replaced.
  - Text is copied into an inline buffer of `kMaxText` bytes, truncated at a UTF-8 boundary.
  - Numbers are formatted into an inline buffer: '-', or '+' with `plusSign`, then the digits.
  - The random spread comes from a xorshift32 seeded by `setSeed` (default 0x9E3779B9), so tests are deterministic.
- **Motion.** At age `a` (animation seconds; the layer ticks only while `liveCount() > 0`):
  - `offset = velocity * a + 0.5 * gravity * a²`;
  - scale is `lerp(popScale, 1, OutCubic(min(a / popSeconds, 1)))`;
  - opacity is 1 until `fadeFrom * seconds`, then falls linearly to 0 at `seconds`;
  - the entry expires at `a >= seconds`.
  - A dt larger than `seconds` expires instead of extrapolating.
  - The entry is drawn centred on `origin + offset`. A world entry's origin is its last projected point; one that becomes behind or `nullopt` on `reproject()` is skipped while it stays so, and keeps ageing.
- **Paint** (inside the content box, clipped to the layer bounds):
  - a number: one cached `GlyphRun` per character (`TextCache::shape`), as in `Counter::paintContent`;
  - text: one cached run for the whole string;
  - an icon: `Painter::image`.
  - Each is drawn under `pushTransform` (the scale about its centre) and `pushOpacity`.
  - The font is the layer's style family at `fontSize * fontScale`.
  - Live entries are drawn oldest first, so new ones are on top.
- **Counted bound:** spawning, ticking and expiring call no `measure()` and allocate nothing once every glyph used has been shaped.

### Minimap (Task 5)

- **API** (`include/widgetbox/minimap.hpp`, which also holds the Compass):
  - `enum class MarkerId : std::uint32_t {};` (shared with `Compass`; ids start at 1 and are never reused within one widget).
  - `enum class MinimapShape : std::uint8_t { Circle, Rect };`
  - A marker:

    ```cpp
    struct MinimapMarker {
        Vec2 world{};
        TextureId icon = TextureId::Invalid;  // Invalid: a dot in part "marker"'s background, tinted
        Rect uv{0, 0, 1, 1};
        Size size{8, 8};
        Color tint{255, 255, 255, 255};
        bool clampToEdge = true;
        float heading = NAN;  // degrees: the icon rotates to it (with the map); NaN: upright
    };
    ```
  - `class Minimap : public Widget` has these members:
    - the map and view:
      - `Minimap& setMap(TextureId tex, Rect worldBounds);` (uv 0..1 spans `worldBounds`; Invalid means no map);
      - `Minimap& setView(Vec2 centre, float headingDegrees);`
      - `Minimap& setRange(float worldRadius);` (default 100: world units from the centre to the nearest content edge);
      - `Minimap& setRotateWithHeading(bool on);` (default true);
      - `Minimap& setShape(MinimapShape s);` (default Circle);
    - markers:
      - `MarkerId addMarker(const MinimapMarker& m);`
      - `bool setMarker(MarkerId id, const MinimapMarker& m);`
      - `bool moveMarker(MarkerId id, Vec2 world);`
      - `bool removeMarker(MarkerId id);`
      - `void clearMarkers();`
      - `std::size_t markerCount() const;`
    - `Vec2 worldToLocal(Vec2 world) const;` maps a world point to the widget's frame (for tests and host hit tests);
    - the overrides: `measure` ({160, 160} plus the padding), `typeName` "Minimap", `role` `Role::Image`, `styleParts` {"player", "marker"}.
- **The world plane:**
  - World x is right on the map image, and world y is down on the image (south). Heading 0 is north (−y), clockwise.
  - With `rotateWithHeading`, the map turns so the heading points up and the player arrow points up. Without it, north stays up and the arrow turns.
- **Invalid values:** a range that is NaN or ≤ 0 is ignored, and so is a NaN heading or centre. The last good value stays.
- **Paint** (the widget's own background and border come first, as for every widget):
  1. The shape polygon in the content box. A circle uses `clamp(ceil(2π · r_px / 6), 24, 128)` segments, where `r_px` is the radius times `p.scale()`. A rect uses the content box.
  2. If there is a map, the map's world rect is transformed to the widget frame (a convex quad), clipped against the shape with `detail::clipConvex`, and drawn with `imagePolygon`. Each uv is the inverse mapping of its vertex.
  3. Markers are drawn in insertion order.
     - A marker outside the shape either clamps to the shape boundary, inset by half its size (Circle: radial; Rect: as Task 3's edge point), or is skipped.
     - Icons are drawn with `Painter::image`, rotated under `pushTransform` when they have a heading.
  4. The player is drawn at the centre: part "player", its skin or by default a triangle 12×14 units in its background (built-in `$primary`).
  - The scratch vectors are members, keeping capacity.
- **A widget view as the map** (spec: "a masked, rotating texture or widget view"): render a `Window`, such as a `WorldScreen` (Task 7), into a host texture, register it as an external texture, and pass its id to `setMap`. The minimap itself only draws textures. This is a documented recipe, not new API.

### Compass (Task 6)

- **API** (`minimap.hpp`):
  - A marker:

    ```cpp
    struct CompassMarker {
        float bearing = 0;  // degrees clockwise from north
        TextureId icon = TextureId::Invalid;
        Rect uv{0, 0, 1, 1};
        Size size{10, 10};
        Color tint{255, 255, 255, 255};
        bool clampToEdge = true;
    };
    ```
  - `class Compass : public Widget` has these members:
    - setters:
      - `Compass& setHeading(float degrees);` (NaN is ignored; wrapped into [0, 360));
      - `float heading() const;`
      - `Compass& setFieldOfView(float degrees);` (clamped to [10, 360], default 180; NaN is ignored);
      - `Compass& setTickStep(float degrees);` (clamped to [1, 90], default 15);
      - `Compass& setLabels(std::array<std::string, 8> labels);` (default N, NE, E, SE, S, SW, W, NW);
    - markers: `addMarker`, `setMarker`, `setMarkerBearing(MarkerId, float)`, `removeMarker`, `clearMarkers` and `markerCount`, with the minimap's id rules;
    - `static float bearing(Vec2 from, Vec2 to);` (degrees clockwise from north (−y), in [0, 360); 0 when the points are equal);
    - the overrides: `measure` ({240, 28} plus the padding), `typeName` "Compass", `role` `Role::Generic`, `styleParts` {"tick", "label", "marker", "centre"}.
- **Paint:**
  - Everything is clipped to the content box.
  - A bearing b is drawn at `x = centreX + wrap180(b - heading) / fov * width`, where `wrap180` maps to (−180, 180].
  - Ticks:
    - one at every multiple of the tick step within the field of view, in part "tick"'s foreground;
    - 1 unit wide, at 40 % of the height;
    - 70 % at multiples of 45°.
  - At multiples of 45° the label is drawn centred above the tick. Each label is a cached `GlyphRun`, with part "label"'s font and foreground.
  - Markers outside the field of view clamp to the nearest end with `clampToEdge`, and are otherwise skipped. A marker without an icon is a 6-unit dot in its tint.
  - Part "centre" is a 2-unit line at the centre, in its foreground.
  - With a 360° field of view, the bearing exactly opposite the heading is drawn once, at the right edge.

### World screens (Task 7)

- **`std::uint64_t Window::contentHash() const;`**
  - It returns the 64-bit FNV-1a of the window's last painted `DrawList`: every vertex (position, uv, colour), index and command field, and each layer's `contentHash`.
  - It is computed on first call after each paint (cached against `paintCount()`), and is 0 before the first paint.
  - It reuses painter.cpp's `Fnv` (moved to `src/core/fnv.hpp`).
  - External textures and time-driven effects (3c) need care, as documented: an external image's contents are not in the hash, and a time-driven effect changes it every frame.
- **`void Context::redirectInput(Window* w);`** and **`Window* inputRedirect() const;`**
  - While a window is set, every `KeyEvent`, `TextInputEvent`, `TextEditingEvent`, `GamepadEvent` and `GamepadAxisEvent` routed for any window is routed to that window instead, including the gamepad state's synthesised events and repeats.
  - Pointer, scroll and OS-drop events are unchanged.
  - Null clears it. It is cleared in `destroyWindowNow` before the window's teardown.
  - The input family logic still runs.
  - The platform's text-input activation (IME, soft keyboard) is not redirected. That is a follow-up.
- **`WorldScreen`** (`include/widgetbox/world_screen.hpp`):
  - The description:

    ```cpp
    struct WorldScreenDesc {
        Size size{512, 320};      // logical units
        float pixelsPerUnit = 2;  // the window's dpiScale: texture pixels per logical unit
        bool clearBackground = true;
        std::string title{};
    };
    ```
  - `class WorldScreen` (not a widget; non-copyable, non-movable) has these members:
    - construction and access:
      - `explicit WorldScreen(Context& ctx, WorldScreenDesc d = {});` creates a non-detached window with `clearBackground`;
      - `~WorldScreen();` (`ctx.destroyWindow`, deferred while dispatching; the redirect is cleared first);
      - `Window& window();`
      - `Widget& content();` (a `detail::WorldScreenRoot` filling the window's root: add the screen's widgets here);
      - `Size pixelSize() const;` (the texture size to render into: `round(size * pixelsPerUnit)`);
    - ray input (`uv` is in the same convention as `Projection::viewport`, over the screen):
      - `void pointerMove(std::optional<Vec2> uv, std::uint64_t pointerId = 0, PointerType type = PointerType::Mouse);`
      - `void pointerButton(bool down, int button = 0, std::uint64_t pointerId = 0, PointerType type = PointerType::Mouse);`
      - `void scroll(Vec2 delta);`
      - `void cancelPointers();`
    - focus:
      - `void enterFocus();`
      - `void leaveFocus();`
      - `bool hasFocus() const;`
      - `WorldScreen& setBackLeaves(bool on);` (default true);
      - `Signal<> backRequested;`
      - `Signal<> left;`
    - change detection:
      - `bool needsRender() const;` (`contentHash()` differs from the last `markRendered()`, or there was never one);
      - `void markRendered();`
- **Pointers** (each queues through `ctx.queueEvent(window.id(), …)` at `uv * window.size()`, the platform's logical units):
  - A move with a uv sends `Move` and remembers the position per pointer, up to 4 pointers (a fixed array, no allocation).
  - A move with `nullopt`:
    - while a button is down on that pointer, nothing is sent; the press keeps its capture;
    - otherwise one `Leave` is sent, and the position is forgotten.
  - While a button is held, a uv outside [0, 1] is passed through, so drags work.
  - A button down with no known position is ignored.
  - A button up always goes, at the last position, if its down was sent.
  - `cancelPointers()` sends a `Cancel` for every held button and a `Leave` for every hovering pointer.
  - `scroll` goes at pointer 0's last position, or is ignored when there is none.
- **Focus:**
  - `enterFocus()` calls `redirectInput(&window())`, `window().setFocusVisible(true)` and `content().enterFocus()`.
  - `leaveFocus()` clears the redirect if it is this window, then calls `window().clearFocus()`. The focus groups' memory keeps the last widget for the next entry.
  - `hasFocus()` is `ctx.inputRedirect() == &window()`.
  - `left` fires on every leave, including `leaveFocus()`, a back leave, and the redirect being taken by another screen (observed at that screen's `enterFocus()` through a Context signal, `Signal<Window*> inputRedirectChanged`).
- **Back** (`detail::WorldScreenRoot::handleEvent`, bubbled, while `hasFocus()`):
  - Back inputs are a gamepad B down without repeat, Escape (no modifiers, not a repeat) and `Key::Back`.
  - The root emits `backRequested`, then, with `backLeaves`, calls `leaveFocus()`. It consumes the event.
  - Popups inside take back first (existing routing).
  - Without focus, back is not consumed.
- **Host order** (documented, and used by the GPU tests):
  1. `ctx.update(dt)`.
  2. `ctx.prepareFrame()`, which paints, or `paintWindow`.
  3. For each screen with `needsRender()`: target it (SDL3 `setTarget(window.id(), RenderTarget{tex, …})` or Vulkan `renderToImage`), then `markRendered()`.
  4. `ctx.render()`.

### GPU, parity and crispness (Task 8)

- **`tests/common/hud_window.hpp`** builds `buildHudWindow(Context&, float scale)`: a 320×200 window at that dpi scale, cleared to the theme background. Inside a `Canvas`:
  - a Minimap (Circle, 96×96) with a checkerboard map (a 64×64 RGBA texture of 8-pixel cells) at heading 30, and 3 markers, one clamped;
  - a Compass (240×28) at heading 350, with 2 markers;
  - a `WorldAnchorLayer` with a fixed projector, holding 2 on-screen Labels and 1 Edge anchor at the right edge;
  - a `TransientLayer` with 3 numbers and 1 text, at fixed ages (spawned, then the context updated by exact dts so no pop is mid-ease).
- **Parity:** the scene renders through the SDL3 GPU suite (`tests/sdl3/gpu/test_gpu_hud.cpp`) and the Vulkan parity suite (`tests/vulkan/gpu/test_vk_hud_parity.cpp`, with a scene added to `parity_scenes.hpp`) at scales 1, 1.5, 2 and 3. Every channel of every pixel is within 1 (3b's method; the NVIDIA two-device skip still applies).
- **The world screen on the GPU:**
  - A `WorldScreen` (200×120, `pixelsPerUnit` 2) holding a red `Panel` and a `Button` is rendered into a host texture: SDL3 through `setTarget`, Vulkan through `renderToImage`.
  - The texture is registered as an external texture and drawn by the main window with `Painter::image`.
  - The main window's pixel at the panel's spot reads red within 1.
  - `needsRender()` is false on a second frame with no change and true after a hover.
- **The crispness case:** at scale 2, a Minimap with the map rotated 0 is compared against `Painter::image` of the same texture region, clipped to the same rect shape (`MinimapShape::Rect`). Interior pixels (2 px inside the edge) must be equal within 1. This proves `imagePolygon` samples 1:1.

### Reference HUD and budget (Task 9)

- **`tests/common/reference_hud.hpp`** builds `ReferenceHud buildReferenceHud(Context&)`, the spec §8 reference: a 1280×720 window holding
  - 2 `ValueBar`s, one changed every 10 frames;
  - a `Counter` counting every 30 frames;
  - a Minimap with 12 markers, 4 of them moving each frame;
  - a Compass with 6 markers, with the heading turning 1° per frame;
  - a `WorldAnchorLayer` with 20 anchors (14 Label name plates and 6 small `ValueBar`s), 4 of them Edge, with a projector of a camera orbiting 1° per frame;
  - a `TransientLayer` (capacity 128) spawning 2 numbers per frame at dt 1/60 with `seconds` 0.9, which keeps about 100 live;
  - a `TouchControls` with a stick and two buttons (family Touch).

  `void ReferenceHud::step(float dt)` advances all of that (the host's work), then calls `reproject()` on both layers.
- **Tests:**
  - `tests/alloc/test_alloc_world_hud.cpp`: "the reference HUD allocates nothing per frame". Each frame is `step`, `update`, `prepareFrame` on the `RecordingRenderer`, then `render`. The 3a convention applies: 30 warm-up frames, then 120 measured frames.
  - `tests/core/test_reference_hud.cpp`: "the reference HUD never relayouts in steady state". Over 120 frames after warm-up, no `CountingLeaf` placed beside the HUD's widgets measures, and the window's layout pass does not re-measure any HUD widget. Task 1's `detail::measureCalls()` hook proves 0.
- **The bench** (`tests/bench/hud_bench.cpp`, target `widgetbox_hud_bench`, built with the tests, not a ctest):
  - It runs the reference HUD for 600 frames, after 60 warm-up frames, on the `RecordingRenderer`.
  - It prints `hud-bench frames=600 mean_us=<n> p99_us=<n> max_us=<n>`, the CPU time of `step` + `update` + `prepareFrame` + `render` per frame.
  - The `default` job (`tools/ci/run.cmake`) runs it after the tests and echoes the line. It never fails on time, because bounds in tests are counted.
  - Task 9 records the local number and the CI number (from the next CI run's log) in the notes against the 1 ms budget.
- **Mobile:**
  - `tests/mobile/smoke_app.cpp` gains a WorldAnchorLayer with one anchor at viewport (0.5, 0.5), a TransientLayer with one spawned number, and a Minimap with a solid green map.
  - After layout it logs `WB_SMOKE hud ok anchor=<x>,<y> transients=1` (the anchor's placed centre, in layout units). A pixel probe at the minimap's centre must be green within 2 and logs `WB_SMOKE minimap ok`.
  - `run_desktop_smoke.cmake` and `tools/mobile/android_smoke.sh` require both lines.
  - iOS builds them in CI (the iOS job), and they are not run there.

### Theme, example and docs (Task 10)

- **Built-in rules** (`src/core/themes_builtin.cpp`, mirrored in `examples/theme_switcher/themes/widgets.wbtheme` as 3e did):
  - `Minimap`: background `$surface`, border `$border` 1, padding 4, radius 999, so it is round in Circle shape; `Minimap::player` background `$primary`; `Minimap::marker` background `$warning`.
  - `Compass`: background `$surface` at 80 % alpha, padding `4 8`; `Compass::tick` foreground `$muted`; `Compass::label` foreground `$foreground`, font size 11; `Compass::centre` foreground `$primary`; `Compass::marker` background `$warning`.
  - `WorldAnchorLayer::arrow`: background `$primary`, min-size 12.
  - `TransientLayer`: foreground `$foreground`, font size 16.
  - These are added in the task that adds each widget. Task 10 only checks the example-theme mirror and the `test_theme_file_examples` counts.
- **Example** (`examples/hud_demo`): the demo gains a "World" tab.
  - A top-down "world" Canvas draws 6 targets moving on circles, under a simple perspective projector of a camera orbiting the centre, written in the example: about 40 lines of math, no engine.
  - A `WorldAnchorLayer` names the targets, with 2 Edge anchors.
  - Space spawns damage numbers on a random target.
  - A Minimap uses a generated 128×128 texture with a grid, and a Compass is shown.
  - A `WorldScreen` "terminal" with two Buttons is drawn as a texture in a panel. Clicks on that panel are forwarded as uv, which demonstrates ray input with the host's own hit test.
  - The smoke mode also logs `hud-world-ready` after checking `anchorCount() == 6` and `liveCount() > 0` after one spawn.
- **Docs:**
  - a new `docs/guides/hud.md`, covering:
    - the projection recipe;
    - anchors, pivot, fade and scale;
    - edge indicators and the behind rule;
    - transients and capacity;
    - minimap and compass conventions;
    - the widget-view-as-map recipe;
    - world screens: host order, ray input, focus and back, `needsRender`, and external-texture caveats;
    - performance (the budget, the bench, what allocates);
  - `README.md`: the HUD section and the release note (`Window::contentHash`, `Context::redirectInput`);
  - the notes file, "From Layer 3f": the Done list, the rulings in force, the §8 disposition with the bench numbers, and follow-ups (IME for world screens; circular masks for live widget subtrees without a texture; occlusion of anchors by scene depth, which is the host's job through `nullopt`).

## File Structure

```
include/widgetbox/geometry.hpp            (Vec3)
include/widgetbox/painter.hpp             (imagePolygon)
include/widgetbox/layout.hpp              (Canvas::setSafeArea)
include/widgetbox/world_anchor.hpp        (new: Projection, WorldProjector, WorldAnchor, WorldAnchorLayer)
include/widgetbox/transients.hpp          (new: TransientKind, TransientLayer)
include/widgetbox/minimap.hpp             (new: MarkerId, Minimap, Compass)
include/widgetbox/world_screen.hpp        (new: WorldScreenDesc, WorldScreen)
include/widgetbox/hud.hpp                 (includes the three new HUD headers)
include/widgetbox/widgetbox.hpp           (umbrella: world_screen.hpp)
include/widgetbox/context.hpp             (contentHash, redirectInput, inputRedirect, inputRedirectChanged)
src/core/fnv.hpp                          (new: Fnv moved from painter.cpp)
src/core/convex.hpp, convex.cpp           (new: clipConvex)
src/core/painter.cpp                      (imagePolygon)
src/core/world_anchor.cpp                 (new)
src/core/transients.cpp                   (new)
src/core/minimap.cpp, compass.cpp         (new)
src/core/world_screen.cpp                 (new)
src/core/context.cpp, input.cpp           (contentHash, redirect)
src/core/widget.cpp                       (detail::measureCalls)
src/core/themes_builtin.cpp               (rules)
CMakeLists.txt                            (core sources)
tests/core/test_painter_polygon.cpp, test_world_anchor.cpp, test_edge_indicator.cpp,
  test_transients.cpp, test_minimap.cpp, test_compass.cpp, test_world_screen.cpp,
  test_reference_hud.cpp (new)
tests/alloc/test_alloc_transients.cpp, test_alloc_world_hud.cpp (new)
tests/common/hud_window.hpp, reference_hud.hpp (new)
tests/sdl3/gpu/test_gpu_hud.cpp, test_gpu_world_screen.cpp (new)
tests/vulkan/gpu/test_vk_hud_parity.cpp, test_vk_world_screen.cpp (new); parity_scenes.hpp
tests/bench/hud_bench.cpp (new); tests/CMakeLists.txt
tests/mobile/smoke_app.cpp, run_desktop_smoke.cmake; tools/mobile/android_smoke.sh
tools/ci/run.cmake                        (runs the bench in the default job)
examples/hud_demo/main.cpp, hud.wbtheme; examples/theme_switcher/themes/widgets.wbtheme
docs/guides/hud.md (new); README.md; docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

## Tasks

### Task 1: Vec3, projection types, `imagePolygon` and convex clipping

**Files:**
- Modify: `include/widgetbox/geometry.hpp`, `include/widgetbox/painter.hpp`, `src/core/painter.cpp`, `src/core/widget.cpp` and `src/core/animation_detail.hpp` (`detail::measureCalls`), `tests/core/test_support.hpp` (forwards it), `include/widgetbox/layout.hpp` and `src/core/layout.cpp` (`Canvas::setSafeArea`), `CMakeLists.txt`
- Create: `include/widgetbox/world_anchor.hpp` (only `Projection` and `WorldProjector` for now), `src/core/fnv.hpp`, `src/core/convex.hpp`, `src/core/convex.cpp`
- Test: `tests/core/test_painter_polygon.cpp`

**Interfaces:**
- Produces: `Vec3`; `Projection`; `WorldProjector`; `Painter::imagePolygon(TextureId, std::span<const Vec2>, std::span<const Vec2>, Color)`; `detail::clipConvex(std::span<const Vec2>, std::span<const Vec2>, std::vector<Vec2>&)`; `detail::Fnv` in `src/core/fnv.hpp` (painter.cpp uses it from there, with identical hashes); `detail::measureCalls()`; `Canvas& Canvas::setSafeArea(bool)` and `bool Canvas::safeArea() const`.

- [ ] **Step 1: Write the failing tests** in `test_painter_polygon.cpp`:
  - "imagePolygon of a square draws its texture with uvs at the corners": a 10×10 square at (5, 5) with uvs (0, 0) to (1, 1) at scale 1. The command uses the texture in `TextureRGBA`. The interior vertices have the uvs given. The fringe vertices have alpha 0.
  - "imagePolygon rejects bad input": mismatched spans, 2 points, 257 points, a NaN point and `TextureId::Invalid` each add 0 vertices.
  - "clipConvex of overlapping squares is their intersection": (0, 0, 10, 10) clipped by (5, 5, 10, 10) gives the 4 corners of (5, 5, 5, 5), in order and up to rotation. Disjoint squares give empty. A square inside gives the square.
  - "clipConvex keeps capacity": the second call with the same sizes does not allocate (`alloc_counter.hpp`'s scope counter is not linked in core tests; check `out.capacity()` is unchanged instead).
  - "measureCalls counts measure misses only": a `CountingLeaf` measured twice with the same available size adds 1, and a new size adds 1 more.
  - "a safe-area canvas anchors inside the safe rect": a 400×300 window with `respectSafeArea` false and safe insets (40, 0, 0, 30) holds a `Canvas` with `setSafeArea(true)` filling it. A child anchored to the bottom-right corner (anchors 1, 1, 1, 1; offsets −50, −20, 0, 0) is arranged at (350, 250, 50, 20). Without `setSafeArea` it is at (350, 280, 50, 20).
  - "layer content hashes are unchanged by the Fnv move": an existing layered scene's `DrawLayer::contentHash` equals a constant recorded before the move. Record it in Step 2.
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build-ci-default` fails to compile: no `imagePolygon`, no `convex.hpp`. Before moving `Fnv`, record the constant for the hash test from the current build.
- [ ] **Step 3: Implement** as in Decisions "Shared types".
  - The fringe follows `fillPolygon`'s 1-pixel rule. Use the painter scratch for the expanded points.
  - Add `src/core/convex.cpp` to the core source list.
- [ ] **Step 4: Run them to verify they pass.** Run `cmake --build build-ci-default` (exit 0), then `build-ci-default/tests/widgetbox_core_tests -sf="*test_painter_polygon.cpp"`, then the whole core suite.
- [ ] **Step 5: Commit** `feat(paint): Vec3, projection types, imagePolygon, convex clipping, safe-area canvas`.

### Task 2: World-anchored widgets

**Files:**
- Modify: `include/widgetbox/world_anchor.hpp`, `include/widgetbox/hud.hpp`, `src/core/themes_builtin.cpp` (WorldAnchorLayer rules), `CMakeLists.txt`
- Create: `src/core/world_anchor.cpp`
- Test: `tests/core/test_world_anchor.cpp`

**Interfaces:**
- Consumes: Task 1's `Projection`, `WorldProjector`, `Vec3`.
- Produces: `Offscreen`, `WorldAnchor`, `WorldAnchorLayer` (every member of Decisions "World anchors"; `setEdgeInset`, `atEdge` and `edgeAngle` are declared here and implemented in Task 3; until then Edge behaves as Hide).

- [ ] **Step 1: Write the failing tests.** The fixture is a 400×300 window with a `WorldAnchorLayer` filling it, and a projector that returns `{{p.x / 400, p.y / 300}, p.z < 0, |p.z|}`, so world x and y are layout units and z is the distance (negative means behind).
  - "an anchor sits with its pivot on the projected point": a 40×20 `CountingLeaf` at (100, 80, 5) with the default pivot has drawn bounds of (80, 60, 40, 20), read from `windowTransform()`.
  - "moving anchors repaints without relayout": 60 calls of `setAnchorPosition` plus `reproject()` with changing positions cause 0 `measure()` calls on the anchored leaves and on two `CountingLeaf` siblings of the layer. Each frame requests a redraw.
  - "Hide mode hides off-screen and behind targets": x = 500 is not visible, and z = −1 is not visible. Moving back to (100, 80, 5) makes it visible again, with the same bounds as before.
  - "showing and hiding re-arranges only the layer": toggling a target off-screen and back 10 times measures neither sibling.
  - "distance fade and scale": with fade (10, 20) and scale (10, 20, 0.5), distance 15 gives opacity 0.5 and scale 0.75 about the pivot (the pivot point stays on the target). Distance ≥ 20 gives opacity 0, still visible. `maxDistance` 30 at 31 hides it.
  - "a NaN or nullopt projection hides the anchor in both modes" (Review Focus 1), and "a resize re-places anchors from the cached projection without projecting". For the second, a counting projector sees 0 calls across a window resize, and the anchor moves with the new size.
  - "a projector that removes its anchor or the layer is safe" and "a throwing projector leaves the rest placed as before" (Review Focus 2). Use 3 anchors; the projector acts on the second.
  - "removing the anchored widget removes its slot": `anchorCount()` drops, and `setAnchorPosition` on the destroyed widget's former pointer is not called (use a still-alive non-anchored widget and expect false).
  - "the user's own transform and opacity are kept": an anchored widget with its own `setOpacity(0.5)` and a translate keeps them, and its drawn alpha is the product.
- [ ] **Step 2: Run them to verify they fail** (compile errors).
- [ ] **Step 3: Implement** Decisions "World anchors" in `src/core/world_anchor.cpp`.
- [ ] **Step 4: Run them to verify they pass.** Build (exit 0), then `-sf="*test_world_anchor.cpp"`, the whole core suite, and ASan through the `default` job's sanitizer build with the log grepped for `runtime error` (0).
- [ ] **Step 5: Commit** `feat(hud): world-anchored widgets placed by the host's projection`.

### Task 3: Edge indicators

**Files:**
- Modify: `src/core/world_anchor.cpp`, `src/core/themes_builtin.cpp` (the `::arrow` rule)
- Test: `tests/core/test_edge_indicator.cpp`

**Interfaces:**
- Consumes: Task 2's layer.
- Produces: `setEdgeInset`, `onScreen`, `atEdge` and `edgeAngle` behaving as Decisions "Edge indicators"; part "arrow" painting.

- [ ] **Step 1: Write the failing tests** (Task 2's fixture; anchors in `Offscreen::Edge`, inset 24, a 20×20 leaf):
  - "an off-screen target clamps to the edge on the ray from the centre": a target at (800, 150) puts the leaf's centre at (376 − 10, 150), shifted inside, so its right edge is at 376. `edgeAngle` is 0 and `atEdge` is true.
  - "a corner target clamps to the corner region": (800, 600) gives an angle within 0.01 of `atan2(450, 600)` in degrees. The leaf lies fully inside the clamp rect.
  - "a behind-camera target is never on screen and clamps to the bottom edge" (Review Focus 1): a target at (150, 150, −5) (behind, at the centre) has `atEdge`, an angle of 90 (down), and the leaf on the bottom band.
  - "the clamp rect respects the safe area": safe insets of 40 on the left move the left clamp to 64.
  - "the arrow is drawn rotated at the inflated boundary": for the (800, 150) case, the arrow's triangle vertices, read from the recorded `DrawList`, have their centroid at x = 388 within 0.5, and point along +x.
  - "a part skin replaces the arrow": a skinned arrow part emits an image command rotated by the angle.
  - "coming back on screen leaves the edge": the target returns to (100, 80), so `onScreen` is true, `atEdge` is false, `edgeAngle` is NaN, and no arrow is drawn.
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** Decisions "Edge indicators".
- [ ] **Step 4: Run them to verify they pass.** Build (exit 0), `-sf="*test_edge_indicator.cpp,*test_world_anchor.cpp"`, the whole core suite.
- [ ] **Step 5: Commit** `feat(hud): edge indicators for off-screen and behind-camera targets`.

### Task 4: Pooled transient elements

**Files:**
- Modify: `include/widgetbox/hud.hpp`, `src/core/themes_builtin.cpp` (the TransientLayer rule), `CMakeLists.txt`
- Create: `include/widgetbox/transients.hpp`, `src/core/transients.cpp`
- Test: `tests/core/test_transients.cpp`, `tests/alloc/test_alloc_transients.cpp`

**Interfaces:**
- Consumes: `WorldProjector` (Task 1); `TextCache` as `Counter` uses it.
- Produces: `TransientKind`, `TransientKindId`, `TransientLayer` (every member of Decisions "Transient elements").

- [ ] **Step 1: Write the failing tests** (a 400×300 layer; default kind unless said; dt 0.1 steps):
  - "a number rises, pops and fades on schedule": after `spawnNumber({100, 100}, -42)`:
    - at age 0.3 the drawn centre is (100, 100 − 14.4) within 0.01;
    - at age 0.06 the scale is `lerp(1.5, 1, OutCubic(0.5))`;
    - at age 0.72 the opacity is `1 − (0.72 − 0.54) / 0.36`;
    - at 0.9 `liveCount()` is 0, and the layer stops ticking (`isTicking()` false).
  - "numbers draw one cached run per character with the sign": −42 draws 3 glyph runs. `plusSign` on a kind makes +7 draw 2.
  - "text is truncated at a UTF-8 boundary": a 30-byte string with a 2-byte character across byte 23 keeps 22 bytes.
  - "gravity and spread follow the seed": two layers with the same seed and a kind of spread 20 and gravity (0, 100) draw identical positions. A different seed changes the x.
  - "overflow replaces the oldest and allocates nothing" (Review Focus 3): capacity 4, then 1000 spawns, leaves `liveCount()` 4, all from the last 4 spawns. This is also an alloc-suite case.
  - "bad spawns are dropped": a NaN position, kind id 9, an Invalid icon, size (0, 5) and a world spawn without a projector all return false.
  - "a dt spike expires instead of overshooting": a dt of 10 leaves 0 live and draws nothing that frame.
  - "time scale 0 freezes transients", and "a hidden layer pauses and resumes".
  - "world transients follow their point": with Task 2's fixture projector, a world spawn at (50, 50, 5), then a `setProjector` shift of +20 in x and `reproject()`, draws at x = 70 plus the motion. Behind skips the draw while it ages.
  - "spawning and ticking never relayout": a `CountingLeaf` sibling and the layer itself measure 0 times over 60 frames of spawns.
  - Alloc suite: "transients spawning and expiring allocate nothing per frame". Two spawns per frame at capacity 128, numbers only, after the 3a warm-up of 30 frames that covers every digit and the sign; 120 measured frames; 0.
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** Decisions "Transient elements". The entries are a ring over a `std::vector<Entry>` sized by `setCapacity`.
- [ ] **Step 4: Run them to verify they pass.** Build (exit 0), `-sf="*test_transients.cpp"`, the core suite, then `build-ci-default/tests/widgetbox_alloc_tests`.
- [ ] **Step 5: Commit** `feat(hud): pooled damage numbers and pop-ups`.

### Task 5: Minimap

**Files:**
- Modify: `include/widgetbox/hud.hpp`, `src/core/themes_builtin.cpp` (Minimap rules), `CMakeLists.txt`
- Create: `include/widgetbox/minimap.hpp`, `src/core/minimap.cpp`
- Test: `tests/core/test_minimap.cpp`

**Interfaces:**
- Consumes: `imagePolygon` and `detail::clipConvex` (Task 1); the 3d part-skin helpers (`detail::paintSkinOr`, `detail::PartEffects` in `src/core/skin_paint.hpp`).
- Produces: `MarkerId`, `MinimapShape`, `MinimapMarker`, `Minimap` (Decisions "Minimap").

- [ ] **Step 1: Write the failing tests.** The fixture is a 100×100 Minimap with padding 0, map texture id T over world (0, 0, 1000, 1000), view centre (500, 500), range 100, so the radius is 50 units.
  - "worldToLocal follows heading and rotation":
    - heading 0: (500, 450) is at (50, 0);
    - heading 90 with rotate on: (600, 500), east, is at (50, 0), up;
    - rotate off: east is at (100, 50).
  - "the map polygon is the circle clipped to the map": every `imagePolygon` vertex lies within 50.5 of the centre, and its uv inverse-maps to its world point within 1e-3.
  - "near the map edge the polygon is clipped": with the centre at (20, 500), no vertex's uv x is < 0.
  - "markers clamp to the edge or are skipped": a marker at (500, 300) with `clampToEdge` is drawn at radius 50 − 4 toward up. With `clampToEdge` false it is not drawn.
  - "a centre marker sits under the player arrow": the marker is drawn before the player triangle, at (50, 50).
  - "invalid range and heading keep the last good value" (Review Focus 5): ranges 0 and NaN, and a NaN heading, are ignored.
  - "no map draws background and markers only": with `setMap(TextureId::Invalid, …)` there is no `imagePolygon` command.
  - "Rect shape clips to the content box".
  - "moving markers repaints only": 60 `moveMarker` calls cause 0 `measure()` calls.
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** Decisions "Minimap".
- [ ] **Step 4: Run them to verify they pass.** Build (exit 0), `-sf="*test_minimap.cpp"`, the core suite.
- [ ] **Step 5: Commit** `feat(hud): a masked rotating minimap with markers`.

### Task 6: Compass

**Files:**
- Modify: `include/widgetbox/minimap.hpp`, `src/core/themes_builtin.cpp` (Compass rules), `CMakeLists.txt`
- Create: `src/core/compass.cpp`
- Test: `tests/core/test_compass.cpp`

**Interfaces:**
- Consumes: `MarkerId` (Task 5).
- Produces: `CompassMarker`, `Compass` (Decisions "Compass").

- [ ] **Step 1: Write the failing tests** (a 240×28 compass, padding 0, field of view 180, step 15):
  - "bearing maps to x": at heading 0, N is drawn at x = 120 and E at 240. At heading 90, E is at 120.
  - "labels move continuously across north" (Review Focus 5): stepping the heading from 355 to 5 by 1° moves N's x by exactly 240 / 180 per step, with no jump.
  - "ticks at the step with longer majors": at heading 0, 13 ticks are drawn (−90..90 by 15), and those at multiples of 45 are taller.
  - "markers clamp to the ends or are skipped": a marker at bearing 120 at heading 0 is drawn at x = 240 − 5. With `clampToEdge` false it is not drawn.
  - "a 360 field of view draws each label once".
  - "bearing() is clockwise from north": (0, 0) to (0, −1) is 0, to (1, 0) is 90, and to (0, 1) is 180. Equal points give 0.
  - "invalid values are ignored": a NaN heading, and field-of-view clamping.
  - "turning repaints only": 360 heading changes cause 0 `measure()` calls.
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** Decisions "Compass".
- [ ] **Step 4: Run them to verify they pass.** Build (exit 0), `-sf="*test_compass.cpp"`, the core suite.
- [ ] **Step 5: Commit** `feat(hud): a compass strip with labels and markers`.

### Task 7: World screens: content hash, input redirect and `WorldScreen`

**Files:**
- Modify: `include/widgetbox/context.hpp`, `src/core/context.cpp`, `src/core/input.cpp`, `src/core/painter.cpp` (uses `fnv.hpp`), `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`
- Create: `include/widgetbox/world_screen.hpp`, `src/core/world_screen.cpp`
- Test: `tests/core/test_world_screen.cpp`

**Interfaces:**
- Consumes: Task 1's `detail::Fnv`.
- Produces: `Window::contentHash()`, `Context::redirectInput(Window*)`, `Context::inputRedirect()`, `Context::inputRedirectChanged` (`Signal<Window*>`), `WorldScreenDesc`, `WorldScreen` (Decisions "World screens").

- [ ] **Step 1: Write the failing tests** (a main window and a `WorldScreen` of 200×100 with a `Button` "OK" at (20, 20, 80, 30) and a `TextField` in `content()`):
  - "contentHash changes only when the drawing does": hash after paint is h1; repainting the same gives h1; a hover changes it; 0 before the first paint.
  - "needsRender until markRendered": true at first, false after `markRendered()` with no change, true after the button's hover.
  - "ray input clicks at uv": `pointerMove({0.3, 0.35})` (that is (60, 35)) then `pointerButton(true)` and `pointerButton(false)` click "OK" once.
  - "a press keeps its release when the ray leaves" (Review Focus 4): press on "OK", `pointerMove(nullopt)`, release; the button gets Up and no Leave in between, and a later `pointerMove(nullopt)` sends one Leave.
  - "a drag passes uv outside the screen while held".
  - "up to 4 pointers are tracked, a fifth is ignored".
  - "enterFocus redirects keys and gamepad": after `enterFocus()`, a `GamepadEvent` A queued for the main window activates the focused "OK". Text typed through `TextInputEvent` for the main window lands in the TextField once it is focused. The main window's focused widget gets nothing.
  - "gamepad repeats follow the redirect": a held D-pad on the main window repeats into the screen.
  - "back leaves focus": B emits `backRequested` and `left`, and `hasFocus()` becomes false. A second B goes to the main window. With `setBackLeaves(false)` only `backRequested` fires.
  - "back closes an open popup before leaving" (Review Focus 4).
  - "the last enterFocus wins": two screens; the first gets `left` when the second enters.
  - "destroying a focused screen returns input to its source": destroying it, including from a handler inside it (deferred), leaves `inputRedirect()` null before its teardown, and the next A reaches the main window.
  - "pointer input allocates nothing": an alloc-suite case in `tests/alloc/test_alloc_world_hud.cpp` (shared with Task 9), with 120 frames of moves and clicks.
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** Decisions "World screens".
  - The redirect is applied where `routeEvents` resolves an event's window.
  - The gamepad state's target window comes from the same resolution.
- [ ] **Step 4: Run them to verify they pass.** Build (exit 0), `-sf="*test_world_screen.cpp"`, the core suite, the alloc suite, then the `tsan` job (the redirect touches routing).
- [ ] **Step 5: Commit** `feat(world): world screens with ray input, focus redirect and change detection`.

### Task 8: GPU, parity and crispness

**Files:**
- Create: `tests/common/hud_window.hpp`, `tests/sdl3/gpu/test_gpu_hud.cpp`, `tests/sdl3/gpu/test_gpu_world_screen.cpp`, `tests/vulkan/gpu/test_vk_hud_parity.cpp`, `tests/vulkan/gpu/test_vk_world_screen.cpp`
- Modify: `tests/vulkan/gpu/parity_scenes.hpp`

**Interfaces:**
- Consumes: Tasks 1–7. The existing GPU support (`gpu_support.hpp`, `vk_support.hpp`, `parity_context.hpp`) and 3e's `game_input_window.hpp` pattern.
- Produces: `buildHudWindow(Context&, float scale)`, used by Task 10's docs screenshots, if any.

- [ ] **Step 1: Write the cases** (Decisions "GPU, parity and crispness"):
  - "the HUD window matches across renderers at 1, 1.5, 2 and 3";
  - "a world screen renders into a host texture and draws in the main window", in the SDL3 and Vulkan variants;
  - "an unchanged world screen needs no render";
  - "the minimap samples its map 1:1 at scale 2".
- [ ] **Step 2: Run them.** These cases need no implementation unless they find a defect. A failure is a defect in Tasks 1–7: fix it there, with a core test reproducing it first. Run `cmake -DJOB=default -P tools/ci/run.cmake` (the SDL3 GPU suite runs on the local GPU) and `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json cmake -DJOB=lavapipe -P tools/ci/run.cmake`, with logs grepped for `runtime error` and validation errors (0).
- [ ] **Step 3: Commit** `test(hud): renderer parity, crispness and world screens on both renderers`.

### Task 9: Reference HUD, budget and mobile probes

**Files:**
- Create: `tests/common/reference_hud.hpp`, `tests/core/test_reference_hud.cpp`, `tests/alloc/test_alloc_world_hud.cpp` (or extend it if Task 7 created it), `tests/bench/hud_bench.cpp`
- Modify: `src/core/widget.cpp` (`detail::measureCalls`), `tests/core/test_support.hpp` (the hook), `tests/CMakeLists.txt` (the bench target), `tools/ci/run.cmake` (run the bench in `default`), `tests/mobile/smoke_app.cpp`, `tests/mobile/run_desktop_smoke.cmake`, `tools/mobile/android_smoke.sh`

**Interfaces:**
- Consumes: everything above, plus 3a's `ValueBar` and `Counter` and 3e's `TouchControls`.
- Produces: `ReferenceHud`, `buildReferenceHud(Context&)`, `ReferenceHud::step(float)`; `detail::measureCalls()`; `widgetbox_hud_bench`.

- [ ] **Step 1: Write the failing tests:**
  - "the reference HUD allocates nothing per frame" (alloc suite);
  - "the reference HUD never relayouts in steady state" (core);
  - the mobile probe lines, required by `run_desktop_smoke.cmake`, which fails without them.
- [ ] **Step 2: Run them to verify they fail** (compile errors, then a missing smoke line).
- [ ] **Step 3: Implement** `reference_hud.hpp`, the hook, the bench and the smoke additions (Decisions "Reference HUD and budget").
- [ ] **Step 4: Run them to verify they pass.**
  - Run the `default` job (rc 0, 0 `runtime error`, and the `hud-bench` line printed; record the numbers).
  - Run `tsan`, `nocode`, and the gcc-15 job.
  - Run the Android job: `cmake -DJOB=android -P tools/ci/run.cmake`, which must log `WB_SMOKE hud ok` and `WB_SMOKE minimap ok`.
  - If the bench's mean exceeds 1000 µs locally, stop and report **DONE_WITH_CONCERNS** with a profile (`perf record` on the bench). Never weaken the reference HUD.
- [ ] **Step 5: Commit** `test(hud): the reference HUD budget, a bench, and mobile probes`.

### Task 10: Example, theme mirror and docs

**Files:**
- Modify: `examples/hud_demo/main.cpp`, `examples/hud_demo/hud.wbtheme`, `examples/theme_switcher/themes/widgets.wbtheme`, `tests/core/test_theme_file_examples.cpp` (counts), `README.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`
- Create: `docs/guides/hud.md`

**Interfaces:**
- Consumes: everything above.

- [ ] **Step 1: Extend the example** (Decisions "Theme, example and docs"). The smoke test `example_hud_demo_smoke` must log `hud-world-ready`: add it to the test's `PASS_REGULAR_EXPRESSION` alongside `hud-ready`.
- [ ] **Step 2: Mirror the rules** into `widgets.wbtheme`, and update `test_theme_file_examples.cpp`'s counts.
- [ ] **Step 3: Write the docs.** In the notes, the bench numbers go under the §8 disposition: local, and CI "pending the next CI run" until the controller fills it in.
- [ ] **Step 4: Verify.** Run the `default` job (rc 0, 0 `runtime error`, `example_hud_demo_smoke` passing), then `shaders` and `libcxx`.
- [ ] **Step 5: Commit** `docs(hud): HUD and world UI guide, the world demo, theme mirror`.
