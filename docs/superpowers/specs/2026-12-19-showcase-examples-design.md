# Showcase examples: design

Date: 2026-12-19. Status: for the user's approval.

## Intent

The README now has screenshots, but most existing examples are feature test benches: they prove a
feature works rather than show what a finished product built with WidgetBox looks like. The user
wants "more examples showcasing what this library is capable of", across a broad audience: tool and
engine developers, game developers, and people building ordinary desktop and phone apps.

Success: four new examples that each look like a real, polished product in a screenshot, each
readable as a "how to build this" reference, and each kept working by CI. Their screenshots go in
the README.

## Goals

- Four new standalone examples (the user picked approach A, below):
  1. **code_ide**: a small code editor/IDE.
  2. **dashboard**: a live analytics dashboard.
  3. **media_player**: a music/media player app that also works in a phone-sized window.
  4. **inventory**: a game inventory and character screen.
- Each looks polished on purpose: a deliberate layout, a theme or skin made for it, believable fake
  content, no empty panels in its opening state.
- Each opens in a photogenic state on its own, and has flags for other states worth capturing, so
  screenshots can be retaken without clicking.
- Each has a smoke ctest in the existing style, so CI keeps it running.
- README: one screenshot per new example, in the showcase grid near the top.

## Non-goals

- No new library features. If an example needs one, it is a separate decision for the user. Small
  library bug fixes found along the way are fine, each in its own commit with a test.
- No phone packaging (APK/iOS bundle) for the media player in this round; it gets a layout that
  adapts to a narrow window, tested on the desktop.
- No real audio playback, real network data or real language servers. All content is generated or
  bundled with the example.
- No shared helper library across the four (approach C rejected unless real duplication appears).

## Anti-goals

- Copied art, logos, album covers, song titles, fonts or game assets from real products. All art
  is procedural or drawn for the example; names are invented.
- Recreating a specific existing product's look (a named IDE, streaming service or game).
- Examples that look good only in the screenshot but fall apart when the window is resized or used.
- Anything that reads the user's real files or folders during smoke runs (in-memory or bundled data
  only), or reaches the network, or the session/accessibility D-Bus.

## Constraints

- C++26, the repo's warnings (`wb_set_warnings`), clang 20 / gcc 15 minimums; the known traps in
  project memory apply (clang 20 dangling-gsl, MSVC vector growth, no `%zu` in SDL_Log on mingw,
  CRLF checkouts for loaded text assets).
- Desktop executables built like the galleries (`add_executable` + `widgetbox::sdl3`), not
  `wb_add_app`, unless stated otherwise.
- Smoke tests: `--frames <n> --exit` under `SDL_VIDEODRIVER=offscreen;WIDGETBOX_APP_HEADLESS=1;
  WIDGETBOX_APP_A11Y_CHECK=1`, failing on the a11y regex (`_wb_a11y_fail`) and, where a theme file
  is loaded, on `.wbtheme` diagnostics; TSan env as the others. Each example's main checks its own
  invariants after the frames (as the skin gallery does) and exits non-zero on failure.
- Every example must pass the accessibility check (names on interactive widgets).
- Assets loaded at runtime are read in place via a compile definition (as `WB_SKIN_GALLERY_DIR`),
  and must be in `.gitattributes`' `-text` list if byte counts matter.

## Approaches

- **A. Four separate examples** (chosen by the user). Each small enough to read as a reference,
  matches the repo layout, screenshots independently. Cost: some repeated setup.
- B. One showcase app with four pages behind a sidebar. One download and one look, but one large
  example is harder to learn from and hides how little code each screen takes.
- C. A plus a shared helper library. Rejected for now: readers would look in two places.

## The four examples

Each section lists what it shows, the library features it exercises, and its opening state.

### 1. code_ide

A compact IDE window: a project tree on the left, tabbed editors in the middle, an outline/problems
panel and a docked console below.

- Shows: `widgetbox::code` CodeEditor with the C++, Lua, Python and C# lexers on bundled sample
  files (written for the example); gutter with line numbers and a breakpoint; find bar; a host
  language service giving completions and a diagnostic squiggle; a DockSpace with saved layout;
  TreeView project; TabView of open files; menu bar, toolbar, command palette-style popup if the
  library's popups make it cheap; status bar with cursor position and language.
- Opening state: a C++ file open with highlighting, one diagnostic visible, the tree expanded to it,
  a second tab (Lua) behind it, console showing a fake build log.
- Flags: `--open <sample>`, `--completion` (opens the completion popup at a set position),
  `--find` (find bar open with a query).
- Built without `widgetbox::code` (`WIDGETBOX_BUILD_CODE`-off builds, the nocode CI job): the
  example is not built, as for other code-module users.
- Relation to editor_shell: editor_shell already has one Lua Script panel among Unity-style panels;
  code_ide is a code-first tool showing several languages and the editor's full chrome.

### 2. dashboard

A single-window analytics dashboard with live, animated fake data.

- Shows: custom-painted widgets (line/area chart, bar chart, donut, sparkline) built on `Painter`
  (`strokePolyline`, `fillPolygon`, `fillGradient`, rounded rects) as the example's own widgets;
  `Counter`/ValueBar style animated numbers and the `animate()` builder; cards with layer effects
  (glow, backdrop blur over a gradient background); a TableView of "recent events" with sorting; a
  sidebar nav; a date-range Dropdown; tooltips on chart points; a light/dark theme toggle.
- Data: a seeded generator ticking a few times a second (deterministic under `--frames`).
- Opening state: all cards populated, a chart tooltip pinned via flag for the screenshot.
- Flags: `--light`, `--tooltip` (pins a tooltip on a chart point), `--seed <n>`.
- Resizes: the card grid reflows from 4 columns to 2 to 1.

### 3. media_player

A music player with a library and a now-playing view, adapting between desktop and phone widths.

- Shows: GridView of album tiles with procedural cover art (gradients and shapes, generated
  textures, invented names); a track TableView/ListView; transport controls (play/pause, seek
  Slider, volume) with animation and skinned icon buttons (SVG); a now-playing panel with a large
  cover and an animated fake spectrum painted by the example; gestures (swipe between views, long
  press on a track) and touch-sized targets; toasts; a narrow layout (below a width threshold:
  bottom tab bar, single column, mini-player) versus wide (sidebar + grid + now-playing).
- Playback is simulated: a timer advances the position; no audio.
- Opening state: wide layout, an album selected, a track "playing" mid-way.
- Flags: `--narrow` (opens at a phone-sized window, e.g. 390x844 logical), `--now-playing`.
- Theming: its own `.wbtheme` read in place, with an accent colour.

### 4. inventory

A fantasy RPG character and inventory screen, fully skinned.

- Shows: full skinning from a `.wbtheme` with nine-slice panels and per-state skins (art generated
  at startup, as the skin gallery does, or small bundled PNGs drawn for the example); an item grid
  with drag and drop between bag, equipment slots and a bin; rich tooltips with stat comparisons;
  a character panel with stat bars (ValueBar) and a paper-doll of equipment slots; tabs for item
  categories; gamepad/keyboard navigation with button prompts; effects on rare items (glow,
  shine); sorting and a search field.
- Opening state: bag mostly full with varied rarities, one item's tooltip shown via flag.
- Flags: `--tooltip`, `--pad` (shows gamepad prompts).
- Relation to game_ui: game_ui's inventory (24-slot bag, 4 equip slots, drag and drop, a bin with
  a dissolve effect, 8 item types) is one screen inside a game demo over a 3D scene. The user chose
  (2026-12-19) to keep this example and go deeper rather than replace it: standalone and fully
  skinned, adding a character sheet, rarity glows and shine, comparison tooltips, sorting and
  search, and category tabs. It must not copy game_ui's code; shared ideas are fine.

## Screenshots and README

- Screenshots are taken by Claude with Spectacle (active-window mode) under the user's
  per-task permission, as done for the first batch; checked for anything private before use.
- One image per new example in `docs/images/`, added to the README grid (the grid grows to 3x2 or
  a second table).

## Builder calls (Claude's, after the builder check; the user can override)

- **A listed feature that does not exist in the library:** build it as example code if it is
  small (a chart tooltip, a pinned tooltip); otherwise substitute something nearby and note it in the
  example's header comment. Never add a library feature without asking the user. Checked to exist:
  GridView, ButtonPrompt, the language service, BackdropBlur and the other layer effects, Counter
  and ValueBar (hud.hpp), tooltips, drag and drop between views (game_ui's inventory does it).
- **Media player width:** the layout switches live when the window crosses the width threshold
  (resizing must not break it, per the anti-goals); `--narrow` only sets the starting window size.
  The smoke run checks both layouts by resizing the window between frames. Gestures are exercised
  only where wb::App's existing headless input injection reaches them; no new test infrastructure.
- **Determinism:** fake data and simulated playback advance per frame from a seeded generator, not
  from wall time, so `--frames` runs give the same data every time. Frames need not be
  pixel-identical. Smoke invariants are state checks (counts, selection, layout mode, no a11y or
  theme diagnostics), never pixel comparisons.
- **Popup flags** (`--tooltip`, `--completion`, `--find`): example-side state that opens the popup
  after the first frame through public API; the smoke run uses each flag at least once.
- **Sample content** (code_ide's source files, track lists, item data): compiled in as C++ string
  literals or tables, not read from disk, avoiding CRLF and real-file concerns. Theme files are still
  read in place (hot reload is part of the show).
- **Inventory art:** generated at startup in code, as the skin gallery does; no new binary assets.
- **Without widgetbox::code:** code_ide is guarded out in CMake (no binary, no ctest), as other
  code-module users are. The other three do not need the code module.
- **Screenshots and README:** captured as before (Spectacle, active window, worked without a
  prompt on the user's KDE session), at each example's default window size. The README is updated
  once, after all four are merged, adding a second captioned table below the existing grid; stages
  do not touch the README.

## Left to the builder

- Exact layouts, colours, fake data content, sizes and which existing widgets compose each part.
- Whether each example is one `main.cpp` or a few files (keep under ~1500 lines each where
  possible; split by screen/panel if larger).
- How each smoke run checks its invariants (what it asserts after the frames).
- Order of work: one example per stage, each merged to main with green tests before the next.
