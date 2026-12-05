# API Reference Site Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A Doxygen-built reference site from WidgetBox's public headers and guides, checked in CI against a shrinking baseline of undocumented entries, and deployable to GitHub Pages.

**Architecture:** The header doc comments become `///` (a one-off converter, then a hand review that strips maintainer notes). `WIDGETBOX_BUILD_DOCS` adds a `widgetbox_docs` target driven by `docs/Doxyfile.in` with the doxygen-awesome-css theme and a custom header carrying **MADE WITH CLAUDE**. A CMake-script gate compares Doxygen's undocumented-entry warnings with `docs/undocumented.txt`; `.github/workflows/docs.yml` runs it and deploys when the user enables Pages.

**Tech Stack:** Doxygen 1.18.0, doxygen-awesome-css (pinned release, MIT), CMake ≥ the project's floor, GitHub Actions (`actions/upload-pages-artifact`, `actions/deploy-pages`). Python 3 only for the one-off converter in `tools/docs/` (not the build).

**Spec:** `docs/superpowers/specs/2026-12-05-api-reference-design.md` (approved by the user 2026-12-05).

## Global Constraints

- `WIDGETBOX_BUILD_DOCS` defaults to OFF. ON without Doxygen ≥ 1.10 is a configure FATAL_ERROR with a clear message.
- The docs build needs no Python and no backend dependency (SDL3, Vulkan, FreeType, HarfBuzz) fetched; the only build-time fetch is the pinned doxygen-awesome-css, via `FetchContent_Declare(... URL ... URL_HASH SHA256=...)` like `cmake/WidgetBoxTextDeps.cmake`.
- Doxygen parses the headers on their own: `ENABLE_PREPROCESSING = YES`, `PREDEFINED` turning every optional feature on, so `wb::sdl3`, `wb::vulkan`, `wb::code` and the Android/iOS parts are documented.
- Nothing from `include/widgetbox/detail/`, namespace `wb::detail`, or private members appears on the site.
- No maintainer notes on the site: stage history ("Before Layer 1e…"), stage labels ("(Layer 2b)"), and references to plans, reviews or `docs/superpowers/notes/…`.
- The note is exactly **MADE WITH CLAUDE** (bold, capitals): near the top of `README.md`, and in the header of every site page, readable in light and dark mode and at phone width.
- No filler comments: an entry gets a comment only when it says something its name does not.
- Header comment prose is otherwise unchanged; guides are unchanged except the four maintainer-note references (`README.md:107`, `docs/guides/editing-widgets.md:191`, `docs/guides/vulkan.md:247`, `docs/guides/packaging.md:284`).
- CI: a new `.github/workflows/docs.yml` on `ubuntu-26.04`; `ci.yml` untouched. Doxygen 1.18.0 from the official release tarball with a checked SHA-256. Deploy only on main and only when `vars.WB_PAGES_ENABLED == 'true'`.
- Comment-only changes to headers must still build warnings-clean: `cmake --build build-gcc` and `ctest --test-dir build-gcc` pass (4906 tests today).
- Commits end with exactly:
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`
  `Claude-Session: https://claude.ai/code/session_01QXvxqez1FtzKfVmTS4kZNE`
- Subagents never push, never trigger workflows, never spawn subagents. Stage files by name; never commit `.serena/` or `.superpowers/`.

## Review Focus

1. A `//` run separated from its declaration by a blank line, or a section divider above a declaration, must not become that declaration's documentation → converter fixture cases in Task 2.
2. Trailing comments on enumerators and members (`Foo = 1, // …`) must attach to the right enumerator, not the next one → `///<` fixture case in Task 2.
3. A guide link to another guide, or README's `docs/guides/x.md` link, must work on the site, not 404 → link check in Task 4.
4. The baseline gate must not churn when unrelated lines move (keys are names, not line numbers), and must fail on a stale baseline entry → gate fixture tests in Task 5.
5. A dark-mode visitor must still see the bold note → the site check in Task 1 asserts the header markup; the controller views it in both modes in Task 4.

---

### Task 1: Docs build scaffold

**Files:**
- Create: `cmake/WidgetBoxDocs.cmake`, `docs/Doxyfile.in`, `docs/header.html`, `tests/docs/CMakeLists.txt`, `tests/docs/check_site.cmake`
- Modify: `CMakeLists.txt` (option, include), `tests/CMakeLists.txt` (`add_subdirectory(docs)` whenever tests are ON; inside, the site tests are guarded by `WIDGETBOX_BUILD_DOCS`), `README.md` (the note under the title; the Build options sentence gains `WIDGETBOX_BUILD_DOCS`)

**Interfaces:**
- Produces: option `WIDGETBOX_BUILD_DOCS`; target `widgetbox_docs` writing `${CMAKE_BINARY_DIR}/docs/html` and the warning log `${CMAKE_BINARY_DIR}/docs/doxygen-warnings.txt` (`WARN_LOGFILE`; `WARN_AS_ERROR = NO`, the gate in Task 5 decides failures); `docs/Doxyfile.in` with `@WB_…@` placeholders that later tasks extend.

- [ ] **Step 1: Write the failing test.** `tests/docs/check_site.cmake` (run with `-DHTML=<dir>`) fails unless: `index.html` exists; every file named by `-DEXPECT=<semicolon list>` exists (Task 1 passes none; Tasks 3 and 4 extend the list); every `*.html` at the top of `HTML` contains `<b>MADE WITH CLAUDE</b>` (or `<strong>`); no file name matches `*detail*`; `index.html` contains the README's first heading text "WidgetBox". Register it as ctest `widgetbox_docs_site` with `DEPENDS`-style fixture on a test that builds `widgetbox_docs` (`cmake --build ${CMAKE_BINARY_DIR} --target widgetbox_docs`, `FIXTURES_SETUP widgetbox_docs_built`).
- [ ] **Step 2: Run it and see it fail:** `cmake -S . -B build-docs -G Ninja -DWIDGETBOX_BUILD_DOCS=ON -DWIDGETBOX_BUILD_EXAMPLES=OFF -DWIDGETBOX_BACKEND_SDL3=OFF -DWIDGETBOX_BACKEND_VULKAN=OFF -DWIDGETBOX_TEXT=OFF -DWIDGETBOX_CODE=OFF -DWIDGETBOX_NATIVE=OFF` fails (option unknown / no target).
- [ ] **Step 3: Implement.** `find_package(Doxygen 1.10)`; FATAL_ERROR "WIDGETBOX_BUILD_DOCS needs Doxygen 1.10 or newer (found: …)" when absent. Fetch doxygen-awesome-css: the newest tagged release at least two weeks old, by tarball `URL` + `URL_HASH SHA256`; record the version in a comment. Doxyfile: the settings in spec §6.3 plus `INPUT` = `include/widgetbox` and `README.md` (guides come in Task 4), `USE_MDFILE_AS_MAINPAGE = README.md`, `PROJECT_NAME = WidgetBox`, `HTML_EXTRA_STYLESHEET` = doxygen-awesome.css and its sidebar-only variant, `HTML_EXTRA_FILES` = the dark-mode toggle JS, `HTML_COLORSTYLE = LIGHT` with the toggle (per doxygen-awesome's README), `HTML_HEADER = docs/header.html`, `INHERIT_DOCS = YES`, `JAVADOC_AUTOBRIEF = YES`, `PREDEFINED` for every `WIDGETBOX_*`/platform macro the public headers test (grep `#if` in `include/widgetbox`), `WARN_LOGFILE` as above. `docs/header.html`: generate with `doxygen -w html header.html …` from Doxygen 1.18.0, add doxygen-awesome's toggle script lines and `<b>MADE WITH CLAUDE</b>` in the title area. README: `**MADE WITH CLAUDE**` on its own line directly under `# WidgetBox`.
- [ ] **Step 4: Run and pass:** `cmake --build build-docs --target widgetbox_docs && ctest --test-dir build-docs -R widgetbox_docs --output-on-failure` → both tests pass. Also configure once with `-DWIDGETBOX_BUILD_DOCS=ON -DDOXYGEN_EXECUTABLE=/nonexistent` and see the FATAL_ERROR text. Confirm `build-docs` fetched nothing but the theme (`ls build-docs/_deps`).
- [ ] **Step 5: Commit** `feat(docs): Doxygen site scaffold, WIDGETBOX_BUILD_DOCS, MADE WITH CLAUDE note`.

### Task 2: The comment converter

**Files:**
- Create: `tools/docs/convert_comments.py`, `tools/docs/test_convert_comments.py`, `tools/docs/README.md` (two lines: what it is, that it was run once in this stage)

**Interfaces:**
- Produces: `python3 -I tools/docs/convert_comments.py [--check] FILE...` rewriting files in place (`--check` prints what would change, exit 1 if anything would).

- [ ] **Step 1: Write the failing tests** in `test_convert_comments.py` (stdlib `unittest`, input → expected strings):
  - `test_block_above_class`: `// A thing.\n// More.\nclass A {};` → `/// A thing.\n/// More.\nclass A {};`
  - `test_blank_line_breaks_attachment`: `// Note.\n\nclass A {};` unchanged
  - `test_section_divider_unchanged`: a lone `// Drag and drop (drag_drop.hpp).` line followed by a blank line, unchanged; a divider followed directly by a `class`/`enum` keeps `//` only when it ends with `(<file>.hpp).`
  - `test_member_and_indent`: `    // Sets x.\n    void setX(int);` → `    /// Sets x.\n    void setX(int);`
  - `test_trailing_enumerator`: `    Red,  // warm` → `    Red,  ///< warm`
  - `test_banner_after_pragma_unchanged`: the comment block right after `#pragma once` stays `//`
  - `test_inside_function_body_unchanged`: a `//` inside `{ … }` of an inline function body stays
  - `test_access_specifier_and_template`: a comment above `template <class T>` or above `public:` handling (above `template` converts; above `public:` stays)
  - `test_already_triple_unchanged` and `test_idempotent` (running twice changes nothing)
- [ ] **Step 2: Run:** `python3 -I tools/docs/test_convert_comments.py` → fails (module missing).
- [ ] **Step 3: Implement** a line-based converter: track brace depth to know function bodies (a `{` opened after a `)` at class/namespace scope is a body); a comment run converts when the next line is a declaration at namespace or class scope. Skip any path containing `/detail/`.
- [ ] **Step 4: Run** the tests → all pass. Run `--check` over `include/widgetbox` and note the count of changed files in the report.
- [ ] **Step 5: Commit** `tools(docs): one-off converter for header doc comments`.

### Task 3: Convert and clean the headers

**Files:**
- Modify: every header under `include/widgetbox/` outside `detail/` that the converter changes.

**Interfaces:**
- Consumes: Task 2's converter; Task 1's `widgetbox_docs` and warning log.
- Produces: headers whose public doc comments are `///`, free of maintainer notes.

- [ ] **Step 1: Baseline numbers.** Build `widgetbox_docs` (Task 1 dir) and record the count of `is not documented` lines in `build-docs/docs/doxygen-warnings.txt` (≈4,300 expected).
- [ ] **Step 2: Run the converter** over `include/widgetbox` and commit the raw result alone: `docs: convert header doc comments to ///` (one commit, mechanical, so the review diff of Step 3 is readable).
- [ ] **Step 3: Clean the prose.** `grep -nE '///.*(Layer [0-9]|[0-9][a-h](-[0-9])? |Before Layer|followups|follow-up notes|plan|review)' include/widgetbox -r` and similar; for each hit: drop stage labels and history; move migration notes out (delete; spec §6.2); turn implementation-rationale comments back into `//` (they stay in source, off the site). Also check each converted block reads as documentation of the declaration below it; revert any that do not. A file banner after `#pragma once` that describes the header to users becomes a `/// @file` block (spec §6.1); a banner for maintainers stays `//`. Do not otherwise reword.
- [ ] **Step 4: Verify.** `cmake --build build-gcc && ctest --test-dir build-gcc` → 100 % of 4906 pass, no new warnings (comments only). The grep from Step 3 → no hits in `///` lines. Rebuild `widgetbox_docs` → undocumented count drops by ≈1,900; record both numbers. Add `classwb_1_1Button.html` and `classwb_1_1Panel.html` to the site test's `EXPECT` list; it passes.
- [ ] **Step 5: Commit** `docs: public header comments read as reference (no stage history)`.

### Task 4: Guides on the site, groups and navigation

**Files:**
- Modify: `docs/Doxyfile.in` (`INPUT` adds `docs/guides`), `README.md:107`, `docs/guides/editing-widgets.md:191`, `docs/guides/vulkan.md:247`, `docs/guides/packaging.md:284`, the headers that receive `@ingroup` lines (one per file via a `/// @file` block or per class)
- Create: `docs/api.dox` (the `@defgroup`s and a `@namespace` brief for `wb`, `wb::sdl3`, `wb::vulkan`, `wb::code`, so their pages exist), `tests/docs/check_links.cmake`

**Interfaces:**
- Consumes: Task 1's site test fixture `widgetbox_docs_built`.
- Produces: ctest `widgetbox_docs_links`.

- [ ] **Step 1: Write the failing test.** `check_links.cmake -DHTML=<dir>` scans every `*.html` for `href="…"` values that are relative and: end in `.md`, contain `docs/superpowers`, or name a file not present in `HTML`; any hit fails with file and target. Register as ctest `widgetbox_docs_links` (`FIXTURES_REQUIRED widgetbox_docs_built`).
- [ ] **Step 2: Run** after adding `docs/guides` to `INPUT` → fails on the current links.
- [ ] **Step 3: Fix.** Make guide-to-guide and README links resolve (Doxygen 1.18 rewrites links to input `.md` files; fix any it does not, e.g. anchors). The four maintainer-note references: `README.md:107` and `editing-widgets.md:191` drop the parenthetical pointer; `vulkan.md:247` drops the sentence about "the evidence and a draft bug report"; `packaging.md:284` drops the bullet. Groups in `docs/api.dox`: Widgets, Layout, Theming and skins, Text, Editor kit, Game kit, Animation and effects, Input and gestures, Mobile, Accessibility, App and backends; put each public header's types in one group. Navigation: README first, then the guides, then Modules, Classes, Namespaces.
- [ ] **Step 4: Run** after adding `namespacewb_1_1sdl3.html`, `namespacewb_1_1vulkan.html` and `namespacewb_1_1code.html` to the site test's `EXPECT` list: `ctest --test-dir build-docs -R widgetbox_docs --output-on-failure` → all pass. Then serve `build-docs/docs/html` (`python3 -m http.server -d build-docs/docs/html 8765` locally, stopped afterwards) and screenshot the main page and `classwb_1_1Button.html` in light and dark, desktop and 390 px width; attach the paths in the report.
- [ ] **Step 5: Commit** `docs: guides on the site, groups and navigation`.

### Task 5: The undocumented-entry gate

**Files:**
- Create: `cmake/docs/check_undocumented.cmake`, `tests/docs/undoc/` fixtures (small warning logs and baselines), `tests/docs/check_undocumented_tests.cmake` driver
- Modify: `tests/docs/CMakeLists.txt`, `cmake/WidgetBoxDocs.cmake` (targets below)

**Interfaces:**
- Produces: `cmake -DLOG=<doxygen-warnings.txt> -DBASELINE=<file> [-DUPDATE=ON] -P cmake/docs/check_undocumented.cmake`. Key per entry = the text after `warning: ` with the file:line prefix removed, e.g. `Member setX(int) (function) of class wb::Slider is not documented.` Sorted, unique. Without `UPDATE`: fails listing `new undocumented:` keys not in the baseline and `stale baseline:` keys not in the log; any other `warning:` line fails as `other warning:`. With `UPDATE=ON`: writes the log's keys to `BASELINE`. Targets: `widgetbox_docs_check` (builds docs, runs the check against `docs/undocumented.txt`), `widgetbox_docs_baseline` (UPDATE).
- Note: these tests do not need Doxygen; register them in `tests/docs/CMakeLists.txt` outside the `WIDGETBOX_BUILD_DOCS` guard, so the normal CI jobs run them too.

- [ ] **Step 1: Write the failing tests** (ctest names): `widgetbox_docs_gate_clean` (log keys == baseline → pass), `widgetbox_docs_gate_new` (one extra key → fail, output contains `new undocumented:`), `widgetbox_docs_gate_stale` (baseline has a key the log lacks → fail, `stale baseline:`), `widgetbox_docs_gate_moved` (same keys, different file:line → pass), `widgetbox_docs_gate_other` (a `warning: unable to resolve reference` line → fail, `other warning:`), `widgetbox_docs_gate_update` (UPDATE writes the sorted keys; byte-compare). Use `WILL_FAIL`/`PASS_REGULAR_EXPRESSION` as the packaging tests do.
- [ ] **Step 2: Run** → fail (script missing).
- [ ] **Step 3: Implement** the script and the two targets.
- [ ] **Step 4: Run** `ctest --test-dir build -R widgetbox_docs_gate` (the plain `build/` dir) → 6 pass.
- [ ] **Step 5: Commit** `feat(docs): undocumented-entry baseline gate`.

### Task 6: Launch coverage and the baseline

**Files:**
- Modify: public headers (new `///` comments), `docs/undocumented.txt` (create via `widgetbox_docs_baseline`)

**Interfaces:**
- Consumes: Task 5's targets.

- [ ] **Step 1: List the launch set** from the warning log: every `Compound … is not documented` (≈65), plus members of `wb::Context`, `wb::Window`, `wb::App`, `wb::Theme`, `wb::Widget`, the backend interfaces (`PlatformBackend`, `RendererBackend`, `FontProvider`) and each widget type's constructors and `set…` members. Write the list into the report.
- [ ] **Step 2: Write the comments.** One to three lines of `///`, in the headers' existing voice (plain, present tense, says what the name does not: units, ranges, ownership, when signals fire). Group trivial getter/setter pairs with `///@{` … `///@}` under one comment. No filler: if the name says everything, leave it to the baseline.
- [ ] **Step 3: Generate the baseline:** `cmake --build build-docs --target widgetbox_docs_baseline`; then `--target widgetbox_docs_check` → passes. Record the final undocumented count (target: no `Compound` lines left).
- [ ] **Step 4: Verify** `cmake --build build-gcc && ctest --test-dir build-gcc` → 100 % pass, no new warnings; `ctest --test-dir build-docs -R widgetbox_docs` → pass.
- [ ] **Step 5: Commit** `docs: reference comments for every class and the main entry points; undocumented baseline`.

### Task 7: CI workflow and guide

**Files:**
- Create: `.github/workflows/docs.yml`
- Modify: `docs/guides/ci.md` (a "Docs" section: what the workflow does, the baseline, how to update it, and the two Pages switches), `tools/ci/run.cmake` (a `JOB=docs` that configures `build-ci-docs` with the Task 1 flags plus tests ON, builds `widgetbox_docs_check`, runs `ctest -R widgetbox_docs`)

**Interfaces:**
- Consumes: `widgetbox_docs_check`, the ctest names from Tasks 1, 4, 5.

- [ ] **Step 1: Local job first:** `cmake -DJOB=docs -P tools/ci/run.cmake` → fails before the `JOB=docs` branch exists, passes after.
- [ ] **Step 2: Write `docs.yml`.** Triggers: `push: branches: [main]`, `pull_request`, `workflow_dispatch`. `permissions: contents: read` at top; `pages: write` and `id-token: write` on `deploy` only. `concurrency: group: docs-${{ github.ref }}`, cancel in progress except on main. Job `build` (`ubuntu-26.04`): checkout; download `https://github.com/doxygen/doxygen/releases/download/Release_1_18_0/doxygen-1.18.0.linux.bin.tar.gz`, check its SHA-256 (compute it once locally and pin it in the workflow), put `bin/` on PATH; run `cmake -DJOB=docs -P tools/ci/run.cmake`; `actions/upload-pages-artifact` with `build-ci-docs/docs/html` (pin actions by full commit SHA, as `ci.yml` does if it does; else by major tag like ci.yml). Job `deploy`: `needs: build`, `if: github.ref == 'refs/heads/main' && github.event_name != 'pull_request' && vars.WB_PAGES_ENABLED == 'true'`, `environment: github-pages`, `actions/deploy-pages`.
- [ ] **Step 3: Lint:** `python3 -I -c "import yaml,sys; yaml.safe_load(open('.github/workflows/docs.yml'))"` if PyYAML exists, else review by eye against `ci.yml`'s style; confirm `ci.yml` is unchanged (`git diff --stat .github/workflows/ci.yml` empty).
- [ ] **Step 4: Write the `ci.md` section** and run the local job once more → pass.
- [ ] **Step 5: Commit** `ci: docs workflow (build, baseline gate, Pages deploy when enabled)`.
