# WidgetBox Layer 1a — Core Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build the GPU-free core of WidgetBox: the retained widget tree with lambda callbacks, layout, input routing, focus/navigation, theming with transitions, draw-data generation, and the backend interfaces (multi-window and lifecycle-aware). Everything is verified headlessly.

**Architecture:** A `wb::Context` owns windows, the theme, a font provider and a thread-safe post queue. Each `wb::Window` owns a root `wb::Widget` tree. `Context::update(dt)` drains input and posted work, runs callbacks, advances transitions and lays out dirty trees. `Context::render()` paints each window into a `DrawList` of anti-aliased triangles in physical pixels, and hands the per-window outputs to a `RendererBackend`. The core contains no graphics or OS code.

**Tech Stack:** C++26 mode (common subset only), CMake ≥ 3.30, doctest 2.4.12 (MIT) via FetchContent, Ninja.

**Spec:** `docs/superpowers/specs/2026-10-21-widgetbox-design.md` (this plan covers part of §7 Layer 1. Sibling plans 1b Text, 1c SDL3 backend + run modes, 1d Mobile, and 1e Widget set + theme files follow.)

## Global Constraints

- C++26 mode (`cxx_std_26`), using only features that GCC, Clang, MSVC, Apple Clang and Android NDK Clang all support. No static reflection, no contracts, no `std::execution`, no `std::inplace_vector`. `std::move_only_function` is not allowed (libc++ gaps); use `std::function`.
- CMake target `widgetbox_core`, with alias `widgetbox::core`. Options: `WIDGETBOX_BUILD_TESTS` (default ON when top-level), `WIDGETBOX_BUILD_EXAMPLES` (default ON when top-level), `WIDGETBOX_BACKEND_SDL3` (declared here, used in 1c).
- The core has no dependencies in this plan. Tests depend on doctest only.
- MIT license. Namespace `wb`. Public headers go in `include/widgetbox/`, sources in `src/core/`, tests in `tests/core/`.
- Warnings-clean with `-Wall -Wextra -Wpedantic -Werror` (GCC/Clang) and `/W4 /WX /permissive-` (MSVC).
- All layout values are layout units (see the units block in `include/widgetbox/context.hpp`). Painter output is in physical pixels = layout × `window.dpiScale() * context.userScale()`.
- The UI tree is single-threaded. `Context::post` is the only thread-safe entry point.

## Review Focus

1. **A callback that removes its own widget, or an ancestor, during dispatch** → no crash or use-after-free. Removal takes effect after dispatch. (Task 4, Task 8)
2. **Containers given less space than their children's minimums, or zero/negative sizes** → no negative sizes and no NaN. Children clamp to ≥ 0. (Task 5)
3. **A window changes DPI mid-run** (dragged to another monitor) → re-layout, and the next render's vertices use the new scale. (Task 10)
4. **The hovered, captured or focused widget is removed, hidden or disabled** → the state is cleared, no events reach it, and focus moves to nothing. (Task 8, Task 9)
5. **`post()` from many threads at once, and from inside a posted callback** → every job runs exactly once, with no deadlock. Jobs posted during a drain run on the *next* update. (Task 4)

---

## File Structure

```
CMakeLists.txt                     root project, options, warnings, subdirs
cmake/WidgetBoxWarnings.cmake      wb_set_warnings(target)
LICENSE  README.md  .gitignore
.github/workflows/ci.yml           Linux GCC+Clang, Windows MSVC, macOS AppleClang
include/widgetbox/
  geometry.hpp     Vec2, Size, Rect, Insets
  color.hpp        Color
  signal.hpp       Signal<Args...>, Connection, ScopedConnection
  draw.hpp         TextureId, Effect, Vertex, DrawCmd, DrawList
  painter.hpp      Painter
  event.hpp        PointerEvent, KeyEvent, TextInputEvent, GamepadEvent, ScrollEvent, Event
  widget.hpp       Widget, LayoutParams, Role, WidgetState
  layout.hpp       Row, Column, Grid, Canvas, Anchors
  theme.hpp        ThemeTokens, Style, StylePatch, Selector, Theme, themes::dark/light
  font.hpp         FontProvider, GlyphRun, MonoTestFont
  widgets.hpp      Panel, Label, Button
  backend.hpp      WindowId, WindowDesc, TextureDesc, PlatformBackend, RendererBackend, FrameOutput
  context.hpp      Context, Window
  widgetbox.hpp    umbrella include
src/core/  one .cpp per header above (where needed)
tests/core/ test_<area>.cpp, plus test_main.cpp, plus test_support.hpp (RecordingRenderer, FakePlatform)
```

---

### Task 1: Project scaffolding, geometry and color

**Files:**
- Create: `CMakeLists.txt`, `cmake/WidgetBoxWarnings.cmake`, `LICENSE` (MIT, "Copyright (c) 2026 Lee Morton"), `README.md` (name, one-paragraph intent from spec §1, build commands, compiler minimums: GCC 15, Clang 20, MSVC 19.44, Apple Clang 17, NDK r28), `.gitignore` (`build*/`, `.cache/`), `.github/workflows/ci.yml`
- Create: `include/widgetbox/geometry.hpp`, `include/widgetbox/color.hpp`, `src/core/color.cpp`
- Test: `tests/core/test_main.cpp`, `tests/core/test_geometry.cpp`, `tests/CMakeLists.txt`

**Interfaces:**
- Produces:
  - `struct Vec2 { float x{}, y{}; }` with `+ - *(float)` and `==`
  - `struct Size { float w{}, h{}; }`
  - `struct Insets { float left{}, top{}, right{}, bottom{}; static Insets all(float); }`
  - `struct Rect { float x{}, y{}, w{}, h{}; bool contains(Vec2) const; Rect inset(Insets) const; Rect intersect(Rect) const; Vec2 center() const; bool empty() const; }`. `contains` is half-open: `[x, x+w)`. `inset` and `intersect` clamp w/h to ≥ 0.
  - `struct Color { std::uint8_t r{}, g{}, b{}, a{255}; static constexpr Color fromHex(std::uint32_t rrggbbaa); std::uint32_t packABGR() const; Color withAlpha(float) const; friend Color lerp(Color, Color, float t); }`

- [ ] **Step 1: Init repo and write the build skeleton**

Run `git init` in `/home/lee/Projects/WidgetBox`. Root `CMakeLists.txt`: `cmake_minimum_required(VERSION 3.30)`, `project(WidgetBox VERSION 0.1.0 LANGUAGES CXX)`, the three options from Global Constraints, `add_library(widgetbox_core ...)` + alias, `target_compile_features(widgetbox_core PUBLIC cxx_std_26)`, `wb_set_warnings(widgetbox_core)`. Tests fetch doctest `v2.4.12` with FetchContent, build one `widgetbox_core_tests` executable from `tests/core/*.cpp`, and register it with `doctest_discover_tests`. CI: a matrix of `ubuntu-latest` {gcc-15, clang-20}, `windows-latest` {MSVC}, `macos-latest` {AppleClang}, each running configure, build and ctest.

- [ ] **Step 2: Write the failing tests**

```cpp
TEST_CASE("Rect contains is half-open") {
    wb::Rect r{10, 10, 20, 20};
    CHECK(r.contains({10, 10}));
    CHECK_FALSE(r.contains({30, 30}));
}
TEST_CASE("Rect inset never goes negative") {
    auto r = wb::Rect{0, 0, 10, 10}.inset(wb::Insets::all(8));
    CHECK(r.w == 0); CHECK(r.h == 0);
}
TEST_CASE("Rect intersect of disjoint rects is empty") {
    CHECK(wb::Rect{0,0,5,5}.intersect({10,10,5,5}).empty());
}
TEST_CASE("Color fromHex and lerp") {
    auto c = wb::Color::fromHex(0x336699FF);
    CHECK(c.r == 0x33); CHECK(c.g == 0x66); CHECK(c.b == 0x99); CHECK(c.a == 0xFF);
    auto m = lerp(wb::Color{0,0,0,0}, wb::Color{200,100,50,255}, 0.5f);
    CHECK(m.r == 100); CHECK(m.g == 50); CHECK(m.b == 25); CHECK(m.a == 128);
}
```

- [ ] **Step 3: Run and verify it fails**

Run: `cmake -S . -B build -G Ninja && cmake --build build`
Expected: compile errors, because `geometry.hpp` and `color.hpp` don't exist yet.

- [ ] **Step 4: Implement the types above.** `lerp` rounds to nearest (`std::lround`).

- [ ] **Step 5: Run the tests**

Run: `cmake --build build && ctest --test-dir build --output-on-failure`
Expected: all pass, with no warnings from either compiler. Also run with `-DCMAKE_CXX_COMPILER=clang++` in `build-clang`.

- [ ] **Step 6: Commit** — `git add -A && git commit -m "build: scaffold WidgetBox core with geometry and color"`

---

### Task 2: Signals and connections

**Files:**
- Create: `include/widgetbox/signal.hpp`
- Test: `tests/core/test_signal.cpp`

**Interfaces:**
- Produces:
  - `template<class... Args> class Signal { Connection connect(std::function<void(Args...)>); void emit(Args... args); std::size_t size() const; void clear(); }`
  - `class Connection { void disconnect(); bool connected() const; }`: copyable, non-owning.
  - `class ScopedConnection`: move-only. Disconnects on destruction. Constructible from `Connection`.
- Slots are stored in a `shared_ptr`-held control block, so a `Connection` that outlives its `Signal` is safe (`disconnect` becomes a no-op).

- [ ] **Step 1: Write the failing tests**

```cpp
TEST_CASE("emit calls slots in connect order with args") {
    wb::Signal<int> s; std::vector<int> got;
    s.connect([&](int v){ got.push_back(v); });
    s.connect([&](int v){ got.push_back(v * 10); });
    s.emit(3);
    CHECK(got == std::vector{3, 30});
}
TEST_CASE("slot disconnecting itself and a later slot during emit") {
    wb::Signal<> s; int a = 0, b = 0; wb::Connection ca, cb;
    ca = s.connect([&]{ ++a; ca.disconnect(); cb.disconnect(); });
    cb = s.connect([&]{ ++b; });
    s.emit(); s.emit();
    CHECK(a == 1); CHECK(b == 0);
}
TEST_CASE("slot connected during emit is not called until next emit") {
    wb::Signal<> s; int late = 0;
    s.connect([&]{ s.connect([&]{ ++late; }); });
    s.emit(); CHECK(late == 0);
    s.emit(); CHECK(late == 1);
}
TEST_CASE("ScopedConnection disconnects on scope exit") {
    wb::Signal<> s; int n = 0;
    { wb::ScopedConnection c = s.connect([&]{ ++n; }); s.emit(); }
    s.emit();
    CHECK(n == 1);
}
TEST_CASE("Connection outliving its Signal is harmless") {
    wb::Connection c;
    { wb::Signal<> s; c = s.connect([]{}); }
    CHECK_FALSE(c.connected());
    c.disconnect();
}
```

- [ ] **Step 2: Run and verify it fails.** `cmake --build build` fails because `signal.hpp` is missing.
- [ ] **Step 3: Implement.** `emit` snapshots the slot count before iterating, skips disconnected entries, and compacts disconnected entries after the outermost emit (track emit depth so re-entrant emits are safe).
- [ ] **Step 4: Run tests.** `ctest --test-dir build --output-on-failure -R signal` → PASS
- [ ] **Step 5: Commit** — `feat(core): add Signal with safe re-entrant disconnect`

---

### Task 3: Draw data and Painter

**Files:**
- Create: `include/widgetbox/draw.hpp`, `include/widgetbox/painter.hpp`, `src/core/painter.cpp`
- Test: `tests/core/test_painter.cpp`

**Interfaces:**
- Produces:
  - `enum class TextureId : std::uint32_t { Invalid = 0 };`
  - `enum class Effect : std::uint8_t { Solid, Textured, SdfText, Shadow };`
  - `struct Vertex { Vec2 pos; Vec2 uv; std::uint32_t color; }` (`color` = `Color::packABGR()`)
  - `struct DrawCmd { TextureId texture; Effect effect; Rect clip; std::uint32_t indexOffset, indexCount; Vec2 shadowParams{}; }` (`shadowParams` = {radius, blur} in px for `Effect::Shadow`)
  - `struct DrawList { std::vector<Vertex> vertices; std::vector<std::uint32_t> indices; std::vector<DrawCmd> commands; void clear(); }`
  - `class Painter { explicit Painter(DrawList&, float scale, Rect viewportLogical); void fillRect(Rect, Color); void fillRoundedRect(Rect, float radius, Color); void strokeRoundedRect(Rect, float radius, float width, Color); void shadow(Rect, float radius, float blur, Vec2 offset, Color); void image(TextureId, Rect dst, Rect uv, Color tint = {255,255,255,255}); void nineSlice(TextureId, Rect dst, Insets slicePx, Size textureSize, Color tint = {255,255,255,255}); void glyphs(TextureId atlas, std::span<const Rect> dst, std::span<const Rect> uv, Color, Effect = Effect::Textured); void pushClip(Rect); void popClip(); float scale() const; }`
  - All `Rect` inputs are layout units (see the context.hpp units block). Painter multiplies by `scale`.
- A new `DrawCmd` starts only when the texture, effect or clip changes. Consecutive draws with the same state merge.

- [ ] **Step 1: Write the failing tests**

```cpp
TEST_CASE("fillRect emits one quad scaled to pixels") {
    wb::DrawList dl; wb::Painter p(dl, 2.0f, {0,0,100,100});
    p.fillRect({5, 5, 10, 10}, {255,0,0,255});
    REQUIRE(dl.commands.size() == 1);
    CHECK(dl.indices.size() == 6);
    auto [minX, maxX] = std::ranges::minmax(dl.vertices | std::views::transform([](auto& v){ return v.pos.x; }));
    CHECK(minX == doctest::Approx(10)); CHECK(maxX == doctest::Approx(30));
}
TEST_CASE("fillRoundedRect has an anti-aliased fringe") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.fillRoundedRect({10,10,40,20}, 6, {255,255,255,255});
    bool hasTransparent = std::ranges::any_of(dl.vertices, [](auto& v){ return (v.color >> 24) == 0; });
    CHECK(hasTransparent);          // outer fringe ring with alpha 0
    CHECK(dl.vertices.size() > 8);  // corners tessellated
}
TEST_CASE("radius is clamped to half the smaller side") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.fillRoundedRect({0,0,10,4}, 50, {255,255,255,255});
    for (auto& v : dl.vertices) { CHECK(v.pos.y >= -1.0f); CHECK(v.pos.y <= 5.0f); }
}
TEST_CASE("clip changes split commands and clips intersect") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.fillRect({0,0,10,10}, {});
    p.pushClip({0,0,50,50}); p.pushClip({25,25,50,50});
    p.fillRect({0,0,10,10}, {});
    p.popClip(); p.popClip();
    p.fillRect({0,0,10,10}, {});
    REQUIRE(dl.commands.size() == 3);
    CHECK(dl.commands[1].clip.x == 25); CHECK(dl.commands[1].clip.w == 25);
    CHECK(dl.commands[2].clip.w == 100);
}
TEST_CASE("same-state draws merge into one command") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,100,100});
    p.fillRect({0,0,1,1}, {}); p.fillRect({2,2,1,1}, {});
    CHECK(dl.commands.size() == 1); CHECK(dl.commands[0].indexCount == 12);
}
TEST_CASE("nineSlice emits 9 quads with corner uvs from slice insets") {
    wb::DrawList dl; wb::Painter p(dl, 1.0f, {0,0,200,200});
    p.nineSlice(wb::TextureId{7}, {0,0,100,50}, wb::Insets::all(8), {32,32});
    CHECK(dl.indices.size() == 9 * 6);
    CHECK(dl.commands[0].texture == wb::TextureId{7});
    CHECK(std::ranges::any_of(dl.vertices, [](auto& v){ return v.uv.x == doctest::Approx(0.25f); }));
}
TEST_CASE("shadow uses Shadow effect with pixel params") {
    wb::DrawList dl; wb::Painter p(dl, 2.0f, {0,0,100,100});
    p.shadow({10,10,20,20}, 4, 8, {0,2}, {0,0,0,128});
    CHECK(dl.commands[0].effect == wb::Effect::Shadow);
    CHECK(dl.commands[0].shadowParams.x == doctest::Approx(8));   // radius * scale
    CHECK(dl.commands[0].shadowParams.y == doctest::Approx(16));  // blur * scale
}
```

- [ ] **Step 2: Run and verify it fails** (`painter.hpp` is missing).
- [ ] **Step 3: Implement.**
  - **Anti-aliasing:** each filled shape gets an inner solid polygon inset by 0.5 px and an outer fringe 0.5 px outside, with alpha 0. The fringe is a triangle strip between them (the ImGui technique).
  - **Corners:** segment count is `clamp(ceil(radiusPx / 2), 2, 16)` per corner.
  - **Shadow:** expand the quad by `blur` on every side. The backend's Shadow shader evaluates an analytic blurred rounded rect from `shadowParams`.
- [ ] **Step 4: Run tests.** `ctest --test-dir build -R painter` → PASS
- [ ] **Step 5: Commit** — `feat(core): add DrawList and anti-aliased Painter`

---

### Task 4: Widget tree, Context, Window, post queue

**Files:**
- Create: `include/widgetbox/widget.hpp`, `src/core/widget.cpp`, `include/widgetbox/context.hpp`, `src/core/context.cpp`
- Test: `tests/core/test_tree.cpp`, `tests/core/test_post.cpp`, `tests/core/test_support.hpp` (create it here with `namespace wb::test { void setState(Widget&, std::uint8_t); }`, which reaches a private setter via `friend struct TestAccess`. Task 10 adds the fakes.)

**Interfaces:**
- Consumes: Signal (Task 2), geometry (Task 1)
- Produces:
  - `enum class Role { Generic, Panel, Label, Button, Window };`
  - `enum WidgetState : std::uint8_t { Normal=0, Hovered=1, Pressed=2, Focused=4, Disabled=8, Checked=16 };` (bit flags)
  - `class Widget`:
    - `template<class T, class... A> T& add(A&&...)`
    - `void remove()` (deferred while dispatching, immediate otherwise)
    - `Widget* parent() const`
    - `std::span<const std::unique_ptr<Widget>> children() const`
    - `Window* window() const`, `Context* context() const`
    - `Rect bounds() const` (layout units, window-relative)
    - `void setVisible(bool)`, `bool visible() const`
    - `void setEnabled(bool)`, `bool enabled() const` (effective: false if any ancestor is disabled)
    - `void setTag(std::string)`, `const std::string& tag() const`
    - `virtual std::string_view typeName() const` (e.g. "Panel")
    - `virtual Role role() const`, `std::string_view label() const`, `void setLabel(std::string)`
    - `std::uint8_t state() const`
    - `void invalidateLayout()`, `void invalidatePaint()`
    - `LayoutParams& layout()`
    - `typeName()` returns "Widget" for the base class
    - virtual hooks used by later tasks: `virtual Size measure(Size available)`, `virtual void arrange(Rect)`, `virtual void paint(Painter&)`, `virtual bool handleEvent(const Event&)`, `virtual bool focusable() const { return false; }`
    - signals: `Signal<> destroyed`
  - `class Context`:
    - `Window& createWindow(WindowDesc)`, `void destroyWindow(Window&)`
    - `std::span<Window* const> windows() const`
    - `void post(std::function<void()>)` (thread-safe)
    - `void update(double dtSeconds)`
    - `bool needsRedraw() const`
    - `void setUserScale(float)`, `float userScale() const`
    - `bool dispatching() const`
  - `class Window`:
    - `WindowId id() const`
    - `Widget& root()`
    - `Size size() const` (layout units), `void resize(Size layout)`
    - `float dpiScale() const`, `void setDpiScale(float)`
    - `Context& context()`
  - (`WindowDesc`/`WindowId` are declared in `backend.hpp` here and extended in Task 10: `struct WindowDesc { std::string title; Size size{800,600}; float dpiScale = 1.0f; bool detached = false; }`, `enum class WindowId : std::uint32_t {};`)
- Removal while `context.dispatching()` puts the widget on a pending list. The list is processed at the end of each dispatch scope (`Context::DispatchGuard`, which is RAII and used by update, post-drain and event routing). Destroying a widget emits `destroyed` and destroys children first.

- [ ] **Step 1: Write the failing tests**

```cpp
TEST_CASE("add returns typed reference owned by parent") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& child = w.root().add<wb::Widget>();
    CHECK(child.parent() == &w.root());
    CHECK(w.root().children().size() == 1);
    CHECK(child.window() == &w);
}
TEST_CASE("remove during a posted callback is deferred and safe") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& a = w.root().add<wb::Widget>();
    a.add<wb::Widget>();
    bool destroyed = false; a.destroyed.connect([&]{ destroyed = true; });
    ctx.post([&]{ a.remove(); w.root().remove(); /* root removal is ignored */ CHECK_FALSE(destroyed); });
    ctx.update(0.016);
    CHECK(destroyed);
    CHECK(w.root().children().empty());
}
TEST_CASE("disabled ancestor disables descendants") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& p = w.root().add<wb::Widget>(); auto& c = p.add<wb::Widget>();
    p.setEnabled(false);
    CHECK_FALSE(c.enabled());
    CHECK((c.state() & wb::Disabled) != 0);
}
TEST_CASE("new window and invalidatePaint request a redraw") {
    wb::Context ctx; CHECK_FALSE(ctx.needsRedraw());
    auto& w = ctx.createWindow({}); CHECK(ctx.needsRedraw());
    w.root().invalidatePaint(); CHECK(ctx.needsRedraw());   // cleared by render(), tested in Task 10
}
// test_post.cpp
TEST_CASE("post from 8 threads runs every job exactly once") {
    wb::Context ctx; std::atomic<int> n = 0;
    std::vector<std::jthread> ts;
    for (int t = 0; t < 8; ++t) ts.emplace_back([&]{ for (int i = 0; i < 1000; ++i) ctx.post([&]{ ++n; }); });
    ts.clear();
    ctx.update(0);
    CHECK(n == 8000);
}
TEST_CASE("job posted from inside a job runs next update") {
    wb::Context ctx; int order = 0, inner = -1;
    ctx.post([&]{ ctx.post([&]{ inner = ++order; }); });
    ctx.update(0); CHECK(inner == -1);
    ctx.update(0); CHECK(inner == 1);
}
```

- [ ] **Step 2: Run and verify it fails.**
- [ ] **Step 3: Implement.** The post queue is a `std::mutex` plus a `std::vector<std::function<void()>>`, swapped out under the lock and drained outside it. `Window::root()` is a `Widget` with `Role::Window` whose `remove()` is a no-op.
- [ ] **Step 4: Run tests.** `ctest --test-dir build -R "tree|post"` → PASS. Also run once under `-fsanitize=address,undefined` (`build-asan`) and once under `-fsanitize=thread` for test_post.
- [ ] **Step 5: Commit** — `feat(core): add widget tree, context, windows and post queue`

---

### Task 5: Layout — Row, Column, Grid, Canvas

**Files:**
- Create: `include/widgetbox/layout.hpp`, `src/core/layout.cpp`
- Modify: `include/widgetbox/widget.hpp` (`LayoutParams` definition)
- Test: `tests/core/test_layout.cpp`

**Interfaces:**
- Consumes: Widget (Task 4)
- Produces:
  - `enum class Align { Start, Center, End, Fill };`
  - `struct Anchors { float left=0, top=0, right=0, bottom=0; }` (fractions of the parent, as in Godot)
  - `struct LayoutParams { Size minSize{}; Size maxSize{inf, inf}; std::optional<Size> preferred; float stretch = 0; Align crossAlign = Align::Fill; Insets margin{}; Anchors anchors{}; Insets offsets{}; int gridColumn = 0, gridRow = 0, gridColumnSpan = 1, gridRowSpan = 1; }`
  - `class Row : public Widget { Row& setSpacing(float); Row& setPadding(Insets); }`, `class Column` (same API)
  - `class Grid : public Widget { Grid& setColumns(std::vector<float> stretch); Grid& setSpacing(Vec2); }` (rows auto-size to content)
  - `class Canvas : public Widget`: children are placed by `anchors` + `offsets`: `x0 = parent.w*anchors.left + offsets.left`, `x1 = parent.w*anchors.right + offsets.right` (same for y). If `x1 < x0`, `x1 = x0 + measured.w`.
  - `Context::update` lays out every window whose tree is layout-dirty: `root.arrange({0,0,window.size()})`.
- **Box algorithm (Row; Column is transposed):**
  1. Measure each visible child's preferred main size, clamped to `[min,max]`.
  2. `free = inner - Σpreferred - spacing*(n-1)`.
  3. If `free > 0`, distribute it by `stretch` weight (respecting max; redistribute overflow once).
  4. If `free < 0`, shrink each child proportionally to `(preferred - min)` but not below min. If still over, children overflow past the end. Sizes are never negative.

- [ ] **Step 1: Write the failing tests**

```cpp
struct Fixed : wb::Widget { Size s; explicit Fixed(Size s) : s(s) {} Size measure(Size) override { return s; } };

TEST_CASE("Row distributes free space by stretch") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,100}});
    auto& row = w.root().add<wb::Row>(); row.setSpacing(10).setPadding(wb::Insets::all(5));
    auto& a = row.add<Fixed>(wb::Size{50,20});
    auto& b = row.add<Fixed>(wb::Size{50,20}); b.layout().stretch = 1;
    auto& c = row.add<Fixed>(wb::Size{50,20}); c.layout().stretch = 3;
    ctx.update(0);
    // inner 290, fixed 150 + spacing 20 => free 120 => b +30, c +90
    CHECK(a.bounds().w == 50); CHECK(b.bounds().w == 80); CHECK(c.bounds().w == 140);
    CHECK(b.bounds().x == doctest::Approx(65));
    CHECK(a.bounds().h == 90);   // crossAlign Fill, inner height
}
TEST_CASE("Column shrinks toward min and never goes negative") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,30}});
    auto& col = w.root().add<wb::Column>();
    auto& a = col.add<Fixed>(wb::Size{10,40}); a.layout().minSize = {0,10};
    auto& b = col.add<Fixed>(wb::Size{10,40}); b.layout().minSize = {0,30};
    ctx.update(0);
    CHECK(a.bounds().h >= 10); CHECK(b.bounds().h >= 30);
    w.resize({0, 0}); ctx.update(0);
    for (auto* x : {&a, &b}) { CHECK(x->bounds().w >= 0); CHECK_FALSE(std::isnan(x->bounds().h)); }
}
TEST_CASE("hidden children take no space") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<Fixed>(wb::Size{30,10}); a.setVisible(false);
    auto& b = row.add<Fixed>(wb::Size{30,10});
    ctx.update(0); CHECK(b.bounds().x == 0);
}
TEST_CASE("Canvas anchors: full-width bottom bar and centered box") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,300}});
    auto& cv = w.root().add<wb::Canvas>();
    auto& bar = cv.add<Fixed>(wb::Size{0,40});
    bar.layout().anchors = {0,1,1,1}; bar.layout().offsets = {0,-40,0,0};
    auto& box = cv.add<Fixed>(wb::Size{100,50});
    box.layout().anchors = {.5f,.5f,.5f,.5f}; box.layout().offsets = {-50,-25,50,25};
    ctx.update(0);
    CHECK(bar.bounds().y == 260); CHECK(bar.bounds().w == 400); CHECK(bar.bounds().h == 40);
    CHECK(box.bounds().x == 150); CHECK(box.bounds().y == 125);
}
TEST_CASE("Grid places by column with stretch weights") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,100}});
    auto& g = w.root().add<wb::Grid>(); g.setColumns({1, 2});
    auto& a = g.add<Fixed>(wb::Size{10,20}); a.layout().gridColumn = 0;
    auto& b = g.add<Fixed>(wb::Size{10,30}); b.layout().gridColumn = 1;
    ctx.update(0);
    CHECK(a.bounds().w == 100); CHECK(b.bounds().w == 200); CHECK(b.bounds().x == 100);
}
TEST_CASE("layout only re-runs when dirty") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    struct Counting : Fixed { int n = 0; using Fixed::Fixed; void arrange(wb::Rect r) override { ++n; Fixed::arrange(r); } };
    auto& c = w.root().add<Counting>(wb::Size{10,10});
    ctx.update(0); ctx.update(0);
    CHECK(c.n == 1);
    c.invalidateLayout(); ctx.update(0); CHECK(c.n == 2);
}
```

**Decision:** the window root arranges every child to fill the whole window. The tests above rely on this.

- [ ] **Step 2: Run and verify it fails.**
- [ ] **Step 3: Implement** the algorithms above. `invalidateLayout()` marks the widget and its ancestors dirty, and the window re-arranges from the root.
- [ ] **Step 4: Run tests.** `ctest --test-dir build -R layout` → PASS
- [ ] **Step 5: Commit** — `feat(core): add Row, Column, Grid and Canvas layouts`

---

### Task 6: Theme — tokens, rules, scoped themes, transitions

**Files:**
- Create: `include/widgetbox/theme.hpp`, `src/core/theme.cpp`, `src/core/themes_builtin.cpp`
- Modify: `widget.hpp/.cpp` (`setTheme`, `style()`)
- Test: `tests/core/test_theme.cpp`

**Interfaces:**
- Consumes: Widget state flags (Task 4), Color/Insets (Task 1), TextureId (Task 3)
- Produces:
  - `struct Shadow { Vec2 offset; float blur; Color color; };`
  - `struct NineSlice { TextureId texture; Insets slice; Size textureSize; };`
  - `struct ThemeTokens { struct { Color background, surface, surfaceRaised, primary, onPrimary, text, textMuted, border, focusRing, danger; } palette; float radiusSm, radiusMd, radiusLg; float spacingUnit; float borderWidth; float fontSize; std::string fontFamily; Shadow elevation1, elevation2; float transitionSeconds; };`
  - `struct Style { Color background, foreground, border; float borderWidth = 0, radius = 0; Insets padding; std::optional<Shadow> shadow; std::optional<NineSlice> skin; float fontSize = 14; float transitionSeconds = 0; };`
  - `struct StylePatch`: every `Style` field as a `std::optional`. `void applyTo(Style&) const`.
  - `struct Selector { std::string type; std::string tag; std::uint8_t states = 0; int specificity() const; }`. `specificity = (type? 1:0) + (tag? 10:0) + popcount(states)*100`. A rule matches when the type is empty or equal, the tag is empty or equal, and `(widgetState & states) == states`.
  - `class Theme { explicit Theme(ThemeTokens); const ThemeTokens& tokens() const; Theme& rule(Selector, StylePatch); Style resolve(std::string_view type, std::string_view tag, std::uint8_t state) const; }`. Matching rules apply in ascending specificity; ties go by insertion order.
  - `namespace themes { std::shared_ptr<const Theme> dark(); std::shared_ptr<const Theme> light(); }`
  - `Context::setTheme(std::shared_ptr<const Theme>)` (default `themes::dark()`). `Widget::setTheme(std::shared_ptr<const Theme>)` scopes it to the subtree. `const Theme& Widget::theme() const` returns the nearest one. `const Style& Widget::style() const` returns the current *animated* style.
  - `Style lerp(const Style&, const Style&, float t)`: colors and floats interpolate. Optionals and the skin snap at `t >= 0.5`.
- **Transitions:** when a widget's state changes, it records `from = current`, `to = resolve(new state)`, and `elapsed = 0`. Each `update(dt)` advances `elapsed` and sets `current = lerp(from, to, smoothstep(elapsed / to.transitionSeconds))`. While any transition is active, `needsRedraw()` stays true.
- **Built-in themes (exact token values):**
  - **dark:**
    - palette: background `#16171BFF`, surface `#1F2127FF`, surfaceRaised `#2A2D35FF`, primary `#4C8DFFFF`, onPrimary `#FFFFFFFF`, text `#E8EAEFFF`, textMuted `#9AA0ABFF`, border `#363A44FF`, focusRing `#7FB0FFFF`, danger `#F2545BFF`
    - radii 4/6/10, spacingUnit 4, borderWidth 1, fontSize 14, fontFamily "Inter"
    - elevation1 `{0,1}`, blur 3, `#00000059`; elevation2 `{0,4}`, blur 12, `#00000066`
    - transitionSeconds 0.12
  - **light:** same, except background `#F6F7F9FF`, surface `#FFFFFFFF`, surfaceRaised `#FFFFFFFF`, primary `#2F6FEBFF`, text `#1B1D22FF`, textMuted `#5E6573FF`, border `#D9DCE3FF`, focusRing `#2F6FEBFF`, elevation colors at half alpha.
  - **Rules both themes register:**
    - `Panel` → bg surface, radius radiusMd, padding all(spacingUnit*3)
    - `Button` → bg surfaceRaised, fg text, border border, borderWidth 1, radius radiusSm, padding {12,6,12,6}, shadow elevation1, transition transitionSeconds
    - `Button:Hovered` → bg surfaceRaised lightened by 6% in dark, darkened by 4% in light
    - `Button:Pressed` → bg primary, fg onPrimary
    - `Button:Disabled` → fg textMuted, shadow none
    - `Button.primary` → bg primary, fg onPrimary, border primary
    - `Button.danger` → bg danger, fg onPrimary, border danger
    - `Label` → fg text, bg transparent

- [ ] **Step 1: Write the failing tests**

```cpp
TEST_CASE("specificity: tag beats type, state beats tag") {
    wb::Theme t(wb::themes::dark()->tokens());
    t.rule({"Button"}, {.background = wb::Color{1,0,0,255}});
    t.rule({"", "danger"}, {.background = wb::Color{2,0,0,255}});
    t.rule({"Button", "", wb::Hovered}, {.background = wb::Color{3,0,0,255}});
    CHECK(t.resolve("Button", "", 0).background.r == 1);
    CHECK(t.resolve("Button", "danger", 0).background.r == 2);
    CHECK(t.resolve("Button", "danger", wb::Hovered).background.r == 3);
}
TEST_CASE("scoped theme applies to subtree only") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto& editor = w.root().add<wb::Widget>(); auto& viewport = w.root().add<wb::Widget>();
    viewport.setTheme(wb::themes::light());
    auto& inner = viewport.add<wb::Widget>();
    CHECK(&inner.theme() == wb::themes::light().get());
    CHECK(&editor.theme() == wb::themes::dark().get());
}
TEST_CASE("state change animates over transitionSeconds") {
    wb::Context ctx; auto& w = ctx.createWindow({});
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t->rule({"Widget"}, {.background = wb::Color{0,0,0,255}, .transitionSeconds = 1.0f});
    t->rule({"Widget", "", wb::Hovered}, {.background = wb::Color{200,200,200,255}});
    ctx.setTheme(t);
    auto& x = w.root().add<wb::Widget>(); ctx.update(0);
    wb::test::setState(x, wb::Hovered);   // test hook in test_support.hpp, friend of Widget
    ctx.update(0.5);
    CHECK(x.style().background.r == 100);  // smoothstep(0.5) == 0.5
    CHECK(ctx.needsRedraw());
    ctx.update(0.6);
    CHECK(x.style().background.r == 200);
}
TEST_CASE("built-in dark theme pins tokens") {
    auto& tk = wb::themes::dark()->tokens();
    CHECK(tk.palette.primary.packABGR() == wb::Color::fromHex(0x4C8DFFFF).packABGR());
    CHECK(tk.radiusSm == 4); CHECK(tk.transitionSeconds == doctest::Approx(0.12));
}
```

- [ ] **Step 2: Run and verify it fails.**
- [ ] **Step 3: Implement** as specified. Changing a theme (`setTheme` on the context or a widget) re-resolves the subtree without animating, and invalidates both layout and paint.
- [ ] **Step 4: Run tests.** `ctest --test-dir build -R theme` → PASS
- [ ] **Step 5: Commit** — `feat(core): add themes with selectors, scopes and transitions`

---

### Task 7: Font provider seam, Panel and Label painting

**Files:**
- Create: `include/widgetbox/font.hpp`, `src/core/mono_test_font.cpp`, `include/widgetbox/widgets.hpp`, `src/core/widgets.cpp`, `src/core/render.cpp`
- Test: `tests/core/test_paint.cpp`

**Interfaces:**
- Consumes: Painter (Task 3), Theme/Style (Task 6), layout (Task 5)
- Produces:
  - `struct GlyphRun { TextureId atlas; Effect effect; std::vector<Rect> dst; std::vector<Rect> uv; Size size; };` (dst is relative to the text origin, in layout units)
  - `class FontProvider { public: virtual ~FontProvider() = default; virtual Size measure(std::string_view utf8, std::string_view family, float sizeLogical, float scale) = 0; virtual GlyphRun shape(std::string_view utf8, std::string_view family, float sizeLogical, float scale) = 0; };`. Plan 1b supplies the HarfBuzz implementation. `scale` lets it rasterize at physical size.
  - `class MonoTestFont : public FontProvider`: each code point is `0.6*size` wide and `1.2*size` tall. Atlas is `TextureId{1}`. Each glyph uv is `{0,0,1,1}`. It is installed by default in `Context` until 1b replaces the default.
  - `Context::setFontProvider(std::unique_ptr<FontProvider>)`, `FontProvider& Context::fonts()`
  - `class Panel : public Widget` (typeName "Panel", Role Panel). It lays out its children as a Column with its style's padding.
  - `class Label : public Widget { explicit Label(std::string text); Label& setText(std::string); const std::string& text() const; }`: measures via `fonts().measure` with style fontSize and theme fontFamily, and paints its glyph run in `style().foreground`.
  - `const DrawList& Context::paintWindow(Window&)`: paints the tree depth-first in child order into the window's DrawList at `dpiScale*userScale`. It skips hidden widgets and widgets whose bounds don't intersect the clip. Each widget's base `paint` draws, in order: shadow, then background (the nineSlice skin if set, else fillRoundedRect), then a border (strokeRoundedRect if borderWidth > 0), then content.

- [ ] **Step 1: Write the failing tests**

```cpp
TEST_CASE("Label measures through the font provider") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    auto& row = w.root().add<wb::Row>();
    auto& l = row.add<wb::Label>("Hello");
    ctx.update(0);
    CHECK(l.bounds().w == doctest::Approx(5 * 0.6f * 14));
}
TEST_CASE("Label paints glyphs with atlas texture in foreground color") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    w.root().add<wb::Label>("Hi");
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    auto it = std::ranges::find_if(dl.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    REQUIRE(it != dl.commands.end());
    CHECK(it->indexCount == 2 * 6);
}
TEST_CASE("Panel paints an opaque background") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,200}});
    w.root().add<wb::Panel>();
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    CHECK_FALSE(dl.commands.empty());
    CHECK(std::ranges::any_of(dl.vertices, [](auto& v){ return (v.color >> 24) == 0xFF; }));
}
TEST_CASE("paint scales by dpi times user scale") {
    wb::Context ctx; ctx.setUserScale(1.5f);
    auto& w = ctx.createWindow({.size{100,100}, .dpiScale = 2.0f});
    w.root().add<wb::Panel>();
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    float maxX = 0; for (auto& v : dl.vertices) maxX = std::max(maxX, v.pos.x);
    CHECK(maxX == doctest::Approx(300).epsilon(0.01));  // 100 * 3, plus a 0.5px fringe
}
TEST_CASE("hidden subtree emits nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    w.root().add<wb::Panel>().setVisible(false);
    ctx.update(0);
    CHECK(ctx.paintWindow(w).vertices.empty());
}
```

**Decision:** the window root paints the theme's `palette.background` as a full-window fillRect only when `Window::setClearBackground(true)` is set (default false, so the host's scene shows through in embedded games). The tests above assume the default.

- [ ] **Step 2: Run and verify it fails.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run tests.** `ctest --test-dir build -R paint` → PASS
- [ ] **Step 5: Commit** — `feat(core): add font provider seam, Panel, Label and tree painting`

---

### Task 8: Input routing and Button

**Files:**
- Create: `include/widgetbox/event.hpp`, `src/core/input.cpp`
- Modify: `widgets.hpp/.cpp` (Button), `context.hpp/.cpp` (`queueEvent`)
- Test: `tests/core/test_input.cpp`

**Interfaces:**
- Consumes: tree (Task 4), layout (Task 5), state transitions (Task 6)
- Produces:
  - `enum class PointerType { Mouse, Touch, Pen }; enum class PointerAction { Down, Up, Move, Cancel, Leave };`
  - `struct PointerEvent { PointerAction action; PointerType type = PointerType::Mouse; Vec2 pos; int button = 0; std::uint64_t pointerId = 0; }` (pos is window-relative: platform logical units when queued, layout units in handleEvent)
  - `enum class Key { Unknown, Tab, Enter, Space, Escape, Left, Right, Up, Down, Home, End, Backspace, Delete, A, C, V, X, Z /* extend in 1e */ };`
  - `struct Modifiers { bool shift=false, ctrl=false, alt=false, super=false; };`
  - `struct KeyEvent { Key key; bool down; bool repeat = false; Modifiers mods{}; };`
  - `struct TextInputEvent { std::string utf8; };`
  - `enum class GamepadButton { A, B, X, Y, DPadUp, DPadDown, DPadLeft, DPadRight, Start, Back, LeftShoulder, RightShoulder };`
  - `struct GamepadEvent { GamepadButton button; bool down; int gamepadId = 0; };`
  - `struct ScrollEvent { Vec2 pos; Vec2 delta; };`
  - `using Event = std::variant<PointerEvent, KeyEvent, TextInputEvent, GamepadEvent, ScrollEvent>;`
  - `void Context::queueEvent(WindowId, Event)`. Events are processed in order at the start of `update`.
  - `class Button : public Widget { explicit Button(std::string text); Button& onClick(std::function<void()>); Signal<> clicked; Button& setText(std::string); }`. It contains an internal Label, its typeName is "Button", and it is focusable.
- **Routing rules:**
  - **Hit test:** the topmost visible widget containing the point, checking children in reverse order. Disabled widgets are hit (so they block widgets underneath) but receive no events.
  - **Hover:** keep one `Hovered` widget per window. Set and clear the flag on enter/leave. `PointerAction::Leave` clears it.
  - **Capture:** on Down, the hit widget captures that `pointerId` and gets `Pressed`. Move and Up go to the capturer. On Up, if the pointer is still inside the capturer, it is a click, which is delivered via `handleEvent`. Button emits `clicked`. Cancel releases capture without a click.
  - **Bubbling:** if `handleEvent` returns false, the event goes to the parent (pointer, key and scroll).
  - **Removing, hiding or disabling** the hovered, pressed or captured widget clears that state immediately. Later pointer events for that capture are dropped until the next Down.

- [ ] **Step 1: Write the failing tests**

```cpp
auto click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, p});
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, p});
    c.update(0);
}
TEST_CASE("onClick fires on press+release inside") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    int n = 0; auto& b = w.root().add<wb::Canvas>().add<wb::Button>("OK");
    b.layout().offsets = {10,10,110,40};
    b.onClick([&]{ ++n; });
    ctx.update(0); click(ctx, w, {20,20});
    CHECK(n == 1);
}
TEST_CASE("release outside cancels click") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    int n = 0; auto& b = w.root().add<wb::Button>("OK"); b.onClick([&]{ ++n; });
    ctx.update(0);
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {5,5}});
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, {500,500}});
    ctx.update(0); CHECK(n == 0);
}
TEST_CASE("disabled button blocks but does not click") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    int under = 0, n = 0;
    auto& back = w.root().add<wb::Button>("back"); back.onClick([&]{ ++under; });
    auto& b = w.root().add<wb::Button>("front"); b.onClick([&]{ ++n; }); b.setEnabled(false);
    ctx.update(0); click(ctx, w, {5,5});
    CHECK(n == 0); CHECK(under == 0);
}
TEST_CASE("button removing itself (and its parent) in onClick is safe") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& panel = w.root().add<wb::Panel>();
    auto& b = panel.add<wb::Button>("x");
    b.onClick([&]{ b.remove(); panel.remove(); });
    ctx.update(0); click(ctx, w, {20,20});
    CHECK(w.root().children().empty());
    click(ctx, w, {20,20});   // no crash on stale hover/capture
}
TEST_CASE("hover state set and cleared; disabling hovered clears it") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,100}});
    auto& b = w.root().add<wb::Button>("x"); ctx.update(0);
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Move, {}, {5,5}}); ctx.update(0);
    CHECK((b.state() & wb::Hovered) != 0);
    b.setEnabled(false);
    CHECK((b.state() & wb::Hovered) == 0);
}
TEST_CASE("events are per window") {
    wb::Context ctx; auto& w1 = ctx.createWindow({.size{100,100}}); auto& w2 = ctx.createWindow({.size{100,100}});
    int n1 = 0, n2 = 0;
    w1.root().add<wb::Button>("a").onClick([&]{ ++n1; });
    w2.root().add<wb::Button>("b").onClick([&]{ ++n2; });
    ctx.update(0); click(ctx, w2, {5,5});
    CHECK(n1 == 0); CHECK(n2 == 1);
}
```

- [ ] **Step 2: Run and verify it fails.**
- [ ] **Step 3: Implement.** Store per-window hover and capture as a `Widget*` that is cleared by a hook in the widget's destructor, `setVisible(false)` and `setEnabled(false)`. All routing runs inside `DispatchGuard`.
- [ ] **Step 4: Run tests** under `build-asan`. `ctest --test-dir build-asan -R input` → PASS, with no sanitizer reports.
- [ ] **Step 5: Commit** — `feat(core): add input routing, hover/capture and Button`

---

### Task 9: Focus and navigation (keyboard and gamepad)

**Files:**
- Create: `src/core/focus.cpp`
- Modify: `widget.hpp` (`focus()`, `hasFocus()`, signals `focused`, `blurred`), `context.hpp`/`Window` (`focusedWidget()`)
- Test: `tests/core/test_focus.cpp`

**Interfaces:**
- Consumes: input routing (Task 8)
- Produces:
  - `void Widget::focus()`, `bool Widget::hasFocus() const`, `Signal<> focused, blurred`, `Widget* Window::focusedWidget() const`
  - Focus is per window. A focused widget gets the `Focused` state.
- **Rules:**
  - **Tab / Shift+Tab:** move to the next/previous focusable, visible, enabled widget in depth-first tree order, wrapping around.
  - **Gamepad DPad / arrow keys:** these navigate only if the focused widget doesn't handle the key. Spatial navigation picks the candidate whose center lies in the 90° cone of the direction. Score: `primaryDistance + 2 * perpendicularDistance`, lowest wins. No candidate means no move.
  - **Activation:** Enter, Space or Gamepad A on the focused Button acts as a click.
  - **Focus loss:** removing, hiding or disabling the focused widget (or an ancestor) clears focus to none. `blurred` is emitted.
  - **Pointer:** a pointer Down on a focusable widget focuses it.
  - **Focus ring:** if the widget's state includes `Focused`, the base paint draws a `strokeRoundedRect` in `palette.focusRing`, width 2, outset by 2.

- [ ] **Step 1: Write the failing tests**

```cpp
TEST_CASE("Tab cycles focusables in tree order, skipping disabled") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a"); auto& b = row.add<wb::Button>("b"); auto& c = row.add<wb::Button>("c");
    b.setEnabled(false); ctx.update(0);
    auto tab = [&](bool shift = false){ ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Tab, true, false, {.shift = shift}}); ctx.update(0); };
    tab(); CHECK(a.hasFocus());
    tab(); CHECK(c.hasFocus());
    tab(); CHECK(a.hasFocus());
    tab(true); CHECK(c.hasFocus());
}
TEST_CASE("gamepad dpad moves spatially and A activates") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,300}});
    auto& g = w.root().add<wb::Grid>(); g.setColumns({1,1});
    auto& tl = g.add<wb::Button>("tl"); tl.layout().gridColumn = 0; tl.layout().gridRow = 0;
    auto& tr = g.add<wb::Button>("tr"); tr.layout().gridColumn = 1; tr.layout().gridRow = 0;
    auto& bl = g.add<wb::Button>("bl"); bl.layout().gridColumn = 0; bl.layout().gridRow = 1;
    int n = 0; bl.onClick([&]{ ++n; });
    ctx.update(0); tl.focus();
    auto pad = [&](wb::GamepadButton b){ ctx.queueEvent(w.id(), wb::GamepadEvent{b, true}); ctx.update(0); };
    pad(wb::GamepadButton::DPadRight); CHECK(tr.hasFocus());
    pad(wb::GamepadButton::DPadLeft);  CHECK(tl.hasFocus());
    pad(wb::GamepadButton::DPadDown);  CHECK(bl.hasFocus());
    pad(wb::GamepadButton::DPadDown);  CHECK(bl.hasFocus());   // nothing below
    pad(wb::GamepadButton::A); CHECK(n == 1);
}
TEST_CASE("removing the focused widget clears focus and emits blurred") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& p = w.root().add<wb::Panel>(); auto& b = p.add<wb::Button>("x");
    ctx.update(0); b.focus();
    bool blurred = false; b.blurred.connect([&]{ blurred = true; });
    p.setVisible(false);
    CHECK(w.focusedWidget() == nullptr); CHECK(blurred);
}
TEST_CASE("focus is per window") {
    wb::Context ctx; auto& w1 = ctx.createWindow({}); auto& w2 = ctx.createWindow({});
    auto& a = w1.root().add<wb::Button>("a"); auto& b = w2.root().add<wb::Button>("b");
    ctx.update(0); a.focus(); b.focus();
    CHECK(a.hasFocus()); CHECK(b.hasFocus());
}
TEST_CASE("focused button paints a focus ring") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& b = w.root().add<wb::Button>("x"); ctx.update(0);
    auto before = ctx.paintWindow(w).vertices.size();
    b.focus(); ctx.update(1.0);
    CHECK(ctx.paintWindow(w).vertices.size() > before);
}
```

- [ ] **Step 2: Run and verify it fails.**
- [ ] **Step 3: Implement** the rules above.
- [ ] **Step 4: Run tests.** `ctest --test-dir build-asan -R focus` → PASS
- [ ] **Step 5: Commit** — `feat(core): add keyboard and gamepad focus navigation`

---

### Task 10: Backend interfaces, multi-window render, textures and lifecycle

**Files:**
- Create: `include/widgetbox/backend.hpp` (complete it), `src/core/backend.cpp`, `tests/core/test_support.hpp` (add RecordingRenderer and FakePlatform)
- Modify: `context.hpp/.cpp`
- Test: `tests/core/test_backend.cpp`

**Interfaces:**
- Consumes: everything above
- Produces:
  - `enum class PixelFormat { RGBA8, R8 };`
  - `struct TextureDesc { int width, height; PixelFormat format; };`
  - `struct FrameOutput { WindowId window; Size pixelSize; float scale; const DrawList* drawList; };`
  - `class RendererBackend { public: virtual ~RendererBackend() = default; virtual void createTexture(TextureId, const TextureDesc&, std::span<const std::byte> pixels) = 0; virtual void updateTexture(TextureId, int x, int y, int w, int h, std::span<const std::byte> pixels) = 0; virtual void destroyTexture(TextureId) = 0; virtual void render(std::span<const FrameOutput>) = 0; };`. The renderer never owns or submits on behalf of the host unless its own implementation chooses to (spec §6.2 owning vs borrowing is the backend's concern, in plan 1c).
  - `class PlatformBackend { public: virtual ~PlatformBackend() = default; virtual bool supportsMultipleWindows() const = 0; virtual void createWindow(WindowId, const WindowDesc&) = 0; virtual void destroyWindow(WindowId) = 0; virtual void setWindowRect(WindowId, Rect screenLogical) = 0; virtual void setWindowTitle(WindowId, std::string_view) = 0; virtual void setClipboardText(std::string_view) = 0; virtual std::string clipboardText() = 0; enum class Cursor { Arrow, IBeam, Hand, ResizeH, ResizeV, Move }; virtual void setCursor(Cursor) = 0; };`
  - `Context::setRenderer(RendererBackend*)`, `Context::setPlatform(PlatformBackend*)`. Both are non-owning. Either may be null for headless use.
  - `TextureId Context::createTexture(TextureDesc, std::span<const std::byte>)`: Context keeps a CPU copy in a registry and forwards to the renderer if one is set. `void Context::updateTexture(TextureId, int x, int y, int w, int h, std::span<const std::byte>)` updates both copies. `void Context::destroyTexture(TextureId)`. IDs start at 2 (1 is reserved for the MonoTestFont atlas, 0 is Invalid).
  - `void Context::render()`: for each window it paints (Task 7) and builds `FrameOutput`s, calls `renderer->render(outputs)` once with all windows, and clears `needsRedraw`.
  - **Lifecycle:** `void Context::suspend()` stops calling the renderer. `void Context::deviceLost()` forgets the renderer's textures. `void Context::resume()` re-creates every registry texture on the renderer and marks all windows for redraw.
  - **Window/DPI:** `Window::setDpiScale` invalidates layout and paint. `Context::createWindow` calls `platform->createWindow` when a platform is set and `desc.detached` is true. If `!platform->supportsMultipleWindows()` and `desc.detached`, the window is still created logically but flagged `Window::isFallbackFloating() == true` (layer 2 docking uses this, per spec §6.3).

- [ ] **Step 1: Write the failing tests**

```cpp
TEST_CASE("render sends one call with every window") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    ctx.createWindow({.size{100,100}}); ctx.createWindow({.size{50,50}, .dpiScale = 2});
    ctx.update(0); ctx.render();
    REQUIRE(r.renderCalls.size() == 1);
    REQUIRE(r.renderCalls[0].size() == 2);
    CHECK(r.renderCalls[0][1].pixelSize.w == 100);
    CHECK_FALSE(ctx.needsRedraw());
}
TEST_CASE("dpi change re-lays out and rescales next frame") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    auto& w = ctx.createWindow({.size{100,100}}); w.root().add<wb::Panel>();
    ctx.update(0); ctx.render();
    w.setDpiScale(2.0f); CHECK(ctx.needsRedraw());
    ctx.update(0); ctx.render();
    CHECK(r.lastMaxVertexX() == doctest::Approx(200).epsilon(0.01));
}
TEST_CASE("textures are re-uploaded after device loss and resume") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    std::vector<std::byte> px(4 * 4 * 4);
    auto id = ctx.createTexture({4, 4, wb::PixelFormat::RGBA8}, px);
    CHECK(static_cast<std::uint32_t>(id) >= 2);
    ctx.suspend(); ctx.deviceLost();
    r.textures.clear();
    ctx.update(0); ctx.render(); CHECK(r.renderCalls.empty());   // suspended
    ctx.resume();
    CHECK(r.textures.contains(id));
    CHECK(ctx.needsRedraw());
}
TEST_CASE("detached window asks platform, falls back when unsupported") {
    wb::Context ctx; wb::test::FakePlatform p; p.multi = false; ctx.setPlatform(&p);
    auto& w = ctx.createWindow({.detached = true});
    CHECK(w.isFallbackFloating()); CHECK(p.created.empty());
    p.multi = true; auto& w2 = ctx.createWindow({.detached = true});
    CHECK_FALSE(w2.isFallbackFloating()); CHECK(p.created.size() == 1);
}
TEST_CASE("headless: no renderer, render() still paints and clears redraw") {
    wb::Context ctx; ctx.createWindow({}); ctx.update(0); ctx.render();
    CHECK_FALSE(ctx.needsRedraw());
}
```

- [ ] **Step 2: Run and verify it fails.**
- [ ] **Step 3: Implement.** `RecordingRenderer` deep-copies each `FrameOutput`'s draw list so tests can inspect them after `render` returns. Add `include/widgetbox/widgetbox.hpp` as an umbrella header including every public header.
- [ ] **Step 4: Full verification**

Run each of these, all from clean build dirs:
- `cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build --output-on-failure`
- the same with `-DCMAKE_CXX_COMPILER=clang++` in `build-clang`
- the same with `-DCMAKE_CXX_FLAGS="-fsanitize=address,undefined"` in `build-asan`

Expected: every test passes on GCC and Clang, with zero warnings and zero sanitizer reports.

- [ ] **Step 5: Commit** — `feat(core): add backend interfaces, multi-window render and texture lifecycle`
