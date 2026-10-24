# WidgetBox Layer 1e-2: Theme Files, Hot Reload, Images and the Theme Switcher Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Themes can be written as small CSS-like text files, with selectors, parts, states, token references, relative mixes, nine-slice images and fonts. Saving such a file updates the running app. The core decodes PNG, JPEG and SVG for skins and `Image`. The theme switcher example runs from theme files and shows every Layer 1 widget.

**Architecture:**
- **Parsing:** `wb::parseTheme` is a pure, locale-free parser in `widgetbox::core`. It turns text into a `Theme` and diagnostics with file, line and column. It reads imports and images only through callbacks, so it needs no OS code.
- **Hot reload:** `wb::ThemeFile` owns one live `Theme` object and the textures its skins use. It polls the content of every file it read on a Context timer and applies a change with `Theme::assign` (1e-1), so every widget that uses the theme re-resolves.
- **Images:** vendored `stb_image` and `nanosvg` are compiled privately into core.
- **App:** `wb::App::loadTheme` wires SDL file reading (Android assets, the iOS bundle), FontSystem fonts and logging. Watching is off on phones.

**Tech Stack:** C++26 mode (common subset), CMake >= 3.30, doctest 2.4.12, SDL 3.4.18, stb_image 2.30, nanosvg (pinned commit below).

**Spec:** `docs/superpowers/specs/2026-10-21-widgetbox-design.md`.
- §6.7 item 3: skinning with images; stb_image and nanosvg; a host loader callback; headless loading.
- §6.7 item 4: theme files with hot reload; a CSS-like syntax with `Button`, `Button.danger`, `Button:hover` and token references.
- §6.7 item 5: scoped themes.
- §7 Layer 1: the theme switcher example.
- §8: the theming guide.

This is **Layer 1e-2**. It requires **1e-1** (`2026-10-23-layer1e-widgets.md`) to be merged first: `ColorMix`, `FocusRing`, `Style::fontFamily`, `Selector::part`, `Theme::assign`/`generation`, `NineSlice::region` and every widget.

## Global Constraints

- C++26 mode, restricted to what GCC, Clang, MSVC, Apple Clang and NDK Clang all support. No floating-point `std::to_chars`/`from_chars`, `std::format`/`std::print`, `std::filesystem`, `std::atomic::wait`, `std::barrier`/`std::latch` or `std::expected`, anywhere in library code (iOS 15 availability).
- **Number parsing is hand-written and locale-free.** No `strtod`, `atof`, `std::stof` or stream extraction of floats. Paths are joined as strings (`/` and `\` both separate; `X:` and a leading separator mark an absolute path).
- MIT licence. The new dependencies are stb_image (public domain or MIT, the user's choice) and nanosvg (zlib). Both are vendored with their notices, and both are private to core: no public header includes them.
- `widgetbox::core` stays free of SDL, GPU and OS code. It reads files only through `std::ifstream` (the default reader) or a caller's callback.
- Public headers are pure ASCII. Warnings-clean: `-Wall -Wextra -Wpedantic -Werror`, NDK Clang included. The vendored headers are included through a `SYSTEM PRIVATE` include directory (their implementation code is in the header, so `SYSTEM` silences it too).
- Tests use doctest, with prefixes core none, `sdl3: ` and `gpu: `, and names without `;`. The GPU test uses `offscreen`, `LABELS gpu`, `RESOURCE_LOCK gpu` and `SKIP_RETURN_CODE 77`.
- No task runs anything on an Android device or emulator.

## Review Focus

1. **The editor saves non-atomically** (truncate, then write). A half-written file must never be applied. Test: Task 3, "a change is applied only after it is stable for one poll".
2. **A typo while the app runs.** The previous theme stays, and the error is reported once, as `file:line:column`, not on every poll. Test: Task 3, "a broken edit keeps the previous theme and reports once".
3. **A theme file from a Windows editor:** a UTF-8 BOM, CRLF line endings and tabs. Test: Task 1, "a BOM, CRLF line endings and tabs parse".
4. **An import cycle, a missing import or a missing image.** Each gives a diagnostic, never a hang or a crash. Tests: Task 1, "an import cycle is an error, not a hang"; Task 3, "a missing image keeps the previous theme".
5. **The host app runs under a decimal-comma locale** (`de_DE`). `1.5` still parses as one and a half. Test: Task 1, "numbers parse the same under a decimal-comma C locale".

---

## Pinned external inputs (verified on 2026-10-23 during planning)

| What | Pin |
|---|---|
| stb_image | `https://raw.githubusercontent.com/nothings/stb/013ac3beddff3dbffafd5177e7972067cd2b5083/stb_image.h` (v2.30, the file's last change, 2024-05-31). 283010 bytes, SHA256 `594c2fe35d49488b4382dbfaec8f98366defca819d916ac95becf3e75f4200b3`. Vendored as `third_party/stb/stb_image.h`. The licence (public domain, or MIT) is the file's tail. |
| nanosvg | commit `239e102ec2c691f2902e20ace2ed36ee4a35cfe6` (2026-07-09), from `https://raw.githubusercontent.com/memononen/nanosvg/<commit>/`: `src/nanosvg.h` 88980 bytes SHA256 `e34fd5d084be106cea972d19ce5d27fd96d17ba89f8d06bdceee058420c8b2b0`; `src/nanosvgrast.h` 39398 bytes SHA256 `79a9c5f4db19debf9f3a648a1589e96d92854f245a5cb4f3d823f263785234d8`; `LICENSE.txt` (zlib) 880 bytes SHA256 `e82bc3dd03400aecabe12201219ba14750dbc4b36faab58663a7a6068548d372`. Vendored in `third_party/nanosvg/`. |

## Decisions

- **Theme-file grammar** (the spec leaves the exact grammar to the builder). The extension is `.wbtheme`, and the text is UTF-8 (a leading BOM is skipped).
  - **Lexical:**
    - Whitespace is space, tab, CR and LF. Comments are `/* ... */` and `// ...` to the end of the line.
    - An identifier is `[A-Za-z_][A-Za-z0-9_-]*`. A number is `-?[0-9]+(\.[0-9]+)?`, with no exponent and no units: every length is layout units. A percent is a number followed by `%`.
    - A colour is `#RGB`, `#RGBA`, `#RRGGBB`, `#RRGGBBAA`, `white`, `black` or `transparent`.
    - **Colour functions**, usable anywhere a colour is, `@tokens` included:
      - `mix(a, b, p%)` is `lerp(a, b, p / 100)`.
      - `alpha(c, p%)` is `c` with its alpha **replaced** by `round(p / 100 * 255)` (half away from zero). So `alpha($text-muted, 50%)` has alpha 0x80, `70%` gives 0xB3 and `20%` gives 0x33, which are exactly the 1e-1 built-in alphas.
    - A percent converts to a float as `float(n) / 100.0f`, where n is the parsed number. Division is correctly rounded, so `6%` equals the C++ literal `0.06f`, and `12%` equals `0.12f`.
    - A string is `"..."` with the escapes `\"` and `\\`.
  - **Statements**, in file order:
    ```
    @base dark | light | none;          first statement of the root file only
    @tokens { name: value; ... }        known names set ThemeTokens; others are custom variables
    @import "relative/or/absolute.wbtheme";   inlined at this position; cycles and depth > 16 are errors
    @font "Family Name" "path.ttf";     registered through ThemeFileOptions::loadFont
    selector-list { property: value; ... }    the ';' before '}' is optional
    ```
  - **Selectors:** `Type`, `.tag`, `Type.tag`, `*`, each optionally followed by `::part` and then any number of `:state`. The states are `hover`, `pressed`, `focus`, `disabled` and `checked`, mapping to the WidgetState bits. A comma separates a selector list. Specificity and tie order are `Selector`'s (1a), in file order.
  - **Tokens and references:**
    - `$name` refers to a token defined earlier, in the same file or an import already inlined. An unknown name is an error.
    - **Known tokens:**
      - Colours: `background`, `surface`, `surface-raised`, `primary`, `on-primary`, `text`, `text-muted`, `border`, `focus-ring`, `danger`.
      - Numbers: `radius-sm`, `radius-md`, `radius-lg`, `spacing-unit`, `border-width`, `font-size`, `transition`.
      - String: `font-family`.
      - Shadows (`x y blur colour`): `elevation-1`, `elevation-2`.
      - `light: true | false` (`ThemeTokens::isLight`).
    - A custom token keeps the type of its literal: colour, number, percent, string, shadow or identifier.
  - **Properties:**

    | Property | Value | Style field |
    |---|---|---|
    | `background`, `color`, `border-color` | colour, `mix(c1, c2, p%)` (absolute), `alpha(c, p%)` (absolute), or `mix(c, p%)` (relative: `backgroundMix`/`foregroundMix`/`borderMix`) | background / foreground / border |
    | `border-width`, `radius`, `font-size` | number | borderWidth / radius / fontSize |
    | `transition` | number (seconds) | transitionSeconds |
    | `padding` | 1, 2 or 4 numbers in CSS order (top right bottom left) | padding (converted to `Insets{left, top, right, bottom}`) |
    | `shadow` | `none`, `x y blur colour`, or a shadow token | shadow / clearShadow |
    | `skin` | `none` or `nine-slice(image("path"[, x, y, w, h]), slices)` with 1, 2 or 4 slice numbers in CSS order | skin / clearSkin (`region` from x y w h) |
    | `font-family` | string | fontFamily |
    | `focus-ring` | `none` or `width offset colour` | focusRing (`none` is a transparent colour) |

  - **`@base`:**
    - The tokens start from `darkTokens()` (`dark` or `none`) or `lightTokens()` (`light`).
    - With `dark` or `light`, the built-in rules are generated by `themes::fromTokens` from the *final* tokens and placed before the file's rules, so `@tokens { primary: #E0457B; }` recolours every built-in widget.
    - With no `@base`, the effect is `none`. An `@base` in an import, or after another statement, is an error.
  - **Diagnostics:** `{severity, file, line, column, message}`. Lines and columns are 1-based, and columns count bytes.
    - An unknown property is a Warning, and the declaration is skipped.
    - Everything else is an Error: syntax, unknown state, at-rule, token or `@base` value; wrong value type or count; a relative mix in `@tokens`; an image without a resolver; an import or image that cannot be read; an import cycle.
    - After an Error the parser skips to the next `}` and continues. It stops collecting after 50 diagnostics.
    - `ok()` means no Error. A result that is not ok has no theme.
- **Hot reload hooks into Context timers by polling content, not mtimes.**
  - Every `pollSeconds` (default 0.25), `ThemeFile` re-reads each file it read: the root, its imports and its images. It hashes the bytes with FNV-1a 64; a missing file has its own sentinel.
  - A changed set of hashes is applied only once the **same** set has been seen on two consecutive polls, so a truncated, half-saved file is never applied. A change shows 0.25 to 0.5 s after the save.
  - Polling needs no OS watcher and no `std::filesystem`, and works the same on every desktop. The poll timer also wakes the standalone loop (1c timer seam), which is acceptable because watching is a development feature.
  - **Phones have no hot reload:** `App::loadTheme` turns `watch` off when `mobile()`. Files are read through `SDL_LoadFile`, which reads Android APK assets and iOS bundle resources by relative path. Putting theme files into the APK or bundle is left to the app; `wb_add_app` `ASSETS` is Layer 4 packaging.
- **Reload semantics.**
  - `ThemeFile::theme()` returns one `std::shared_ptr<Theme>` for the ThemeFile's whole life. A successful reload calls `assign` on it, so `ctx.setTheme(file.theme())` and any scoped `setTheme` follow the file.
  - A failed reload keeps the previous content, sets `ok()` false, and reports through `onDiagnostics` once per distinct failing content.
  - If the very first parse fails, the theme holds `themes::dark()`'s content, so the app still runs while the file is being fixed.
- **Textures and fonts.**
  - ThemeFile owns the textures its skins use. A successful reload creates the new set and destroys the old set after `assign`, deferred to the next `Context::update()` (a zero-delay timer), so a frame painted or prepared before the widgets re-resolve never draws a destroyed texture. A failed reload destroys the textures it just created.
  - SVG skins are rasterised at 1 px per layout unit. DPI-aware re-rasterising is Layer 3, with SDF.
  - Fonts are registered once per (family, path) for a ThemeFile's life. A changed font file gives a Warning ("font files are not reloaded; restart to apply"), because `FontSystem::addFont` only appends to a chain.
  - **Lifetime rule:** destroy a ThemeFile before its Context, and render no frame afterwards while widgets still use its theme. `wb::App` destroys its ThemeFiles right before its Context (`App::Impl::themeFiles`, cleared in `~Impl` immediately before `ctx.reset()`).
- **Image decoding.**
  - `decodeImage` detects SVG by the first non-space bytes (`<svg` or `<?xml`). Anything else goes to `stbi_load_from_memory` with 4 channels.
  - stb is built with `STB_IMAGE_STATIC`, `STBI_ONLY_PNG`, `STBI_ONLY_JPEG` and `STBI_NO_STDIO`.
  - nanosvg is included inside `namespace wb::detail::svg`, after `<cstdio>`, `<cstring>`, `<cmath>` and `<cstdlib>`, so its non-static symbols cannot clash with a host that also links nanosvg. It parses with units `"px"` at dpi 96, and rasterises `ceil(w * scale) x ceil(h * scale)`.
  - Output is straight-alpha sRGB RGBA8, which matches the backend contract.
  - Limits: each side is at most 16384 px and the area at most 64 M px. A larger, empty or corrupt image gives nullopt.
  - The host loader callback is `ThemeFileOptions::loadImage`, which replaces decoding for theme images.
- **The example themes are also golden tests.**
  - `examples/theme_switcher/themes/widgets.wbtheme` spells out every built-in rule in the file syntax, using the custom tokens `hover-tint`, `hover-amount`, `press-tint` and `press-amount`.
  - `dark.wbtheme` and `light.wbtheme` set the tokens and import it.
  - A core test proves that they resolve exactly like `themes::dark()`/`light()` plus the example's two Label rules. The built-ins themselves stay C++, so startup parses nothing.
  - **What makes the golden test passable:**
    - The rules are written in the same order as `addRules` in `themes_builtin.cpp`, because equal specificities tie by order.
    - Token colours with a replaced alpha use `alpha(...)`: `ScrollArea::thumb` at 50 % and 70 %, the `DropdownItem` hover and focus at 20 %, and `TextField::selection` (`alpha($primary, 40%)`, exactly 0x66).
    - The grammar has no arithmetic. Panel's built-in padding `spacingUnit * 3` is written as the literal `12`, and the file and the guide note that it does not follow `spacing-unit`.
    - Numbers and percents convert exactly as the C++ literals do (`0.12`, `6%`).

---

## File Structure

```
include/widgetbox/geometry.hpp     defaulted operator== for Size, Insets, Rect
include/widgetbox/theme.hpp        defaulted operator== for Shadow, NineSlice, Style (ColorMix and FocusRing
                                   already have one from 1e-1)
include/widgetbox/theme_file.hpp   (new) ThemeDiagnostic, FileReader, ResolvedImage, ImageResolver,
                                   ThemeFontRef, ThemeParseOptions, ThemeParseResult, parseTheme,
                                   joinThemePath, readFileBytes, ThemeFileOptions, ThemeFile
include/widgetbox/image.hpp        (new) DecodedImage, decodeImage, ImageLoader, ImageAsset, loadImage
include/widgetbox/widgets.hpp      Image(const ImageAsset&)
include/widgetbox/app.hpp          App::loadTheme
include/widgetbox/sdl3.hpp         sdl3::readFile
include/widgetbox/widgetbox.hpp    includes theme_file.hpp, image.hpp
src/core/theme_parse.cpp           (new) lexer, parser, value conversion
src/core/theme_file.cpp            (new) ThemeFile, readFileBytes, polling
src/core/image_decode.cpp          (new) stb_image + nanosvg, ImageAsset
third_party/stb/stb_image.h, third_party/nanosvg/{nanosvg.h,nanosvgrast.h,LICENSE.txt}   (new, vendored)
src/sdl3/app.cpp, app_detail.hpp, app_text.cpp, app_notext.cpp, platform.cpp
CMakeLists.txt                     sources, SYSTEM PRIVATE include of third_party/stb and nanosvg
tests/CMakeLists.txt               WB_TEST_ASSETS_DIR, WB_EXAMPLES_DIR, WB_TEST_TMP_DIR definitions
tests/assets/quadrants.png, tests/assets/dot.svg   (new)
tests/core/test_theme_parse.cpp, test_image.cpp, test_theme_file.cpp,
  test_theme_file_examples.cpp     (new)
tests/sdl3/test_app_theme.cpp, tests/sdl3/gpu/test_gpu_image.cpp   (new)
examples/theme_switcher/main.cpp, examples/theme_switcher/themes/{widgets,dark,light}.wbtheme,
  examples/theme_switcher/themes/logo.svg (new), examples/CMakeLists.txt
README.md, docs/guides/theming.md (new), docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: Theme-file parser

**Files:**
- Create: `include/widgetbox/theme_file.hpp` (the parse half), `src/core/theme_parse.cpp`
- Modify: `include/widgetbox/geometry.hpp`, `include/widgetbox/theme.hpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`
- Test: `tests/core/test_theme_parse.cpp`

**Interfaces:**
- Consumes (1e-1): `ColorMix` and `FocusRing` (each with `operator==`), `Style::fontFamily`, `Selector::part`, `NineSlice::region`, `themes::fromTokens`.
- Produces:
  - Defaulted `operator==` on `Size`, `Insets`, `Rect`, `Shadow`, `NineSlice` and `Style`.
  - `struct ThemeDiagnostic { enum class Severity { Error, Warning } severity; std::string file; int line = 0, column = 0; std::string message; std::string format() const; };` `format()` gives `"<file>:<line>:<column>: error: <message>"` (or `warning:`).
  - `using FileReader = std::function<std::optional<std::string>(const std::string& path)>;`
  - `struct ResolvedImage { TextureId texture; Size textureSize; };`
  - `using ImageResolver = std::function<std::optional<ResolvedImage>(const std::string& path)>;`
  - `struct ThemeFontRef { std::string family, path; };`
  - `struct ThemeParseOptions { std::string path = "<memory>"; FileReader read{}; ImageResolver resolveImage{}; };`
  - `struct ThemeParseResult { std::shared_ptr<Theme> theme; std::vector<ThemeDiagnostic> diagnostics; std::vector<std::string> files; std::vector<ThemeFontRef> fonts; bool ok() const; };`. `files` lists every path read, the root (when `path` names a file), imports and images, in first-read order.
  - `ThemeParseResult parseTheme(std::string_view source, const ThemeParseOptions& options = {});`
  - `std::string joinThemePath(std::string_view baseFile, std::string_view relative);`: an absolute `relative` is returned as is. Otherwise it is joined to the directory part of `baseFile` (up to the last `/` or `\`), or returned as is when `baseFile` has none.

- [ ] **Step 1: Write the failing tests** (`test_theme_parse.cpp`; the reader is a lambda over a `std::map<std::string, std::string>`):
  - "selectors, tags, parts and states map onto Selector": `Button.danger:hover:focus { radius: 7 }` resolves `("Button", "danger", Hovered | Focused)` to radius 7. `Checkbox::indicator:checked { radius: 2 }` affects only the part. `* { font-size: 13 }` and `.muted { color: #888 }` apply to any type.
  - "colours in every form": `#abc`, `#abcd`, `#aabbcc` and `#aabbccdd` give `Color{0xAA, 0xBB, 0xCC, 0xFF}`, `{.., 0xDD}`, and so on. `transparent` has alpha 0.
  - "relative and absolute mix": `Button:hover { background: mix(white, 6%) }` sets `backgroundMix == ColorMix{white, 0.06f}`. `mix(#000000, #FFFFFF, 50%)` gives `Color{128, 128, 128, 255}` (rounded as `lerp`).
  - "alpha replaces a token colour's alpha": `@tokens { text-muted: #9AA0ABFF; }`, then `alpha($text-muted, 50%)` gives `Color{0x9A, 0xA0, 0xAB, 0x80}`, `70%` gives alpha 0xB3, and `20%` gives 0x33. It also works inside `@tokens`.
  - "padding takes one, two or four values in CSS order": `padding: 1 2 3 4` gives `Insets{4, 1, 2, 3}`, and `padding: 6 12` gives `Insets{12, 6, 12, 6}`.
  - "tokens: known names set ThemeTokens, custom names are variables, references resolve": `@tokens { primary: #FF0000; accent: $primary; pad: 5; } Button { background: $accent; padding: $pad; }`.
  - "@base dark regenerates built-in rules from the final tokens": `@base dark; @tokens { primary: #E0457B; }` gives `resolve("Button", "primary", 0).background == Color::fromHex(0xE0457BFF)`.
  - "@base after another statement, or in an import, is an error".
  - "@import inlines at its position, relative to the importing file": `a/main.wbtheme` imports `"parts/x.wbtheme"` and the reader receives `"a/parts/x.wbtheme"`. Rules order is preserved, and `files == {"a/main.wbtheme", "a/parts/x.wbtheme"}`.
  - "an import cycle is an error, not a hang".
  - "@font records family and path".
  - "skin parses nine-slice with an image region": with a resolver returning `{TextureId{7}, {64, 64}}`, `skin: nine-slice(image("btn.png", 32, 0, 32, 32), 8)` gives a skin with texture 7, region `{32, 0, 32, 32}` and slice all 8. Without a resolver it is an Error.
  - "shadow, focus-ring and none": `shadow: 0 1 3 #00000059`, `shadow: none` (clearShadow), `focus-ring: 3 1 #FF0000`.
  - "an unknown property warns and the rest of the block applies".
  - "errors carry file, line and column, and parsing continues to the next block": `"A { radius: ; }\nB { radius: 2 }"` gives one Error at 1:13, and B still parses. `format()` is `"<memory>:1:13: error: expected a number"`.
  - "a result with an error has no theme".
  - "a BOM, CRLF line endings and tabs parse" (columns count bytes after the BOM).
  - "numbers parse the same under a decimal-comma C locale": `std::setlocale(LC_NUMERIC, "de_DE.UTF-8")` (or `"de_DE"`); if both return null, `MESSAGE` that the check was skipped. `radius: 1.5` gives 1.5f. Restore `"C"` in a scope guard.
  - "joinThemePath handles relative, absolute and drive paths": `("a/b.wbtheme", "c.png")` gives `"a/c.png"`; `("a\\b.wbtheme", "c.png")` gives `"a\\c.png"`; `("a/b", "/x")` gives `"/x"`; `("a/b", "C:/x")` gives `"C:/x"`; `("b", "c")` gives `"c"`.
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/theme_file.hpp`.
- [ ] **Step 3: Implement** as specified. Convert numbers with integer accumulation of the integer and fraction digits, then one division by a power of ten.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "parse|selector|token|import|skin|locale|join" --output-on-failure`, then `build-asan` with the same filter, then the whole suite.
- [ ] **Step 5: Commit.** `feat(core): theme-file parser with selectors, parts, states, tokens, mixes, imports and diagnostics`

---

### Task 2: Image decoding and image assets

**Files:**
- Create: `include/widgetbox/image.hpp`, `src/core/image_decode.cpp`, `third_party/stb/stb_image.h`, `third_party/nanosvg/nanosvg.h`, `third_party/nanosvg/nanosvgrast.h`, `third_party/nanosvg/LICENSE.txt`, `tests/assets/quadrants.png`, `tests/assets/dot.svg`, `tests/sdl3/gpu/test_gpu_image.cpp`
- Modify: `include/widgetbox/widgets.hpp`, `src/core/widgets.cpp` (`Image(const ImageAsset&)`), `CMakeLists.txt`, `tests/CMakeLists.txt`, `README.md` (third-party notices)
- Test: `tests/core/test_image.cpp`

**Interfaces:**
- Produces:
  - `struct DecodedImage { int width = 0, height = 0; std::vector<std::byte> rgba; };` (straight alpha, sRGB, row-major, top-down)
  - `std::optional<DecodedImage> decodeImage(std::span<const std::byte> data, float svgScale = 1);`
  - `using ImageLoader = std::function<std::optional<DecodedImage>(const std::string& path)>;`
  - `class ImageAsset`:
    - `ImageAsset() = default; ImageAsset(Context& ctx, const DecodedImage& img, float pixelsPerUnit = 1);`. It is move-only, and its destructor calls `ctx.destroyTexture`.
    - `TextureId texture() const`, `Size pixelSize() const`, `Size size() const` (pixel size / pixelsPerUnit), `explicit operator bool() const`.
  - `std::optional<ImageAsset> loadImage(Context& ctx, std::span<const std::byte> data, float svgScale = 1);`. For SVG, `svgScale` is also the `pixelsPerUnit`.
  - `Image::Image(const ImageAsset& a)` is `Image(a.texture(), a.size())`.
- Assets:
  - `quadrants.png` is a 4x4 RGBA8 PNG: top-left 2x2 `FF0000FF`, top-right `00FF00FF`, bottom-left `0000FFFF`, bottom-right `FFFFFF80`. Write it once with Python's `zlib` and `struct`; the script is not committed.
  - `dot.svg` is `<svg xmlns="http://www.w3.org/2000/svg" width="8" height="8"><rect width="8" height="8" fill="#00FF00"/></svg>`.

- [ ] **Step 1: Vendor the headers** from the pinned URLs into `third_party/`. Check each SHA256 against the pins table with `sha256sum`. They must match.
- [ ] **Step 2: Write the failing tests:**
  - core:
    - "a PNG decodes to straight-alpha RGBA in row order": `quadrants.png` gives 4x4, pixel (0, 0) `{255, 0, 0, 255}`, (3, 0) `{0, 255, 0, 255}`, (0, 3) `{0, 0, 255, 255}`, (3, 3) `{255, 255, 255, 128}`.
    - "an SVG rasterises at its scale": `dot.svg` at scale 1 gives 8x8, and at 2.5 gives 20x20. The centre pixel is `{0, 255, 0, 255}`.
    - "corrupt, truncated, empty and oversized inputs give nullopt" (the oversized case is an SVG with `width="20000"`).
    - "an ImageAsset registers a texture and destroys it with itself" (`test::registeredTextures` goes up by one, then back down).
    - "an Image built from an asset measures the asset's layout size": an SVG at scale 2 measures 8x8.
  - gpu: "a decoded PNG drawn by an Image widget reads back its pixels". Follow `test_gpu_external.cpp`'s Context and borrowing-renderer pattern. Draw a 4x4 Image at 1:1 into a 64x64 target cleared to black. The readback has red at (0, 0) and green at (3, 0) within tolerance 1. The bottom-right pixel is `{128, 128, 128}` within 2 (50 % white over black).
- [ ] **Step 3: Run them to verify they fail.** Compile error: no `widgetbox/image.hpp`.
- [ ] **Step 4: Implement** as specified. Add the README notices: "stb_image 2.30: public domain (or MIT), `third_party/stb/stb_image.h`" and "nanosvg: zlib licence, see `third_party/nanosvg/LICENSE.txt`".
- [ ] **Step 5: Run them to verify they pass.** `ctest --test-dir build -R "decode|SVG|PNG|ImageAsset|asset" --output-on-failure`, `ctest --test-dir build -L gpu`, and `build-asan` with the core filter. Then check that installing still works: `ctest --test-dir build -L consumer` (no vendored header is installed or needed by consumers).
- [ ] **Step 6: Commit.** `feat(core): vendored stb_image and nanosvg; decodeImage, ImageAsset, Image from an asset`

---

### Task 3: ThemeFile and hot reload; App::loadTheme

**Files:**
- Create: `src/core/theme_file.cpp`, `tests/core/test_theme_file.cpp`, `tests/sdl3/test_app_theme.cpp`
- Modify: `include/widgetbox/theme_file.hpp`, `include/widgetbox/app.hpp`, `include/widgetbox/sdl3.hpp`, `src/sdl3/app.cpp`, `src/sdl3/app_detail.hpp`, `src/sdl3/app_text.cpp`, `src/sdl3/app_notext.cpp`, `src/sdl3/platform.cpp` (`readFile`), `CMakeLists.txt`, `tests/CMakeLists.txt` (`WB_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp"`, created at configure time)

**Interfaces:**
- Consumes: `parseTheme` (Task 1), `decodeImage`/`ImageAsset` (Task 2), `Theme::assign` (1e-1), `Context::addTimer`/`cancelTimer`.
- Produces:
  - `std::optional<std::string> readFileBytes(const std::string& path);` (`std::ifstream`, binary)
  - `struct ThemeFileOptions`:
    - `bool watch = true; double pollSeconds = 0.25;`
    - `FileReader read{};` (empty means `readFileBytes`)
    - `ImageLoader loadImage{};` (empty means `decodeImage` over `read`)
    - `std::function<void(const ThemeFontRef&, std::span<const std::byte>)> loadFont{};` (empty: each `@font` gives the Warning `"fonts need a loader"`)
    - `std::function<void(std::span<const ThemeDiagnostic>)> onDiagnostics{};`
  - `class ThemeFile`:
    - `ThemeFile(Context& ctx, std::string path, ThemeFileOptions options = {});` parses at once and starts the poll timer when `watch` is set.
    - `~ThemeFile()` cancels the timer and destroys its textures.
    - It is non-copyable and non-movable (the timer captures `this`).
    - `std::shared_ptr<Theme> theme() const;` returns the same object for its whole life.
    - `bool ok() const; std::span<const ThemeDiagnostic> diagnostics() const; const std::string& path() const;`
    - `bool reload();` parses now and returns whether it applied.
    - `bool poll();` is one timer step and returns whether it reloaded.
    - `Signal<> reloaded;`
  - `std::optional<std::string> wb::sdl3::readFile(const std::string& path);` (`SDL_LoadFile`; nullopt on failure)
  - `ThemeFile& App::loadTheme(std::string path, ThemeFileOptions options = {});`:
    - It fills empty callbacks: `read = sdl3::readFile`; `loadFont` = `detail::addThemeFont`, which is `FontSystem::addFont` when widgetbox::text is linked (`app_text.cpp`; `app_notext.cpp` gives a Warning); `onDiagnostics` = `SDL_LogWarn`/`SDL_LogError` of each `format()` in `SDL_LOG_CATEGORY_APPLICATION`.
    - It forces `watch = false` when `mobile()`, calls `context().setTheme(file.theme())`, and returns a reference owned by App.
    - App destroys its ThemeFiles before the Context.

- [ ] **Step 1: Write the failing tests:**
  - core (`test_theme_file.cpp`): the reader is a map-backed lambda; `poll()` is driven directly, and the timer is checked with `ctx.update`.
    - "a ThemeFile parses at once and its theme drives widgets through setTheme".
    - "a change is applied only after it is stable for one poll":
      - Edit the radius to 9: the first `poll()` returns false and the radius is still 4; the second returns true and the radius is 9 after `update(0)`.
      - A truncated edit followed by the complete edit before the next poll also applies only the complete one.
    - "the poll timer drives reload": `update(0.25)` twice after an edit gives the new style.
    - "a broken edit keeps the previous theme and reports once": three polls of the same broken content call `onDiagnostics` once, `ok()` is false, and `diagnostics()[0].format()` starts with `"theme.wbtheme:2:"`. Fixing it reloads, and `ok()` is true.
    - "an edited import reloads the theme".
    - "the theme object identity never changes across reloads".
    - "a first parse failure leaves the dark theme in place": `theme()->resolve("Button", "", 0) == themes::dark()->resolve("Button", "", 0)`.
    - "a skin image is uploaded, replaced on reload and destroyed with the ThemeFile": with a RecordingRenderer, an edited image gives one create and, after `assign`, one destroy of the old id. `~ThemeFile` destroys the rest.
    - "a missing image keeps the previous theme".
    - "a font is loaded once and a changed font file only warns".
    - "watch false starts no timer and destroying the ThemeFile cancels its timer": `ctx.timeUntilNextTimer()` is nullopt.
  - sdl3 (`test_app_theme.cpp`): "App::loadTheme sets the context theme and follows file edits":
    - Headless App. Write `WB_TEST_TMP_DIR "/app.wbtheme"` with `std::ofstream` (`@base dark; Button { radius: 3; }`); `loadTheme`; check radius 3.
    - Rewrite it with radius 9, call `poll()` twice: it returns true, and after `update(0)` the radius is 9.
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `wb::ThemeFile`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "ThemeFile|reload|poll|loadTheme" --output-on-failure`, the same under `build-asan`, and `ctest --test-dir build-tsan-sdl3 -R loadTheme`.
- [ ] **Step 5: Commit.** `feat: ThemeFile with content-polling hot reload, owned skin textures and fonts; App::loadTheme`

---

### Task 4: Theme switcher on theme files, showing every widget

**Files:**
- Create: `examples/theme_switcher/themes/widgets.wbtheme`, `dark.wbtheme`, `light.wbtheme`, `logo.svg`, `tests/core/test_theme_file_examples.cpp`
- Modify: `examples/theme_switcher/main.cpp`, `examples/CMakeLists.txt` (`WB_THEME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/theme_switcher/themes"`; the smoke test gains `FAIL_REGULAR_EXPRESSION "\\.wbtheme:[0-9]+:[0-9]+:"`), `tests/CMakeLists.txt` (`WB_EXAMPLES_DIR`)

**Interfaces:**
- Consumes: Tasks 1-3 and every 1e-1 widget.
- Produces:
  - **Theme files:**
    - `widgets.wbtheme` holds every built-in rule from 1e-1, written in the file syntax in `addRules` order (see Decisions, "What makes the golden test passable"). It uses `mix($hover-tint, $hover-amount)` for hover, `mix($press-tint, $press-amount)` for press (Button, Dropdown and the Checkbox/Radio `::indicator`), `alpha(...)` for the alpha-replaced token colours and `padding: 12` for Panel. It ends with `Label.muted { color: $text-muted }` and `Label.heading { font-size: 18 }`.
      - As of the 1e-1 final wave the built-ins it mirrors include: `Checkbox` and `Radio` with `radius: $radius-sm` (it only rounds the focus ring); `Slider::track` and `ProgressBar` filled with `$border`; `Checkbox/Radio::indicator:disabled { border-color: $border }` and `::indicator:checked:disabled { background: $border; color: $text-muted; border-color: $border }`; `Slider::thumb:disabled { background: $text-muted; border-color: $text-muted; shadow: none }`; `TextField::selection { background: alpha($primary, 40%) }`, `TextField::placeholder { color: $text-muted }` and `Dropdown::placeholder { color: $text-muted }`.
    - `dark.wbtheme` is `@tokens { <every darkTokens() value>; hover-tint: white; hover-amount: 6%; press-tint: white; press-amount: 12%; } @import "widgets.wbtheme";`.
    - `light.wbtheme` is the same with the `lightTokens()` values, `black` and `4%` for hover, and `black` and `12%` for press.
  - **`main.cpp`:**
    - The theme directory is the `WIDGETBOX_THEME_DIR` environment variable when set, else `WB_THEME_DIR`.
    - It loads both files with `app.loadTheme`, then sets the context theme back to dark. The Dark/Light buttons switch between the two `theme()`s, and the right panel is scoped to the opposite one, as today.
    - The zoom buttons become one `Dropdown` (`"90 %", "100 %", "125 %", "150 %"`, selected 1).
    - Each sample panel shows: the heading and the muted Label; Normal, Primary and Disabled Buttons, each with a tooltip; a Checkbox; two Radios; a Slider driving a ProgressBar; a TextField with a placeholder; a Separator; and an `Image` of `logo.svg` (loaded with `sdl3::readFile` + `loadImage` at scale 2).
    - A ScrollArea of 20 Labels fills the remaining height.
    - A status Label shows `"Theme files OK - edit themes/*.wbtheme to restyle live"`, or the first diagnostic's `format()`. It is updated from both files' `reloaded` signals and `onDiagnostics`.

- [ ] **Step 1: Write the failing test** (`test_theme_file_examples.cpp`): "the example theme files reproduce the built-in themes".
  - For dark and light: parse the file with `{.path = <file>, .read = readFileBytes}`. There are 0 diagnostics.
  - The expected theme is `themes::fromTokens(<tokens>)` plus the two Label rules.
  - Compare `Style ==` for every state mask 0..31 and these (type, tag, part) triples:
    - `Button` with `""`, `primary`, `danger`
    - `Panel` with `""` and `frame`
    - `Label` with `""`, `muted`, `heading`
    - `Checkbox`/`Radio` with `""` and `::indicator`
    - `Slider::track`, `::fill`, `::thumb`
    - `ProgressBar` and `::fill`
    - `ScrollArea::thumb`
    - `Dropdown` and `::arrow`, `::placeholder`
    - `TextField` and `::selection`, `::placeholder`
    - `Popup`, `DropdownItem`, `Tooltip`, `Separator`
- [ ] **Step 2: Run it to verify it fails** (the files are missing).
- [ ] **Step 3: Write the theme files and `main.cpp`** as specified.
- [ ] **Step 4: Run it to verify it passes,** then `ctest --test-dir build -R "example_" --output-on-failure` (the headless smoke prints no diagnostic). Then run `build/examples/widgetbox_theme_switcher` by hand on the desktop: change `primary` in `themes/dark.wbtheme`, save, and see it within half a second. Introduce a typo: the status label shows `dark.wbtheme:<line>:<col>: error: ...` and the look is kept. Record both in the task report.
- [ ] **Step 5: Commit.** `feat(examples): theme switcher runs on hot-reloaded theme files and shows every Layer 1 widget`

---

### Task 5: Theming guide, README and follow-up dispositions

**Files:**
- Create: `docs/guides/theming.md`
- Modify: `README.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Consumes: everything above.
- Produces:
  - **`docs/guides/theming.md` sections:**
    1. Tokens and the built-in Dark/Light themes.
    2. Rules: selectors, tags, states, specificity, parts (a table of every widget's parts).
    3. Relative mixes and why state rules tint tagged widgets.
    4. Focus ring, fonts, transitions.
    5. Scoped themes.
    6. Theme files: the full grammar and property table from Decisions, with examples.
    7. Images: skins, regions, SVG at 1 px per unit, the host loader.
    8. Hot reload: polling, the stability rule, errors, phones (no hot reload; assets via SDL).
    9. ThemeFile lifetime rules.
  - **README:** a "Theming" section with a 10-line `.wbtheme` example, the `app.loadTheme` call and a link to the guide. Notices were added in Task 2.
  - **Notes file:** append "-> 1e-2 Task N" to the items this plan closes, per the table below.

- [ ] **Step 1: Write the guide and README section.** Every snippet in them is a test-verified form: copy from Tasks 1, 3 and 4.
- [ ] **Step 2: Run the full gates.** `cmake -DJOB=default -DCC=gcc -DCXX=g++ -P tools/ci/run.cmake`, `cmake -DJOB=default -DCC=clang -DCXX=clang++ -P tools/ci/run.cmake` and `cmake -DJOB=tsan -DCC=clang -DCXX=clang++ -P tools/ci/run.cmake` all pass. Also cross-build core for Android: `cmake -DJOB=android -DSKIP_DEVICE=ON -P tools/ci/run.cmake` (build only, no emulator) passes, which shows the vendored decoders build warnings-clean with NDK Clang.
- [ ] **Step 3: Commit.** `docs: theming guide, README theming section, 1e follow-up dispositions`

---

## Follow-up disposition (1e-2)

| Item (source) | Where |
|---|---|
| Theme files, CSS-like syntax with `Button`, `Button.danger`, `Button:hover` and token references (spec §6.7.4) | Task 1 (grammar in Decisions) |
| Saving the file updates the running app (spec §6.7.4) | Task 3 (content polling, stability rule); phones: no hot reload (Decisions) |
| Theme mutation re-resolution, which hot reload needs (notes 1e) | 1e-1 Task 1 (`generation`, `assign`); used by Task 3 |
| Relative state-modifier model decided before the grammar (notes 1e) | 1e-1 Task 1; spelled `mix(c, p%)` in Task 1 |
| Full skinning: nine-slice frames, textures, custom fonts, image icons (spec §6.7.3) | Task 1 (`skin`, `@font`), Task 2 (decoders, `Image` from an asset), Task 3 (textures and fonts owned by ThemeFile) |
| stb_image and nanosvg in core, headless loading, host loader callback (spec §6.7.3) | Task 2; `ThemeFileOptions::loadImage` (Task 3) |
| `nineSlice` atlas sub-regions in themes (notes 1e) | 1e-1 Task 2 (painter); Task 1 (`image("p", x, y, w, h)`) |
| Scoped themes (spec §6.7.5) | Already 1a; Task 4 shows a scoped file theme |
| Theme switcher example (spec §7 examples) | Task 4 |
| Theming guide (spec §8 docs) | Task 5 |
| DPI-aware SVG re-rasterising, font hot reload | Out of scope: Layer 3 (with SDF) / restart (Decisions) |
| Theme assets packaged into the APK or app bundle (`wb_add_app ASSETS`) | Out of scope: Layer 4 store packaging |
| Notes "Layer 2: editor kit" and "Later (Layer 4 ...)" sections | Out of scope: Layers 2 and 4 |

## Revision log (pre-flight)

Findings from the 1e-1 pre-flight (`.superpowers/sdd/2026-10-23-layer1e-widgets/preflight.md`) that touch this plan:

| # | Change |
|---|---|
| 14 (H6) | The grammar gains `alpha(<color>, <percent>)`, which replaces the alpha and rounds half away from zero, so 50/70/20 % give exactly 0x80/0xB3/0x33. Percents convert as `float(n) / 100.0f`, equal to the C++ literals. Panel padding is the literal `12`, documented as not following `spacing-unit`. `widgets.wbtheme` follows `addRules` order. Decisions gain "What makes the golden test passable", and there is a new Task 1 test. |
| 15 (H3) | `ColorMix` and `FocusRing` get `operator==` in 1e-1 Task 1. This plan's Task 1 and File Structure drop `FocusRing` from their `operator==` list. |

## Revision (1e-1 final)

The 1e-1 final fix wave changed built-in rules and parts that this plan's golden test (Task 4) mirrors. The text above is updated in place:

- **Press** now tints in the theme's own direction: `mix(white, 12%)` in dark, `mix(black, 12%)` in light (it was `mix(black, 12%)` in both, which made a pressed dark control read as resting). `widgets.wbtheme` spells it `mix($press-tint, $press-amount)`, and `dark.wbtheme`/`light.wbtheme` set the two new custom tokens.
- **Tracks**: `Slider::track` and the `ProgressBar` background use `$border` (was `$surface-raised`, invisible on light Panels).
- **Toggle focus ring**: the `Checkbox` and `Radio` rules gain `radius: $radius-sm`, so their focus ring is rounded (they have no fill or border).
- **Disabled parts**: new `::indicator:disabled` and `::indicator:checked:disabled` rules for Checkbox and Radio, and `Slider::thumb:disabled`.
- **New parts**: `TextField::selection` (background, built-in `alpha($primary, 40%)`), `TextField::placeholder` and `Dropdown::placeholder` (foreground, built-in `$text-muted`). Task 5's parts table lists them; the golden triples include them.
