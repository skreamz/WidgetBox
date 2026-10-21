# WidgetBox Layer 1b: Text Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Real text for WidgetBox. A new `widgetbox::text` target shapes with HarfBuzz, rasterizes with FreeType into a paged R8 glyph atlas held in the Context's texture registry, and ships an embedded Inter so text works with zero setup. Label gains wrapping, eliding and clipping. The 1a follow-ups assigned to 1b are fixed first.

**Architecture:** Core keeps the `FontProvider` seam, extended with options for wrapping and eliding, line metrics, per-glyph atlas pages and clusters, and a `beginFrame()` hook. Core also gets the dependency-free line-breaking helpers that both providers share. `MonoTestFont` stays core's default, so core tests stay headless and fast. `widgetbox::text` is a separate static library. It provides `wb::text::FontSystem : FontProvider`, and a user opts in with `wb::text::install(ctx)`. It links FreeType and HarfBuzz PRIVATE. It embeds the Inter TTFs as byte arrays that a CMake script generates. Glyphs are grayscale bitmaps rasterized at physical pixel size. Their quad origins are snapped to physical pixels by the Painter.

**Tech Stack:** C++26 mode (common subset), CMake ≥ 3.30, HarfBuzz 14.6.0 (MIT), FreeType 2.14.3 (FTL), Inter 4.1 (SIL OFL 1.1), doctest 2.4.12, Ninja.

**Spec:** `docs/superpowers/specs/2026-10-21-widgetbox-design.md` (§6.6 Text, §5 Constraints. This plan is Layer 1b. 1c SDL3 backend and run modes, 1d mobile, and 1e widget set and theme files follow.) Follow-ups input: `docs/superpowers/notes/2026-10-21-layer1a-followups.md`.

## Global Constraints

- C++26 mode (`cxx_std_26`), restricted to features that GCC, Clang, MSVC, Apple Clang and Android NDK Clang all support. Use no static reflection, contracts, `std::execution`, `std::move_only_function` or `#embed`.
- MIT license. Every dependency must be MIT-compatible and allow commercial, closed-source use: HarfBuzz is MIT, FreeType is FTL (credit required in the docs), and Inter is OFL 1.1 (license text shipped).
- **`widgetbox::core` stays dependency-free.** FreeType and HarfBuzz are linked PRIVATE into `widgetbox_text` (alias `widgetbox::text`) only.
- Dependencies are fetched with FetchContent at pinned tags or URLs with SHA256 by default. `WIDGETBOX_USE_SYSTEM_DEPS` (default OFF) switches FreeType and HarfBuzz to installed packages. Inter is always fetched (it is data, not a library).
- Units: the authoritative contract is the block at the top of `include/widgetbox/context.hpp`. Platform logical units are window sizes and events as queued. Layout units are platform units / userScale, and every widget bound and `FontProvider` size and geometry is in layout units. The painter scale is dpiScale × userScale, so physical px = layout × painter scale.
- `TextureId::Invalid` (never `None`). `TextureId{1}` remains the built-in 1×1 white RGBA8 texture (MonoTestFont's atlas).
- Warnings-clean with `-Wall -Wextra -Wpedantic -Werror` / `/W4 /WX /permissive-` on WidgetBox targets (`wb_set_warnings`). Third-party code is built without them and included as SYSTEM.
- No GPU in tests. Text tests use `wb::test::RecordingRenderer` and the real FreeType and HarfBuzz path with the embedded Inter.
- Doctest `TEST_CASE` names must not contain `;`. The configure-time check covers both test executables.
- Out of scope for 1b, documented as deferred: full Unicode bidi (UAX #9), SDF/MSDF glyphs (scalable game UI), UAX #14 line breaking, color emoji, font weight/style selection beyond family names, a shaped-run cache, and IME/text field (1e).

## Review Focus

1. **Degenerate input: an empty string, invalid UTF-8, or a font size or scale that is 0, negative, NaN or infinite.** Expect an empty or zero result, never a crash, a NaN vertex or an exception. Empty text still has one line of height. Tests: Task 3 (Mono), Task 8 (invalid UTF-8), Task 9 (measure), Task 10 (shape).
2. **A code point that no font in the chain has, e.g. U+1F600.** Expect the primary face's `.notdef` glyph with its real advance, drawn as a box, never skipped or crashing. Test: Task 8.
3. **Enormous font sizes beyond `maxRasterPx` or bigger than an atlas page.** The glyph is rasterized smaller and its quad is scaled up, so it still lands in a single page and no oversized texture is created. Above 8192 px the size clamps. Tests: Task 9, Task 10.
4. **Text changing every frame (atlas churn).** Within a frame, the atlas only adds pages and never moves, evicts or overwrites a glyph that is already queued in this frame's DrawList. Eviction happens only in `beginFrame()`. Test: Task 11.
5. **userScale/dpi changes and suspend/resume or device loss.** Glyphs re-rasterize at the new physical size. Atlas pages are re-uploaded from the registry on resume, and the renderer is never called from `~Context`. Tests: Task 11.

---

## Pinned external inputs (all verified during planning)

| What | Where | Pin |
|---|---|---|
| HarfBuzz | `https://github.com/harfbuzz/harfbuzz.git` | tag `14.6.0` (commit `c7a7457b7385f33178e8cf87615ca077a810bbe7`) |
| FreeType | `https://github.com/freetype/freetype.git` (official GitHub mirror of gitlab.freedesktop.org) | tag `VER-2-14-3` (commit `0a0221a1347e2f1e07c395263540026e9a0aa7c7`) |
| Inter 4.1 | `https://github.com/rsms/inter/releases/download/v4.1/Inter-4.1.zip` (33.7 MB, release asset) | SHA256 `9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e` |
| ↳ `extras/ttf/Inter-Regular.ttf` | 411640 bytes | SHA256 `40d692fce188e4471e2b3cba937be967878f631ad3ebbbdcd587687c7ebe0c82` |
| ↳ `extras/ttf/Inter-SemiBold.ttf` | 419744 bytes | SHA256 `78a843fade9d4612a5567302fb595b56976eb5fcebf4fea5a5912d638bafcde3` |
| ↳ `LICENSE.txt` (OFL 1.1) | copy into `third_party/inter/OFL.txt` | SHA256 `262481e844521b326f5ecd053e59b98c8b2da78c8ee1bdbb6e8174305e54935a` |
| Noto Sans Hebrew 3.001 (**tests only**) | `https://github.com/notofonts/hebrew/releases/download/NotoSansHebrew-v3.001/NotoSansHebrew-v3.001.zip` | SHA256 `df0a71814b4e63644cf40fcc4529111b61266b7a2dafbe95068b29a7520cc3cb` |
| ↳ `NotoSansHebrew/unhinted/ttf/NotoSansHebrew-Regular.ttf` | 16836 bytes | SHA256 `04272f5600d0ec816d31d0df73b23aa8d3501ea359ebe820da31c11ffcf00853` |

Neither zip has a single top-level directory, so FetchContent extracts it as-is and the paths above are relative to `<name>_SOURCE_DIR`. A prototype checked this: the FreeType CMake build with `FT_DISABLE_*` and the HarfBuzz amalgamation (`src/harfbuzz.cc`) both build with CMake 4.4 and g++ `-std=c++2c`.

**Facts measured with HarfBuzz 14.6.0 on these files, which the tests rely on.** All values are at 16 px, scale 1.
- Inter: upem 2048, hhea ascender 1984, descender −494, lineGap 0. Ascent is 15.5 px and descent is 3.859 px, so the snapped metrics are ascent 16, descent 4 and line height 20. At 32 px they are 31, 8 and 39.
- Kerning: "AV" advances 21.000. "A" and "V" alone are 11.047 each.
- **Inter has no `liga` feature, so "fi" stays 2 glyphs.** Its default `calt` turns "->" into 1 glyph (cluster 0), and the plan uses that as the ligature test.
- Inter lacks U+FFFD, U+05D0–U+05EA and U+1F600. `.notdef` is glyph 0 with advance 1344/2048 em = 10.5 px.
- "aaaa bbbb cccc": a = 8.984, space = 4.5, so "aaaa" = 35.94, "bbbb" = 39.19, "cccc" = 36.56, and "aaaa bbbb" = 79.63.
- "Hello" = 38.5625, "Hello w" + space = 55.88, "…" (U+2026) = 13.828.
- Noto Sans Hebrew "שלום": RTL, 4 glyphs with clusters in output order {6, 4, 2, 0}, total advance 35.64. With Inter alone it is 4 × `.notdef` = 42.0. Noto Sans Hebrew lacks U+1F600 and U+FFFD.

## Decisions

- **Separate target.** `widgetbox::text` is a static library linking `widgetbox::core` PUBLIC and FreeType and HarfBuzz PRIVATE. Users opt in with `wb::text::install(ctx)`, which constructs a `FontSystem`, hands it to `ctx.setFontProvider`, and returns a reference. Core keeps `MonoTestFont` as the default and fallback. The root option `WIDGETBOX_TEXT` (default ON) lets core-only consumers skip the downloads.
- **HarfBuzz without FreeType integration (no `hb_ft`).** HarfBuzz is built from its single-file amalgamation `src/harfbuzz.cc` with no `HAVE_FREETYPE`, and its own OpenType font functions read the same font bytes as FreeType. Why:
  - It avoids build coupling. HarfBuzz's CMake `find_package(Freetype)` does not see a FetchContent-built FreeType.
  - It avoids HarfBuzz's CMake entirely, which upstream treats as secondary to meson.
  - Shaping advances are unhinted and identical on every platform, which fits "same look everywhere".
  FreeType is built with `FT_DISABLE_HARFBUZZ`, so the graph is acyclic.
- **FreeType load flags:** `FT_LOAD_TARGET_LIGHT | FT_LOAD_NO_BITMAP` and `FT_RENDER_MODE_NORMAL` (8-bit coverage). Light hinting is vertical-only, so HarfBuzz advances remain valid.
- **Atlas: fixed-size pages, not growth.** Each page is an R8 `pageSize × pageSize` texture (default 1024), created through `Context::createTexture` and filled with `updateTexture`. When a page is full, a new page is created. Growing a texture would change the normalized uvs of glyphs that are already queued in this frame's DrawList. A new page never touches existing ones. A `GlyphRun` therefore carries a per-glyph page id.
- **Eviction happens only at frame start.** `FontProvider::beginFrame()` is called by `Context::render()` before any painting. If `pageCount() > maxPages` (default 4), the cache is cleared, every page except the first is destroyed, and the first page is reused. Mid-frame, the page limit is soft: pages are added and nothing is evicted. A host that only calls `paintWindow` never evicts; the atlas only grows.
- **Packing:** a shelf packer with a 1 px zero border around every glyph, so the uploaded region is (w+2)×(h+2). The uv covers the inner w×h.
- **Glyph cache key:** {face index, glyph id, raster px size in 26.6 fixed point (`lround(px*64)`), subpixel x bucket}. There are **4 horizontal buckets** (quarter pixel), and `bucket = int((penX - floor(penX)) * 4)`. Vertical position is not bucketed: baselines are whole pixels. The bucket is rendered with `FT_Set_Transform` delta x = bucket × 16 (26.6).
- **Big glyphs:** `rasterPx = min(px, maxRasterPx)` (default 256). If the padded bitmap still exceeds the page, rasterPx is reduced to fit (one retry; if it still doesn't fit, the glyph emits no quad). The quad is scaled by `px / rasterPx`. Upscaled glyphs use bucket 0. Shaping clamps px to 8192.
- **Pixel snapping:** `Painter::glyphRun` rounds the run origin to physical pixels once. Glyph offsets within a run are already whole pixels (floor(penX) + bitmap_left, baseline − bitmap_top). `Painter::glyphs` rounds each quad origin, and `Painter::nineSlice` rounds its 4×4 grid lines.
- **Line metrics** come from the primary face: ascent = ceil(ascender px), descent = ceil(−descender px), lineHeight = ascent + descent + round(lineGap px). All three are integers in physical px and are returned in layout units (px / scale). Fallback faces don't change line metrics.
- **Fallback chain = family.** `addFont(family, bytes)` appends a face to that family's chain. The first face is the primary. An unknown family uses the default family, which is the first family added (`"Inter"` with the embedded fonts). Glyphs that the primary maps to `.notdef` are reshaped with the next face, recursively. A range that no face covers keeps the primary's `.notdef`.
- **Embedded families:** `"Inter"` (Regular) and `"Inter SemiBold"`. Weight selection beyond family names is deferred to theming (1e).
- **Itemization:** code points are split into script runs with `hb_unicode_script`. Common, Inherited and Unknown attach to the preceding run, or to the following one at the start. Each run is shaped with `hb_buffer_add_utf8(text, item_offset, item_length)` (clusters are byte offsets into the whole string) and `hb_buffer_guess_segment_properties`. Runs are placed left to right in logical order, and each RTL run is internally in visual order. There is no UAX #9.
- **Line breaking (shared core helper):** `\n` always ends a paragraph, and a `\r` immediately before it is dropped. With `wrap`, lines break after a run of spaces or tabs. A cluster run wider than `maxWidth` breaks at a cluster boundary, with at least one cluster per line. Trailing spaces don't count toward the line width.
- **Elide** applies per line only when `wrap` is false. A line wider than `maxWidth` keeps the longest prefix of clusters, trims trailing spaces, and appends U+2026 shaped through the family chain. If not even the ellipsis fits, only the ellipsis is emitted. `wrap` wins over `elide`.
- **Measured width** is the widest line's pen width in px, rounded up with `ceil`, then divided by scale. Height is lineCount × lineHeight.
- **Test-only fallback font:** Noto Sans Hebrew Regular (unhinted, 16.8 KB), fetched only when tests are built. Its path is passed as `WB_TEST_HEBREW_FONT`. It covers both the fallback test and the RTL test.
- **Inter source:** the release zip is the only official artifact with static TTFs. The repository has only static woff2 files, which would need brotli. FetchContent downloads the zip once per build tree, and `FETCHCONTENT_SOURCE_DIR_WB_INTER` points to a local copy for offline builds.

---

## File Structure

```
CMakeLists.txt                         + WIDGETBOX_TEXT, WIDGETBOX_USE_SYSTEM_DEPS, add_subdirectory(src/text)
cmake/WidgetBoxTextDeps.cmake          FreeType + HarfBuzz (fetched or system) → WB_FREETYPE_TARGET, WB_HARFBUZZ_TARGET
cmake/WidgetBoxEmbed.cmake             wb_embed_file(INPUT SYMBOL OUTPUT): configure-time byte-array generator
third_party/inter/OFL.txt              Inter's LICENSE.txt, verbatim
README.md                              text section, options, third-party notices (FreeType credit, HarfBuzz MIT, Inter OFL)
include/widgetbox/
  font.hpp            TextOptions, FontMetrics, GlyphRun (+pages, clusters, lineCount, elided), FontProvider v2, MonoTestFont
  detail/text_layout.hpp   wb::detail::decodeUtf8, splitParagraphs, Cluster, Line, breakLines, elideKeep
  painter.hpp         + Painter::glyphRun, snapping notes
  draw.hpp            + R8 coverage contract note
  widgets.hpp         + Label::setWrap/setElide
  text.hpp            wb::text::FontSystemOptions, ShapedGlyph, FontSystem, install, interRegular, interSemiBold
src/core/
  text_layout.cpp     detail helpers
  mono_test_font.cpp  v2 interface, wrap/elide/newlines via detail helpers
  painter.cpp, layout.cpp, widgets.cpp, backend.cpp, context.cpp   (edits)
src/text/
  CMakeLists.txt      widgetbox_text, wb_harfbuzz (amalgamation), Inter fetch + embed
  embedded_fonts.cpp  interRegular()/interSemiBold() over the generated arrays
  face.hpp/.cpp       Face: FT_Face + hb_font_t over borrowed bytes; line metrics
  shaper.hpp/.cpp     script itemization + fallback-chain shaping of one paragraph
  layout.hpp/.cpp     layoutText: paragraphs, wrap, elide → positioned glyphs in px
  glyph_atlas.hpp/.cpp  ShelfPacker, GlyphAtlas (pages in the Context registry)
  glyph_cache.hpp/.cpp  rasterize-on-miss cache keyed by {face, glyph, px26.6, bucket}
  font_system.cpp     FontSystem, install
tests/CMakeLists.txt  wb_reject_semicolon_test_names(), widgetbox_text_tests, Hebrew font fetch
tests/text/           test_main.cpp, text_support.hpp, test_embed.cpp, test_atlas.cpp, test_shaping.cpp,
                      test_text_layout.cpp, test_text_render.cpp, test_text_lifecycle.cpp
tests/core/           test_text_layout_core.cpp (new), edits to test_paint.cpp, test_painter.cpp, test_layout.cpp, test_theme.cpp
```

The `src/text/*.hpp` headers are private: they include FreeType and HarfBuzz headers. Text tests use only the public `text.hpp`, except `test_atlas.cpp`, which includes `glyph_atlas.hpp`. That header includes no third-party headers, so `src/text` is a PRIVATE include directory of the test target.

---

### Task 1: 1a do-first follow-ups

**Files:**
- Modify: `include/widgetbox/widget.hpp:31-37` (operator|), `:83` (bounds comment)
- Modify: `include/widgetbox/event.hpp:14`, `include/widgetbox/painter.hpp:12-13,28-29`, `include/widgetbox/font.hpp:11,20-21` (unit comments)
- Modify: `docs/superpowers/plans/2026-10-21-layer1a-core.md` (lines ~20, 184, 190, 275, 550, 622, 801), `docs/superpowers/specs/2026-10-21-widgetbox-design.md:133`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`
- Test: `tests/core/test_theme.cpp`

**Interfaces:**
- Produces: `template<std::integral I> constexpr std::uint8_t operator|(I a, WidgetState b)` replacing the `std::uint8_t` overload (needs `<concepts>`). `WidgetState | WidgetState` is unchanged.

- [ ] **Step 1: Write the failing test.** Add it to the existing "WidgetState flags combine…" case:

```cpp
    static_assert(std::is_same_v<decltype(1 | wb::Pressed), std::uint8_t>);
    static_assert((1 | wb::Pressed) == 3);
    int dynamicMask = 4;
    CHECK((dynamicMask | wb::Hovered) == 5);
```

- [ ] **Step 2: Verify it fails on Clang.** `cmake --build build-clang` fails with "use of overloaded operator '|' is ambiguous". On GCC it may already compile, so the Clang build is the gate.
- [ ] **Step 3: Replace the overload** with the template above. The body is `static_cast<std::uint8_t>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b))`.
- [ ] **Step 4: Fix the unit wording.** Comments only, no behaviour change:
  - `widget.hpp` `bounds()`: "layout units, window-relative".
  - `event.hpp`: "pos is window-relative: platform logical units when queued, layout units (divided by userScale) when a widget's handleEvent sees it".
  - `painter.hpp`: "All Rect inputs are layout units, multiplied by scale (dpiScale × userScale)", and "slicePx … also used as the corner sizes on dst in layout units".
  - `font.hpp`: "layout units" in place of "logical". Task 3 rewrites the rest of font.hpp.
  - In the 1a plan, replace `TextureId::None`/"0 is None" with `Invalid`. Replace "logical" for layout values with "layout units" and point to the context.hpp units block. Keep "platform logical" where it means window/event units.
  - Spec §6.5: "**layout units** (platform logical units ÷ user scale; physical pixels = layout × DPI × user scale)".
  - In the follow-ups note, append "→ 1b Task N" to each do-first and 1b item, using the task numbers in this plan.
- [ ] **Step 5: Run all core tests on both compilers.** `cmake --build build && ctest --test-dir build --output-on-failure && cmake --build build-clang && ctest --test-dir build-clang --output-on-failure` should report all tests passing with no warnings.
- [ ] **Step 6: Commit.** `fix(core): integral | WidgetState overload, layout-unit wording`

---

### Task 2: Core line-layout helpers

**Files:**
- Create: `include/widgetbox/detail/text_layout.hpp`, `src/core/text_layout.cpp` (add to `WIDGETBOX_CORE_SOURCES`)
- Test: `tests/core/test_text_layout_core.cpp`

**Interfaces:**
- Produces (namespace `wb::detail`):
  - `char32_t decodeUtf8(std::string_view s, std::size_t& i)` reads the code point at `i` and advances `i` by at least 1. An invalid, overlong, surrogate or truncated sequence yields U+FFFD and consumes exactly 1 byte.
  - `struct ByteRange { std::size_t begin, end; };` and `std::vector<ByteRange> splitParagraphs(std::string_view s)` split at `\n`, excluding a preceding `\r`. The result always has at least one range.
  - `struct Cluster { std::uint32_t byte; float advance; bool space; };` holds clusters in logical order. `space` is set for U+0020 and U+0009.
  - `struct Line { std::size_t first, last; float width; };` is a cluster index range [first, last). `width` excludes trailing spaces.
  - `std::vector<Line> breakLines(std::span<const Cluster> c, float maxWidth, bool wrap)` returns at least one line, and `{0,0,0}` for empty input. NaN or +inf `maxWidth`, or `wrap == false`, gives one line. Each line has at least one cluster.
  - `std::size_t elideKeep(std::span<const Cluster> line, float maxWidth, float ellipsisWidth)` returns the number of leading clusters to keep: the largest k whose width (trailing spaces trimmed) plus the ellipsis is at most `maxWidth`, with trailing spaces then removed from k. Returns 0 if nothing fits.

- [ ] **Step 1: Write the failing tests.** Advances are 1, and `cl("aaa bbb")` is a test helper that builds clusters with byte = index and space = (ch == ' ').

```cpp
TEST_CASE("breakLines wraps after spaces and hangs trailing spaces") {
    auto c = cl("aaa bbb ccc");
    auto l = wb::detail::breakLines(c, 7, true);
    REQUIRE(l.size() == 2);
    CHECK(l[0].first == 0); CHECK(l[0].last == 8); CHECK(l[0].width == 7);
    CHECK(l[1].first == 8); CHECK(l[1].last == 11); CHECK(l[1].width == 3);
    CHECK(wb::detail::breakLines(c, 5, true).size() == 3);
}
TEST_CASE("breakLines splits an over-long word at cluster boundaries") {
    auto l = wb::detail::breakLines(cl("aaaaaaaaaa"), 4, true);
    REQUIRE(l.size() == 3); CHECK(l[2].last - l[2].first == 2);
    CHECK(wb::detail::breakLines(cl("abc"), 0.5f, true).size() == 3);  // progress guaranteed
}
TEST_CASE("breakLines without wrap, NaN or infinite width, or no clusters gives one line") {
    CHECK(wb::detail::breakLines(cl("aaa bbb"), 2, false).size() == 1);
    CHECK(wb::detail::breakLines(cl("aaa bbb"), std::nanf(""), true).size() == 1);
    auto e = wb::detail::breakLines({}, 10, true);
    REQUIRE(e.size() == 1); CHECK(e[0].width == 0);
}
TEST_CASE("elideKeep trims trailing spaces before the ellipsis") {
    auto c = cl("Hello world");
    CHECK(wb::detail::elideKeep(c, 6, 1) == 5);
    CHECK(wb::detail::elideKeep(c, 7, 1) == 5);
    CHECK(wb::detail::elideKeep(c, 0.5f, 1) == 0);
}
TEST_CASE("decodeUtf8 replaces invalid bytes one at a time") {
    std::size_t i = 0;
    CHECK(wb::detail::decodeUtf8("\xC3\xA9", i) == U'é'); CHECK(i == 2);
    for (std::string_view bad : {"\xFF", "\xE2\x82", "\xC0\xAF", "\xED\xA0\x80"}) {
        i = 0; CHECK(wb::detail::decodeUtf8(bad, i) == U'�'); CHECK(i == 1);
    }
}
TEST_CASE("splitParagraphs splits at newlines and drops CR before LF") {
    auto p = wb::detail::splitParagraphs("a\r\nb\n");
    REQUIRE(p.size() == 3);
    CHECK((p[0].begin == 0 && p[0].end == 1)); CHECK((p[1].begin == 3 && p[1].end == 4));
    CHECK((p[2].begin == 5 && p[2].end == 5));
    CHECK(wb::detail::splitParagraphs("").size() == 1);
}
```

- [ ] **Step 2: Verify it fails.** `cmake --build build` fails because `detail/text_layout.hpp` is missing.
- [ ] **Step 3: Implement** the functions above in `src/core/text_layout.cpp`. Breaking is greedy: a line extends while the width of its non-trailing-space content stays ≤ `maxWidth`. The break point is the last space run. Without one, the line breaks before the first cluster that overflows, but only after its first cluster.
- [ ] **Step 4: Run the tests.** `./build/tests/widgetbox_core_tests -tc="*breakLines*,*elideKeep*,*decodeUtf8*,*splitParagraphs*"` should pass.
- [ ] **Step 5: Commit.** `feat(core): shared line-breaking and UTF-8 helpers`

---

### Task 3: FontProvider v2, MonoTestFont, frame hook and teardown order

**Files:**
- Modify: `include/widgetbox/font.hpp`, `src/core/mono_test_font.cpp`, `src/core/backend.cpp` (`Context::render`), `src/core/context.cpp` (`~Context`), `include/widgetbox/context.hpp` (comments), `src/core/widgets.cpp` (call sites only: pass `{}`)
- Test: `tests/core/test_text_layout_core.cpp`, `tests/core/test_paint.cpp` (update the `Wide` provider), `tests/core/test_backend.cpp`

**Interfaces:**
- Consumes: Task 2 helpers.
- Produces (`font.hpp`):
  - `struct TextOptions { float maxWidth = std::numeric_limits<float>::infinity(); bool wrap = false; bool elide = false; };` `maxWidth` is in layout units, and NaN or ≤ 0 with wrap means one cluster per line. NaN without wrap means unbounded. `elide` is ignored when `wrap` is set.
  - `struct FontMetrics { float ascent = 0, descent = 0, lineHeight = 0; };` in layout units.
  - `GlyphRun` gains these fields:
    - `std::vector<TextureId> pages`: per glyph. Empty means every glyph uses `atlas`.
    - `std::vector<std::uint32_t> clusters`: per glyph, the byte offset into the input.
    - `int lineCount = 0`
    - `bool elided = false`
    `dst` is in layout units relative to the top-left of the text box (line 0 top).
  - `FontProvider` (pure virtual except `beginFrame`):
    - `FontMetrics metrics(std::string_view family, float size, float scale)`
    - `Size measure(std::string_view utf8, std::string_view family, float size, float scale, const TextOptions&)`
    - `GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale, const TextOptions&)`
    - `virtual void beginFrame() {}`: "Called by Context::render() before painting any window. Glyph data referenced by an earlier frame may be recycled here and only here."
  - `MonoTestFont` metrics are ascent 0.8 × size, descent 0.2 × size and lineHeight 1.2 × size. Each code point advances 0.6 × size. Spaces get no quad and their advance is kept. The ellipsis is one cell. It wraps, elides and handles newlines through the Task 2 helpers. A size or scale that is non-finite or ≤ 0 gives `{0,0}` and an empty run with `lineCount == 0`. An empty string gives `{0, lineHeight}`, `lineCount == 1`.
  - `Context::render()` calls `fonts_->beginFrame()` once in its painting branch, before the first `paintWindow`.
  - `~Context` calls `fonts_.reset()` after the windows are torn down, while `textures_` is still alive. `renderer_` is already null, so a provider destructor may call `destroyTexture` safely, and the renderer is not called.

- [ ] **Step 1: Write the failing tests.**

```cpp
TEST_CASE("MonoTestFont metrics, newlines, wrap and elide") {
    wb::MonoTestFont f;  // size 10: cell 6 wide, line 12
    auto m = f.metrics("", 10, 1);
    CHECK(m.ascent == doctest::Approx(8)); CHECK(m.descent == doctest::Approx(2)); CHECK(m.lineHeight == doctest::Approx(12));
    auto nl = f.shape("ab\ncde", "", 10, 1, {});
    CHECK(nl.lineCount == 2); CHECK(nl.size.w == doctest::Approx(18)); CHECK(nl.size.h == doctest::Approx(24));
    CHECK(nl.dst.back().y == doctest::Approx(12)); CHECK(nl.clusters == std::vector<std::uint32_t>{0, 1, 3, 4, 5});
    auto w = f.measure("aaa bbb ccc", "", 10, 1, {.maxWidth = 45, .wrap = true});
    CHECK(w.w == doctest::Approx(42)); CHECK(w.h == doctest::Approx(24));
    auto e = f.shape("Hello world", "", 10, 1, {.maxWidth = 30, .elide = true});
    CHECK(e.elided); CHECK(e.dst.size() == 5); CHECK(e.size.w == doctest::Approx(30));
}
TEST_CASE("MonoTestFont degenerate sizes and empty text") {
    wb::MonoTestFont f;
    for (float s : {0.f, -3.f, std::nanf(""), INFINITY}) {
        CHECK(f.measure("x", "", s, 1, {}).w == 0);
        CHECK(f.shape("x", "", s, 1, {}).dst.empty());
    }
    CHECK(f.measure("", "", 10, 1, {}).h == doctest::Approx(12));
    CHECK(f.shape("", "", 10, 1, {}).lineCount == 1);
}
TEST_CASE("render calls the font provider's beginFrame once per frame") {
    struct Counting : wb::MonoTestFont { int frames = 0; void beginFrame() override { ++frames; } };
    wb::Context ctx; auto c = std::make_unique<Counting>(); auto* raw = c.get();
    ctx.setFontProvider(std::move(c)); ctx.createWindow({});
    ctx.render(); ctx.render();
    CHECK(raw->frames == 2);
}
TEST_CASE("a font provider may destroy its textures in its destructor during ~Context") {
    wb::test::RecordingRenderer r;
    struct Owning : wb::MonoTestFont {
        wb::Context& c; wb::TextureId t;
        explicit Owning(wb::Context& cx) : c(cx) { std::byte px[1]{}; t = c.createTexture({1, 1, wb::PixelFormat::R8}, px); }
        ~Owning() override { c.destroyTexture(t); }
    };
    {
        wb::Context ctx; ctx.setRenderer(&r);
        ctx.setFontProvider(std::make_unique<Owning>(ctx));
        r.destroyCalls = 0;
    }
    CHECK(r.destroyCalls == 0);  // ~Context never calls the renderer; ASan build must be clean
}
```

Update `Wide` in test_paint.cpp to the v2 signatures, with `metrics` returning `{8, 2, 10}`.

- [ ] **Step 2: Verify it fails.** The build fails because `TextOptions` and `metrics` are not declared.
- [ ] **Step 3: Implement** the interface, `MonoTestFont`, the `render()` hook and the `~Context` reset. `Label` passes `{}` for now (Task 5 adds options). Note the R8-and-teardown rule in the `setFontProvider` comment: "The provider may call back into this Context (textures) from its destructor."
- [ ] **Step 4: Run all core tests**, including in the ASan tree. `cmake --build build && ctest --test-dir build --output-on-failure && cmake --build build-asan && ctest --test-dir build-asan --output-on-failure` should all pass.
- [ ] **Step 5: Commit.** `feat(core): FontProvider metrics, wrap/elide options and frame hook`

---

### Task 4: Painter pixel snapping and glyph runs

**Files:**
- Modify: `include/widgetbox/painter.hpp`, `src/core/painter.cpp`, `include/widgetbox/draw.hpp` (contract note), `include/widgetbox/backend.hpp` (`PixelFormat::R8` note)
- Test: `tests/core/test_painter.cpp`, `tests/core/test_paint.cpp`

**Interfaces:**
- Consumes: `GlyphRun` (Task 3).
- Produces:
  - `void Painter::glyphRun(const GlyphRun& run, Vec2 originLayout, Color c)`. It snaps `originLayout × scale` to whole pixels once. Each glyph's px rect is `{o.x + round(d.x×s), o.y + round(d.y×s), d.w×s, d.h×s}`. Consecutive glyphs with the same page (`pages[i]`, or `atlas` when `pages` is empty) share one textured command.
  - `Painter::glyphs` now rounds each quad's origin (x0, y0) to whole pixels and keeps its size.
  - `Painter::nineSlice` rounds its four x and four y grid lines to whole pixels.
  - Note in `draw.hpp`, on `Effect`: "Textured with an R8 texture: the texel is coverage. Backends sample it as (1, 1, 1, r) × vertex color (tinting is via the vertex color). Glyph atlases are R8."

- [ ] **Step 1: Write the failing tests.**

```cpp
TEST_CASE("glyphs snap quad origins to physical pixels") {
    wb::DrawList dl; wb::Painter p(dl, 1.5f, {0,0,100,100});
    wb::Rect d[1] = {{10.3f, 5.1f, 4, 4}}, u[1] = {{0,0,1,1}};
    p.glyphs(wb::TextureId{2}, d, u, {});
    float minX = 1e9f, minY = 1e9f, maxX = 0;
    for (auto& v : dl.vertices) { minX = std::min(minX, v.pos.x); minY = std::min(minY, v.pos.y); maxX = std::max(maxX, v.pos.x); }
    CHECK(minX == 15); CHECK(minY == 8); CHECK(maxX == 21);  // round(15.45), round(7.65), 15 + 6
}
TEST_CASE("glyphRun snaps the origin once and batches by page") {
    wb::DrawList dl; wb::Painter p(dl, 1.5f, {0,0,100,100});
    wb::GlyphRun run;
    run.dst = {{0,0,4,4}, {4,0,4,4}, {8,0,4,4}}; run.uv = {{0,0,1,1}, {0,0,1,1}, {0,0,1,1}};
    run.pages = {wb::TextureId{2}, wb::TextureId{2}, wb::TextureId{3}};
    p.glyphRun(run, {10.3f, 5.1f}, {255,255,255,255});
    REQUIRE(dl.commands.size() == 2);
    CHECK(dl.commands[0].texture == wb::TextureId{2}); CHECK(dl.commands[0].indexCount == 12);
    CHECK(dl.commands[1].texture == wb::TextureId{3});
    for (auto& v : dl.vertices) { CHECK(v.pos.x == std::round(v.pos.x)); CHECK(v.pos.y == std::round(v.pos.y)); }
    float q2 = 1e9f; for (int i = 4; i < 8; ++i) q2 = std::min(q2, dl.vertices[i].pos.x);
    CHECK(q2 == 21);  // second quad starts at 15 + round(6)
}
TEST_CASE("nineSlice grid lines land on whole pixels") {
    wb::DrawList dl; wb::Painter p(dl, 1.5f, {0,0,200,200});
    p.nineSlice(wb::TextureId{7}, {0.3f, 0.3f, 33.3f, 20.1f}, wb::Insets::all(3), {32,32});
    for (auto& v : dl.vertices) { CHECK(v.pos.x == std::round(v.pos.x)); CHECK(v.pos.y == std::round(v.pos.y)); }
}
```

In test_paint.cpp, change "Label glyphs are placed in the padded content box, vertically centered" to `CHECK(minY == 42);` (41.6 snapped).

- [ ] **Step 2: Verify it fails.** `glyphRun` is undeclared.
- [ ] **Step 3: Implement.** `Label::paintContent` switches to `p.glyphRun(run, origin, color)`.
- [ ] **Step 4: Run the tests.** `ctest --test-dir build --output-on-failure` should pass, including the existing nineSlice and glyph tests.
- [ ] **Step 5: Commit.** `feat(core): pixel-snapped glyph runs and nine-slice, R8 coverage contract`

---

### Task 5: BoxLayout padding fix and Label wrap, elide and clip

**Files:**
- Modify: `src/core/layout.cpp` (`BoxLayout::measure`), `include/widgetbox/widgets.hpp`, `src/core/widgets.cpp`
- Test: `tests/core/test_layout.cpp`, `tests/core/test_paint.cpp`

**Interfaces:**
- Consumes: `TextOptions` and `GlyphRun::size` (Task 3), `Painter::glyphRun` (Task 4).
- Produces:
  - `BoxLayout::measure` passes `available` minus padding (clamped ≥ 0) to its children.
  - `Label& Label::setWrap(bool)`, `bool Label::wrap() const`, `Label& Label::setElide(bool)` and `bool Label::elide() const` all default to false and invalidate layout and paint.
  - `Label::measure(available)`: when wrap or elide is on, `maxWidth = max(0, available.w − padding.left − padding.right)`, and a non-finite `available.w` means unbounded. Elide is passed only when wrap is off.
  - `Label::paintContent` shapes with `maxWidth = content.w` when wrap or elide is on. It keeps the existing vertical centering. If `run.size.w > content.w` or `run.size.h > content.h`, it wraps the glyphs in `pushClip(bounds())`/`popClip()`. Otherwise it pushes no clip.

- [ ] **Step 1: Write the failing tests.** These use MonoTestFont at the theme's 14 px, with an 8.4 cell and a 16.8 line. The Label has no padding.

```cpp
TEST_CASE("BoxLayout measures children within its padding") {
    struct Probe : wb::Widget { wb::Size seen; wb::Size measure(wb::Size a) override { seen = a; return {}; } };
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,400}});
    auto& col = w.root().add<wb::Column>(); col.setPadding({10, 5, 10, 5});
    auto& p = col.add<Probe>();
    col.measure({110, 100});
    CHECK(p.seen.w == doctest::Approx(90)); CHECK(p.seen.h == doctest::Approx(90));
}
TEST_CASE("a wrapping Label in a padded Column wraps at the inner width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,400}});
    auto& col = w.root().add<wb::Column>(); col.setPadding({10, 0, 10, 0});
    auto& l = col.add<wb::Label>("aaa bbb ccc"); l.setWrap(true);
    CHECK(col.measure({110, 1000}).h == doctest::Approx(33.6));  // 92.4 > 90: two lines
    CHECK(l.measure({1000, 1000}).h == doctest::Approx(16.8));
}
TEST_CASE("an eliding Label measures and paints within its width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{50,100}});
    auto& l = w.root().add<wb::Label>("Hello world"); l.setElide(true);
    CHECK(l.measure({50, 100}).w <= 50);
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    auto it = std::ranges::find_if(dl.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    REQUIRE(it != dl.commands.end());
    CHECK(it->indexCount == 5 * 6);  // "Hell" + "…"
}
TEST_CASE("an overflowing Label clips to its bounds, a fitting one adds no clip") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    auto& row = w.root().add<wb::Row>();
    auto& l = row.add<wb::Label>("Hello world"); l.layout().maxSize = {50, 100};
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    auto it = std::ranges::find_if(dl.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    REQUIRE(it != dl.commands.end());
    CHECK(it->clip.w == doctest::Approx(50));
    l.setText("Hi"); ctx.update(0);
    auto& dl2 = ctx.paintWindow(w);
    auto it2 = std::ranges::find_if(dl2.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    CHECK(it2->clip.w == doctest::Approx(400));
}
```

- [ ] **Step 2: Verify it fails.** `setWrap` is undeclared, and the Probe sees 110.
- [ ] **Step 3: Implement** the changes above.
- [ ] **Step 4: Run all core tests.** `ctest --test-dir build --output-on-failure` should pass. The Button and Panel tests must not change.
- [ ] **Step 5: Commit.** `feat(core): Label wrap/elide/clip; BoxLayout measures inside padding`

---

### Task 6: `widgetbox::text` build, dependencies and embedded Inter

**Files:**
- Modify: `CMakeLists.txt`, `tests/CMakeLists.txt`, `README.md`
- Create: `cmake/WidgetBoxTextDeps.cmake`, `cmake/WidgetBoxEmbed.cmake`, `src/text/CMakeLists.txt`, `src/text/embedded_fonts.cpp`, `include/widgetbox/text.hpp`, `third_party/inter/OFL.txt`
- Test: `tests/text/test_main.cpp`, `tests/text/text_support.hpp`, `tests/text/test_embed.cpp`

**Interfaces:**
- Produces:
  - Options `WIDGETBOX_TEXT` (default ON) and `WIDGETBOX_USE_SYSTEM_DEPS` (default OFF).
  - Target `widgetbox_text`, STATIC, with alias `widgetbox::text`. It links `widgetbox::core` PUBLIC and `${WB_FREETYPE_TARGET} ${WB_HARFBUZZ_TARGET}` PRIVATE, and uses `wb_set_warnings`.
  - `namespace wb::text { std::span<const std::byte> interRegular(); std::span<const std::byte> interSemiBold(); }`
  - `wb_embed_file(INPUT <file> SYMBOL <c_identifier> OUTPUT <cpp>)` runs at configure time. It emits `namespace wb::text::detail { extern const unsigned char SYMBOL[] = {0x..,...}; extern const std::size_t SYMBOL_size = N; }` with 16 bytes per line. It is built from `file(READ … HEX)` and `string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," …)`, written to a temp file and moved with `file(COPY_FILE … ONLY_IF_DIFFERENT)`, so unchanged inputs don't trigger a rebuild.
  - Test target `widgetbox_text_tests` with compile definition `WB_TEST_HEBREW_FONT="<abs path>"` and PRIVATE include dirs `tests/core` (for `test_support.hpp`) and `src/text`. It is registered with `doctest_discover_tests(... TEST_PREFIX "text: ")` plus the backstop `add_test(NAME widgetbox_text_all ...)`.
  - `wb_reject_semicolon_test_names(<sources>)` is the existing check, refactored into a function and applied to both test source lists.
  - `text_support.hpp`: `std::vector<std::byte> wb::test::readFile(const char* path)` and `hebrewFont()`.

- [ ] **Step 1: Write the failing tests** (`test_embed.cpp`).

```cpp
TEST_CASE("embedded Inter is the pinned TrueType data") {
    auto r = wb::text::interRegular(), s = wb::text::interSemiBold();
    CHECK(r.size() == 411640); CHECK(s.size() == 419744);
    CHECK(r[0] == std::byte{0}); CHECK(r[1] == std::byte{1}); CHECK(r[2] == std::byte{0}); CHECK(r[3] == std::byte{0});
}
TEST_CASE("the Hebrew test font is available") { CHECK(wb::test::hebrewFont().size() == 16836); }
```

- [ ] **Step 2: Verify it fails.** `cmake -S . -B build` fails or `widgetbox_text_tests` doesn't exist.
- [ ] **Step 3: Write `cmake/WidgetBoxTextDeps.cmake`.**
  - **Fetched (default).** Inside `block()`:
    - Set `FT_DISABLE_ZLIB`, `FT_DISABLE_BZIP2`, `FT_DISABLE_PNG`, `FT_DISABLE_HARFBUZZ` and `FT_DISABLE_BROTLI` to ON, `SKIP_INSTALL_ALL` to ON, and `BUILD_SHARED_LIBS` to OFF.
    - `FetchContent_Declare(freetype GIT_REPOSITORY … GIT_TAG VER-2-14-3 GIT_SHALLOW TRUE SYSTEM EXCLUDE_FROM_ALL)`.
    - `FetchContent_Declare(harfbuzz GIT_REPOSITORY … GIT_TAG 14.6.0 GIT_SHALLOW TRUE SOURCE_SUBDIR wb-no-cmake)`. The nonexistent subdir means populate only.
    - Call `FetchContent_MakeAvailable` on both.
    - Add `add_library(wb_harfbuzz STATIC ${harfbuzz_SOURCE_DIR}/src/harfbuzz.cc)` with `target_include_directories(wb_harfbuzz SYSTEM PUBLIC …/src)` and `CXX_STANDARD 17`, `POSITION_INDEPENDENT_CODE ON`. Do not define `HAVE_FREETYPE`, and do not apply wb warnings.
    - Set `WB_FREETYPE_TARGET=freetype` and `WB_HARFBUZZ_TARGET=wb_harfbuzz`.
  - **System.**
    - `find_package(Freetype REQUIRED)` gives `Freetype::Freetype`.
    - For HarfBuzz, try `find_package(harfbuzz CONFIG QUIET)` first, which gives `harfbuzz::harfbuzz`. Otherwise use `find_package(PkgConfig REQUIRED)` and `pkg_check_modules(wb_hb REQUIRED IMPORTED_TARGET harfbuzz)`, which gives `PkgConfig::wb_hb`.
- [ ] **Step 4: Write `src/text/CMakeLists.txt`.**
  - `FetchContent_Declare(wb_inter URL <Inter zip> URL_HASH SHA256=9883fdd4…b11e)` and MakeAvailable.
  - Run `file(SHA256)` on both TTFs against the pinned values, with `FATAL_ERROR` on a mismatch.
  - Call `wb_embed_file` twice, with symbols `inter_regular` and `inter_semibold`, into `${CMAKE_CURRENT_BINARY_DIR}/generated/`.
  - Add the sources and the target.
  - In the root, add `if(WIDGETBOX_TEXT) include(WidgetBoxTextDeps) add_subdirectory(src/text) endif()`.
  - In `tests/CMakeLists.txt`, add `if(TARGET widgetbox_text)`: fetch `wb_noto_hebrew` (URL and SHA256 from the table), verify the TTF SHA256, then glob `text/*.cpp`, run the `;` check and build the executable.
  - Copy `${wb_inter_SOURCE_DIR}/LICENSE.txt` verbatim to `third_party/inter/OFL.txt` and check its SHA256 is `262481e8…935a`.
- [ ] **Step 5: Update the README.**
  - Add a **Text** section on `widgetbox::text`, `wb::text::install(ctx)` and the two options.
  - Add a **Third-party notices** section:
    - Inter: SIL OFL 1.1, see `third_party/inter/OFL.txt`.
    - HarfBuzz: MIT.
    - FreeType: include the credit line "Portions of this software are copyright © 2026 The FreeType Project (https://freetype.org). All rights reserved." as the FTL requires.
- [ ] **Step 6: Run the tests.**
  - `cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build --output-on-failure` should pass. The core test count must not change.
  - `cmake -S . -B build-sysdeps -G Ninja -DWIDGETBOX_USE_SYSTEM_DEPS=ON && cmake --build build-sysdeps` should build. This machine has HarfBuzz 14.6.0 and FreeType via pkg-config.
  - Add `TEST_CASE("bad;name") {}` to `test_embed.cpp`, re-run configure and expect `FATAL_ERROR`, then remove it.
- [ ] **Step 7: Commit.** `build(text): widgetbox::text with FreeType, HarfBuzz and embedded Inter`

---

### Task 7: Paged glyph atlas

**Files:**
- Create: `src/text/glyph_atlas.hpp`, `src/text/glyph_atlas.cpp`. They include no FreeType or HarfBuzz headers.
- Test: `tests/text/test_atlas.cpp`

**Interfaces:**
- Consumes: `Context::createTexture/updateTexture/destroyTexture`, `PixelFormat::R8`.
- Produces (namespace `wb::text::detail`):
  - `struct Point { int x, y; };`
  - `class ShelfPacker { explicit ShelfPacker(int size); std::optional<Point> insert(int w, int h); void reset(); };` A rect goes on the first shelf whose height is at least h and which has width room. Otherwise a new shelf of height h opens below the last one. It returns `nullopt` when nothing fits, or when w or h ≤ 0 or > size.
  - `struct AtlasSlot { TextureId page; Rect uv; };`
  - `class GlyphAtlas { GlyphAtlas(Context&, int pageSize); ~GlyphAtlas(); std::optional<AtlasSlot> add(int w, int h, std::span<const std::byte> coverage); void reset(); std::span<const TextureId> pages() const; int pageSize() const; };`
    - `add` packs (w+2)×(h+2) and uploads the zero-bordered bitmap with one `updateTexture`. The uv is the inner rect / pageSize.
    - It tries the newest page, and when that page is full it creates a page with zeroed pixels.
    - It returns `nullopt` only when the padded size exceeds the page.
    - A `w == 0` or `h == 0` glyph is not stored; the caller treats it as "no quad".
    - `reset()` destroys every page but the first and resets the packers.
    - The destructor destroys all pages.

- [ ] **Step 1: Write the failing tests.**

```cpp
TEST_CASE("ShelfPacker fills shelves left to right then opens a new shelf") {
    wb::text::detail::ShelfPacker p(64);
    CHECK(p.insert(30, 10)->x == 0);
    auto b = p.insert(30, 8); REQUIRE(b); CHECK(b->x == 30); CHECK(b->y == 0);
    auto c = p.insert(10, 12); REQUIRE(c); CHECK(c->y == 10);
    CHECK_FALSE(p.insert(70, 1)); CHECK_FALSE(p.insert(0, 5));
}
TEST_CASE("GlyphAtlas uploads through the registry and adds pages when full") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    wb::text::detail::GlyphAtlas a(ctx, 64);
    std::vector<std::byte> px(20 * 20, std::byte{255});
    auto first = a.add(20, 20, px); REQUIRE(first);
    CHECK(r.textures.at(first->page).desc.format == wb::PixelFormat::R8);
    CHECK(r.textures.at(first->page).desc.width == 64);
    CHECK(first->uv.x == doctest::Approx(1.f / 64)); CHECK(first->uv.w == doctest::Approx(20.f / 64));
    // inner texel is coverage 255, border texel is 0
    CHECK(r.textures.at(first->page).pixels[1 * 64 + 1] == std::byte{255});
    CHECK(r.textures.at(first->page).pixels[0] == std::byte{0});
    for (int i = 0; i < 9; ++i) REQUIRE(a.add(20, 20, px));  // 22x22 slots: 4 per 64x64 page
    CHECK(a.pages().size() == 3);
    CHECK(r.textures.at(first->page).pixels[1 * 64 + 1] == std::byte{255});  // earlier page untouched
    CHECK_FALSE(a.add(63, 10, std::vector<std::byte>(630)));
    auto p2 = a.pages()[1], p3 = a.pages()[2];
    a.reset();
    CHECK(a.pages().size() == 1); CHECK_FALSE(r.textures.contains(p2)); CHECK_FALSE(r.textures.contains(p3));
}
```

- [ ] **Step 2: Verify it fails.** The header is missing.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run the tests.** `./build/tests/widgetbox_text_tests -tc="*Shelf*,*GlyphAtlas*"` should pass.
- [ ] **Step 5: Commit.** `feat(text): paged R8 glyph atlas with shelf packing`

---

### Task 8: Faces, families and fallback-chain shaping

**Files:**
- Create: `src/text/face.hpp/.cpp`, `src/text/shaper.hpp/.cpp`, `src/text/font_system.cpp`
- Modify: `include/widgetbox/text.hpp`
- Test: `tests/text/test_shaping.cpp`

**Interfaces:**
- Consumes: `wb::detail::decodeUtf8` (Task 2), `FontProvider` (Task 3).
- Produces (`text.hpp`, namespace `wb::text`):
  - `struct FontSystemOptions { int pageSize = 1024; int maxPages = 4; float maxRasterPx = 256; bool embeddedInter = true; };` `pageSize` is clamped to [32, 8192], `maxPages` to ≥ 1, and `maxRasterPx` to [8, 1024].
  - `struct ShapedGlyph { int face; std::uint32_t glyph; std::uint32_t cluster; float advance, dx, dy; };`. Advances and offsets are in layout units. `face` is the index returned by `addFont`.
  - `class FontSystem final : public FontProvider` with these members:
    - `explicit FontSystem(Context& ctx, FontSystemOptions = {})`. With `embeddedInter`, it adds `"Inter"` → `interRegular()` (face 0) and `"Inter SemiBold"` → `interSemiBold()` (face 1) without copying the bytes. It must not outlive `ctx`.
    - `int addFont(std::string_view family, std::span<const std::byte> data)` copies the bytes and appends the face to `family`'s chain. It returns the face index, or −1 if FreeType or HarfBuzz rejects the data.
    - `std::vector<ShapedGlyph> shapeLine(std::string_view utf8, std::string_view family, float size, float scale)` shapes one line with no wrapping and no newline handling. The output is in visual order within each script run, with runs in logical order.
    - The `FontProvider` overrides. In this task `metrics` is complete; `measure` and `shape` come in Tasks 9 and 10.
  - Private (`face.hpp`, `shaper.hpp`):
    - `class Face { static std::unique_ptr<Face> load(FT_Library, std::span<const std::byte>); hb_font_t* hb(); FT_Face ft(); }`
    - `struct LineMetricsPx { int ascent, descent, lineHeight; }; LineMetricsPx lineMetrics(Face&, float px);`
    - `std::vector<ShapedGlyphPx> shapeParagraph(std::span<Face* const> chain, std::string_view text, std::size_t begin, std::size_t end, float px)` with `ShapedGlyphPx { int chainIndex; std::uint32_t glyph, cluster; float advance, dx, dy; }` in px.
  - Sanitizing: if `size × scale` is non-finite or ≤ 0, `shapeLine` returns empty and `metrics` returns zeros. A non-finite or ≤ 0 `scale` is treated as 1. px is clamped to 8192.

The fallback algorithm in `shapeParagraph` is not determined by the signature, so here it is:

```
shapeItem(range, i):                       // one script run, chain face i
  glyphs = HarfBuzz(chain[i], text, range) // add_utf8 with item offset/length, guess props, hb_shape
  if i is last: return glyphs
  for each maximal group G of consecutive glyphs (output order) with glyph id 0:
     sub = [min cluster in G, next larger cluster among non-G glyphs, or range.end)
     repl = shapeItem(sub, i + 1)
     if repl contains no glyph 0 → splice repl in place of G (same direction, so order holds)
     else splice repl only if it has fewer glyph-0 entries than G; otherwise keep G (primary .notdef)
```

- [ ] **Step 1: Write the failing tests.** Each starts with `wb::Context ctx; wb::text::FontSystem fs(ctx);` at size 16 and scale 1.

```cpp
TEST_CASE("Inter metrics snap to whole pixels") {
    auto m = fs.metrics("Inter", 16, 1);
    CHECK(m.ascent == 16); CHECK(m.descent == 4); CHECK(m.lineHeight == 20);
    auto m2 = fs.metrics("Inter", 16, 2);  // 32 px: 31 + 8 = 39 px
    CHECK(m2.ascent == doctest::Approx(15.5)); CHECK(m2.lineHeight == doctest::Approx(19.5));
    CHECK(fs.metrics("Inter", std::nanf(""), 1).lineHeight == 0);
}
TEST_CASE("kerning: AV advances less than A plus V") {
    auto sum = [&](std::string_view s) { float a = 0; for (auto& g : fs.shapeLine(s, "Inter", 16, 1)) a += g.advance; return a; };
    CHECK(sum("AV") == doctest::Approx(21.0));
    CHECK(sum("A") + sum("V") == doctest::Approx(22.094).epsilon(0.001));
}
TEST_CASE("Inter's contextual ligature turns -> into one glyph") {
    auto g = fs.shapeLine("->", "Inter", 16, 1);
    REQUIRE(g.size() == 1); CHECK(g[0].cluster == 0);
    CHECK(fs.shapeLine("fi", "Inter", 16, 1).size() == 2);  // Inter has no liga
}
TEST_CASE("a code point missing from every font renders the primary .notdef") {
    int heb = fs.addFont("Inter", wb::test::hebrewFont()); REQUIRE(heb == 2);
    auto g = fs.shapeLine("\xF0\x9F\x98\x80", "Inter", 16, 1);  // U+1F600
    REQUIRE(g.size() == 1); CHECK(g[0].glyph == 0); CHECK(g[0].face == 0); CHECK(g[0].advance == doctest::Approx(10.5));
}
TEST_CASE("fallback chain shapes Hebrew with the second font, right to left") {
    int heb = fs.addFont("Inter", wb::test::hebrewFont());
    auto g = fs.shapeLine("\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D", "Inter", 16, 1);  // שלום
    REQUIRE(g.size() == 4);
    std::vector<std::uint32_t> clusters; for (auto& x : g) { CHECK(x.face == heb); clusters.push_back(x.cluster); }
    CHECK(clusters == std::vector<std::uint32_t>{6, 4, 2, 0});
}
TEST_CASE("script runs: Latin then Hebrew keep logical run order") {
    fs.addFont("Inter", wb::test::hebrewFont());
    auto g = fs.shapeLine("abc\xD7\xA9\xD7\x9C", "Inter", 16, 1);
    REQUIRE(g.size() == 5);
    CHECK(g[0].cluster == 0); CHECK(g[2].cluster == 2); CHECK(g[3].cluster == 5); CHECK(g[4].cluster == 3);
}
TEST_CASE("invalid UTF-8 shapes as replacement glyphs without crashing") {
    auto g = fs.shapeLine("\xFF" "A", "Inter", 16, 1);
    REQUIRE(g.size() == 2); CHECK(g[0].cluster == 0); CHECK(g[1].cluster == 1); CHECK(g[0].glyph == 0);
    CHECK(fs.shapeLine("A\xE2\x82", "Inter", 16, 1).size() == 3);  // each invalid byte is its own U+FFFD
}
TEST_CASE("unknown family uses the default; bad font data is rejected; no fonts is harmless") {
    CHECK(fs.shapeLine("A", "NoSuchFamily", 16, 1).size() == 1);
    std::byte junk[10]{};
    CHECK(fs.addFont("X", junk) == -1);
    wb::text::FontSystem empty(ctx, {.embeddedInter = false});
    CHECK(empty.shapeLine("A", "Inter", 16, 1).empty());
    CHECK(empty.metrics("Inter", 16, 1).lineHeight == 0);
}
```

- [ ] **Step 2: Verify it fails.** `FontSystem` is undeclared.
- [ ] **Step 3: Implement.**
  - `Face::load` uses `FT_New_Memory_Face` and `hb_blob_create(..., HB_MEMORY_MODE_READONLY)`, `hb_face_create`, `hb_font_create`.
  - Per call, `hb_font_set_scale(font, lround(px*64), lround(px*64))`, and positions are divided by 64.
  - `lineMetrics` uses `hb_font_get_h_extents`, rounded as in Decisions.
  - Itemization is as in Decisions.
  - Families are a `std::map<std::string, std::vector<int>, std::less<>>`.
  - For `measure` and `shape`, return `{}` until Tasks 9 and 10.
- [ ] **Step 4: Run the tests.** `./build/tests/widgetbox_text_tests -tc="*metrics*,*kerning*,*ligature*,*notdef*,*fallback*,*script*,*UTF-8*,*family*"` should pass.
- [ ] **Step 5: Commit.** `feat(text): HarfBuzz shaping with script runs and font fallback chains`

---

### Task 9: Text layout and measure

**Files:**
- Create: `src/text/layout.hpp/.cpp`
- Modify: `src/text/font_system.cpp`
- Test: `tests/text/test_text_layout.cpp`

**Interfaces:**
- Consumes: `shapeParagraph` and `lineMetrics` (Task 8), and `splitParagraphs`, `breakLines` and `elideKeep` (Task 2).
- Produces (private):
  - `struct PlacedGlyph { int chainIndex; std::uint32_t glyph, cluster; float x; int baseline; float dy; };`. `x` is the pen x plus dx in px, possibly fractional. `baseline` is the whole-px y of the line's baseline from the text top.
  - `struct TextLayoutPx { std::vector<PlacedGlyph> glyphs; float width = 0; int lineCount = 0; bool elided = false; LineMetricsPx metrics{}; };`
  - `TextLayoutPx layoutText(std::span<Face* const> chain, std::string_view utf8, float px, float maxWidthPx, bool wrap, bool elide)`. It shapes each paragraph and builds `Cluster`s in logical order: per cluster byte, the advance is the sum of the advances of its glyphs, and `space` is set for ' ' or '\t'. It breaks lines and emits each line's glyphs whose cluster lies in the line's byte range, in shaped order, with pen x restarting at 0. Line k's baseline is k × lineHeight + ascent. When it elides, it keeps `elideKeep` clusters and appends the glyphs of `shapeParagraph("…")`. The ellipsis cluster is the byte offset of the first cluster that is not drawn.
  - `FontSystem::measure` returns `{ceil(width)/scale, lineCount × lineHeight / scale}`. Its `maxWidthPx = opts.maxWidth × scale`. The degenerate rules are as in Task 8. Empty text gives `{0, lineHeight}`.

- [ ] **Step 1: Write the failing tests.** These use size 16, scale 1, family "Inter" and `fs` as in Task 8.

```cpp
TEST_CASE("measure: single line, kerning, empty text and degenerate sizes") {
    CHECK(fs.measure("AV", "Inter", 16, 1, {}).w == 21);
    CHECK(fs.measure("A", "Inter", 16, 1, {}).w == 12);
    CHECK(fs.measure("Hello", "Inter", 16, 1, {}).h == 20);
    auto e = fs.measure("", "Inter", 16, 1, {}); CHECK(e.w == 0); CHECK(e.h == 20);
    for (float s : {0.f, -1.f, std::nanf(""), INFINITY}) { auto m = fs.measure("Hi", "Inter", s, 1, {}); CHECK(m.w == 0); CHECK(m.h == 0); }
    CHECK(fs.measure("\xFF" "A", "Inter", 16, 1, {}).w == 22);  // .notdef 10.5 + A 11.047
}
TEST_CASE("measure wraps at maxWidth and honours newlines") {
    auto two = fs.measure("aaaa bbbb cccc", "Inter", 16, 1, {.maxWidth = 80, .wrap = true});
    CHECK(two.w == 80); CHECK(two.h == 40);
    auto three = fs.measure("aaaa bbbb cccc", "Inter", 16, 1, {.maxWidth = 50, .wrap = true});
    CHECK(three.w == 40); CHECK(three.h == 60);
    CHECK(fs.measure("aaaaaaaaaa", "Inter", 16, 1, {.maxWidth = 40, .wrap = true}).h == 60);  // 4 + 4 + 2
    CHECK(fs.measure("a\nb", "Inter", 16, 1, {}).h == 40);
    CHECK(fs.measure("a\n", "Inter", 16, 1, {}).h == 40);
}
TEST_CASE("measure elides a single line to fit") {
    auto m = fs.measure("Hello world", "Inter", 16, 1, {.maxWidth = 60, .elide = true});
    CHECK(m.w == 53);  // "Hello" 38.56 + "…" 13.83, trailing space trimmed
    CHECK(fs.measure("Hello", "Inter", 16, 1, {.maxWidth = 60, .elide = true}).w == 39);
    CHECK(fs.measure("Hello world", "Inter", 16, 1, {.maxWidth = 60, .wrap = true, .elide = true}).h == 40);  // wrap wins
}
TEST_CASE("measure scales with userScale and dpi in layout units") {
    auto m = fs.measure("Hello", "Inter", 16, 2, {});
    CHECK(m.h == doctest::Approx(19.5));  // 39 px / 2
    CHECK(m.w == doctest::Approx(39));    // ceil(77.125 px) / 2
}
TEST_CASE("huge sizes clamp instead of overflowing") {
    auto m = fs.measure("A", "Inter", 1e9f, 1, {});
    CHECK(std::isfinite(m.w)); CHECK(m.w > 0); CHECK(m.w < 8192);
}
TEST_CASE("fallback measure matches the covering font") {
    wb::text::FontSystem hebOnly(ctx, {.embeddedInter = false}); hebOnly.addFont("H", wb::test::hebrewFont());
    fs.addFont("Inter", wb::test::hebrewFont());
    std::string_view shalom = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";
    CHECK(fs.measure(shalom, "Inter", 16, 1, {}).w == hebOnly.measure(shalom, "H", 16, 1, {}).w);
    CHECK(fs.measure(shalom, "Inter", 16, 1, {}).w == 36);
}
```

- [ ] **Step 2: Verify it fails.** `measure` returns `{}`.
- [ ] **Step 3: Implement** `layoutText` and `measure`.
- [ ] **Step 4: Run the tests.** `./build/tests/widgetbox_text_tests -tc="*measure*,*huge*"` should pass.
- [ ] **Step 5: Commit.** `feat(text): paragraph layout with wrapping, newlines and ellipsis`

---

### Task 10: Rasterization, GlyphRun, install and Label end-to-end

**Files:**
- Create: `src/text/glyph_cache.hpp/.cpp`
- Modify: `src/text/font_system.cpp`, `include/widgetbox/text.hpp`, `tests/text/text_support.hpp` (helpers)
- Test: `tests/text/test_text_render.cpp`

**Interfaces:**
- Consumes: `GlyphAtlas` (Task 7), `layoutText` (Task 9), `Painter::glyphRun` (Task 4), `Label` (Task 5).
- Produces:
  - Private: `struct GlyphKey { int face; std::uint32_t glyph; std::uint32_t px26; std::uint8_t bucket; }` (hashable).
  - Private: `struct CachedGlyph { std::optional<AtlasSlot> slot; int left, top, w, h; float rasterPx; }`. `slot` is empty for a blank glyph or one that cannot fit.
  - Private: `class GlyphCache { GlyphCache(GlyphAtlas&); const CachedGlyph& get(Face&, int faceIndex, std::uint32_t glyph, float px, int bucket, float maxRasterPx); void clear(); std::size_t size() const; }`
  - `FontSystem::shape` builds one quad per glyph with a slot, using `k = px / rasterPx`:
    - `dst = {(floor(x) + left·k)/scale, (baseline + dy − top·k)/scale, w·k/scale, h·k/scale}`
    - `uv = slot.uv` and `pages[i] = slot.page`, with `atlas = pages.front()` (or Invalid when there are none). `effect` is Textured.
    - `clusters[i]` is the glyph's cluster. `size` is the same as `measure`, and `lineCount` and `elided` come from the layout.
    - `dy` is rounded so that k == 1 offsets stay whole pixels.
  - `std::size_t FontSystem::pageCount() const`, `std::span<const TextureId> FontSystem::pages() const`, `std::size_t FontSystem::cachedGlyphCount() const`.
  - `FontSystem& install(Context& ctx, FontSystemOptions opts = {})`.

- [ ] **Step 1: Write the failing tests.**

```cpp
TEST_CASE("install renders a Label through the atlas in the registry") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto& w = ctx.createWindow({.size{400,100}});
    auto& l = w.root().add<wb::Label>("Hello");
    ctx.update(0); ctx.render();
    REQUIRE(fs.pageCount() == 1);
    auto page = fs.pages()[0];
    CHECK(r.textures.at(page).desc.format == wb::PixelFormat::R8);
    CHECK(r.textures.at(page).desc.width == 1024);
    auto& dl = r.renderCalls.back()[0].drawList;
    auto it = std::ranges::find_if(dl.commands, [&](auto& c){ return c.texture == page; });
    REQUIRE(it != dl.commands.end());
    CHECK(it->indexCount == 5 * 6);
    CHECK(dl.vertices[dl.indices[it->indexOffset]].color == l.style().foreground.packABGR());
    CHECK(fs.cachedGlyphCount() == 5);  // 14 px pen x 0, 10.41, 18.56, 21.95, 25.34: the two l's fall in buckets 2 and 3
}
TEST_CASE("shape: quads carry coverage, clusters and the ligature") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx);
    auto run = fs.shape("H", "Inter", 16, 1, {});
    REQUIRE(run.dst.size() == 1);
    CHECK(wb::test::coverageAt(r, run.pages[0], run.uv[0], 1024) > 0);
    CHECK(fs.shape("->", "Inter", 16, 1, {}).dst.size() == 1);
    CHECK(fs.shape("a b", "Inter", 16, 1, {}).clusters == std::vector<std::uint32_t>{0, 2});  // space: no quad
}
TEST_CASE("RTL glyphs are laid out left to right in visual order") {
    wb::Context ctx; wb::text::FontSystem fs(ctx); fs.addFont("Inter", wb::test::hebrewFont());
    auto run = fs.shape("\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D", "Inter", 16, 1, {});
    CHECK(run.clusters == std::vector<std::uint32_t>{6, 4, 2, 0});
    for (std::size_t i = 1; i < run.dst.size(); ++i) CHECK(run.dst[i].x > run.dst[i - 1].x);
}
TEST_CASE("glyph quads are pixel-snapped at fractional positions and scales") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto& w = ctx.createWindow({.size{400,100}, .dpiScale = 1.5f});
    auto& cv = w.root().add<wb::Canvas>();
    auto& l = cv.add<wb::Label>("Snap me"); l.layout().offsets = {10.3f, 5.2f, 0, 0};
    ctx.update(0); ctx.render();
    auto& dl = r.renderCalls.back()[0].drawList;
    for (auto& c : dl.commands) if (c.texture == fs.pages()[0])
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            auto& p = dl.vertices[dl.indices[c.indexOffset + i]].pos;
            CHECK(p.x == std::round(p.x)); CHECK(p.y == std::round(p.y));
        }
}
TEST_CASE("enormous sizes rasterize small, fit one page and scale the quad") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx, {.pageSize = 64});
    auto run = fs.shape("H", "Inter", 200, 1, {});
    REQUIRE(run.dst.size() == 1);
    CHECK(fs.pageCount() == 1);
    CHECK(run.dst[0].h == doctest::Approx(145.5).epsilon(0.03));  // cap height 1490/2048 em
    for (auto& [id, t] : r.textures) CHECK(t.desc.width <= 64);
    CHECK(fs.shape("H", "Inter", std::nanf(""), 1, {}).dst.empty());
    CHECK(fs.shape("", "Inter", 16, 1, {}).lineCount == 1);
}
TEST_CASE("wrapped and elided runs report lines and the ellipsis") {
    wb::Context ctx; wb::text::FontSystem fs(ctx);
    auto e = fs.shape("Hello world", "Inter", 16, 1, {.maxWidth = 60, .elide = true});
    CHECK(e.elided); CHECK(e.dst.size() == 6); CHECK(e.clusters.back() == 5);
    auto w = fs.shape("aaaa bbbb cccc", "Inter", 16, 1, {.maxWidth = 50, .wrap = true});
    CHECK(w.lineCount == 3); CHECK(w.dst.back().y > 40);
}
```

The 145.5 is verified: Inter's "H" outline spans y 0..1490 (`OS/2.sCapHeight` 1490), and 1490 / 2048 × 200 = 145.5. The 3 % tolerance absorbs the anti-aliased edge rows and the rounding of the reduced raster size.

Add these helpers to `tests/text/text_support.hpp` (Task 11 uses them too). Each one reads `r.textures.at(page).pixels`:
- `std::vector<std::byte> texelsIn(const RecordingRenderer&, TextureId page, Rect uv, int pageSize)` copies the bytes inside the uv rect.
- `int coverageAt(const RecordingRenderer&, TextureId page, Rect uv, int pageSize)` returns the max byte in the uv rect, or 0 if the page is missing.
- `float glyphQuadHeight(const RecordingRenderer&, const wb::text::FontSystem&)` returns the px height of the first quad on `fs.pages()[0]` in the last frame of window 0.

- [ ] **Step 2: Verify it fails.** `install` is undeclared, and `shape` returns `{}`.
- [ ] **Step 3: Implement.**
  - Rasterize a cache miss with `FT_Set_Char_Size(ft, 0, lround(rasterPx*64), 72, 72)`, `FT_Set_Transform(ft, nullptr, &{bucket*16, 0})`, then `FT_Load_Glyph(…, FT_LOAD_TARGET_LIGHT | FT_LOAD_NO_BITMAP)` and `FT_Render_Glyph(…, FT_RENDER_MODE_NORMAL)`.
  - Copy the bitmap rows, which have pitch `bitmap.pitch`, into a tight w×h buffer, then call `atlas.add`.
  - If `add` returns `nullopt`, retry once with `rasterPx *= (pageSize - 2) / max(w + 2, h + 2)`.
  - Reset the transform after each glyph.
- [ ] **Step 4: Run all tests.** `ctest --test-dir build --output-on-failure` should pass.
- [ ] **Step 5: Commit.** `feat(text): rasterized glyph runs, install(), Label renders Inter`

---

### Task 11: Atlas lifecycle: frame eviction, scale changes, suspend/resume, teardown

**Files:**
- Modify: `src/text/font_system.cpp` (`beginFrame`, destructor), `include/widgetbox/text.hpp` (lifecycle comments and a "Deferred" block), `docs/superpowers/notes/2026-10-21-layer1a-followups.md`
- Test: `tests/text/test_text_lifecycle.cpp`

**Interfaces:**
- Consumes: `FontProvider::beginFrame` and `~Context` order (Task 3), `GlyphAtlas::reset` (Task 7), `GlyphCache::clear` (Task 10).
- Produces:
  - `FontSystem::beginFrame()`: if `pageCount() > maxPages`, it clears the cache and resets the atlas. Otherwise it does nothing.
  - `~FontSystem` destroys its pages through the Context (via `~GlyphAtlas`), then the HarfBuzz and FreeType objects.

- [ ] **Step 1: Write the failing tests.**

```cpp
TEST_CASE("atlas churn mid-frame never disturbs glyphs already queued") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx, {.pageSize = 64, .maxPages = 1});
    auto a = fs.shape("ABCDEFGH", "Inter", 24, 1, {});
    std::vector<std::vector<std::byte>> before;  // the bytes inside each of a's uv rects
    for (std::size_t i = 0; i < a.dst.size(); ++i) before.push_back(texelsIn(r, a.pages[i], a.uv[i], 64));
    fs.shape("IJKLMNOPQRSTUVWXYZ", "Inter", 24, 1, {});
    CHECK(fs.pageCount() > 1);  // soft limit: grew mid-frame
    for (std::size_t i = 0; i < a.dst.size(); ++i) CHECK(texelsIn(r, a.pages[i], a.uv[i], 64) == before[i]);
    auto extra = std::vector<wb::TextureId>(fs.pages().begin() + 1, fs.pages().end());
    fs.beginFrame();
    CHECK(fs.pageCount() == 1); CHECK(fs.cachedGlyphCount() == 0);
    for (auto id : extra) CHECK_FALSE(r.textures.contains(id));
    CHECK(fs.shape("A", "Inter", 24, 1, {}).dst.size() == 1);
}
TEST_CASE("render evicts only at frame start, and a frame under budget keeps the cache") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto& w = ctx.createWindow({.size{400,100}}); w.root().add<wb::Label>("Hello");
    ctx.update(0); ctx.render(); auto n = fs.cachedGlyphCount();
    ctx.render();
    CHECK(fs.cachedGlyphCount() == n); CHECK(fs.pageCount() == 1);
}
TEST_CASE("a dpi change re-rasterizes glyphs at the new pixel size") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto& w = ctx.createWindow({.size{400,100}}); w.root().add<wb::Label>("H");
    ctx.update(0); ctx.render(); float h1 = glyphQuadHeight(r, fs);
    w.setDpiScale(2); ctx.update(0); ctx.render(); float h2 = glyphQuadHeight(r, fs);
    CHECK(fs.cachedGlyphCount() == 2);
    CHECK(h2 >= 2 * h1 - 2); CHECK(h2 <= 2 * h1 + 2);
    ctx.setUserScale(1.5f); ctx.update(0); ctx.render();
    CHECK(fs.cachedGlyphCount() == 3);
}
TEST_CASE("glyphs added while suspended reach the renderer on resume, and survive device loss") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx);
    fs.shape("A", "Inter", 16, 1, {});
    ctx.suspend(); int updates = r.updateCalls;
    auto q = fs.shape("Q", "Inter", 16, 1, {});
    CHECK(r.updateCalls == updates);
    ctx.resume();
    CHECK(coverageAt(r, q.pages[0], q.uv[0], 1024) > 0);
    ctx.deviceLost(); r.textures.clear(); ctx.resume();
    CHECK(coverageAt(r, q.pages[0], q.uv[0], 1024) > 0);
}
TEST_CASE("replacing or destroying the FontSystem frees its pages without touching a dead renderer") {
    wb::test::RecordingRenderer r;
    {
        wb::Context ctx; ctx.setRenderer(&r);
        auto& fs = wb::text::install(ctx); fs.shape("A", "Inter", 16, 1, {});
        auto page = fs.pages()[0];
        ctx.setFontProvider(nullptr);
        CHECK_FALSE(r.textures.contains(page));
        wb::text::install(ctx).shape("B", "Inter", 16, 1, {});
        r.destroyCalls = 0;
    }
    CHECK(r.destroyCalls == 0);
}
```

`texelsIn`, `coverageAt` and `glyphQuadHeight` are the Task 10 helpers in `text_support.hpp`, in namespace `wb::test`; the snippets omit the qualifier.

- [ ] **Step 2: Verify it fails.** `beginFrame` is a no-op, so the eviction assertions fail.
- [ ] **Step 3: Implement** `beginFrame` and the destructor order, and document these points in `text.hpp`:
  - eviction happens only at frame start
  - the page limit is soft within a frame
  - the FontSystem must not outlive its Context
  - hosts that only call `paintWindow` never evict
  - the deferred list from Global Constraints
- [ ] **Step 4: Run all tests in the normal and ASan builds.** `cmake --build build && ctest --test-dir build --output-on-failure && cmake --build build-asan && ctest --test-dir build-asan --output-on-failure` should all pass. Also build `build-clang`.
- [ ] **Step 5: Record the deferred items** in the follow-ups note under a new "Deferred from 1b" heading:
  - UAX #9 bidi
  - SDF/MSDF for scalable game UI (Layer 3)
  - UAX #14 line breaking
  - color emoji
  - font weights and styles via theme (1e)
  - a shaped-run cache (Layer 2 performance)
  - `nineSlice` atlas sub-regions, still listed under 1e
  - per-glyph `updateTexture` calls, which a backend may want batched (1c)
- [ ] **Step 6: Commit.** `feat(text): frame-start atlas eviction and lifecycle safety`
