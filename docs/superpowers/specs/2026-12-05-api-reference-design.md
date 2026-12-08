# API reference site: design

Status: approved by the user (2026-12-05). Implemented; published to GitHub Pages on 2026-12-08. This extends the overall design
(`docs/superpowers/specs/2026-10-21-widgetbox-design.md`, §8 Quality bar: "API reference generated
from headers"). That document and the Layer 1–4 guarantees still bind everything not changed here.

## 1. Intent

WidgetBox is going to be released to the public as open-source software. People need a reference
they can browse on the web: someone deciding whether to use the library, and someone already using
it who needs to look up a class or function. The reference is built from the public headers, so it
stays accurate as the code changes. It is hosted on GitHub Pages and linked from the README.

The release carries a "made with Claude" note in **bold capital letters** (user).

## 2. Goals

1. A website, built from `include/widgetbox/**.hpp`, with a page for every public class, struct,
   enum, free function and alias in namespace `wb` (and its public sub-namespaces such as
   `wb::sdl3`, `wb::vulkan`, `wb::code`). Each entry shows the explanation already written in the
   headers, not only the signature. An entry on its namespace or group page is enough for free
   functions, aliases and enumerators; classes and structs get their own page (builder's call).
2. The 18 guides in `docs/guides/` and the README appear on the same site as pages, with their
   links between each other working. Names in guides and comments (`Widget::setTooltip`) link to
   their reference entries where Doxygen can resolve them.
3. A clean, modern, readable look on desktop and phone, with light and dark modes.
4. The note **MADE WITH CLAUDE** in bold capitals near the top of the README and in the header of
   every page of the site (user wording; see §7).
5. Local build: `cmake -DWIDGETBOX_BUILD_DOCS=ON` and the `widgetbox_docs` target write the site to
   `<build>/docs/html`.
6. CI builds the site on every push to main and on pull requests, fails when the public API gains a
   new undocumented entry (§6.4) or Doxygen warns otherwise, and deploys to GitHub Pages from main.

## 3. Non-goals

- New prose: the guides are not rewritten, except that the few sentences linking to maintainer
  notes (`docs/superpowers/notes/…`; two in the guides, one in the README) are removed or reworded
  so they do not point at files outside the site (builder's call, from §4). Header comments are
  reworded only where §6.2 requires.
- Versioned docs (one site per release). The site tracks main. A version selector can come later.
- Search beyond what Doxygen's built-in client-side search provides.
- Documenting `src/`, tests, tools or examples' internals.
- Making the repository public or enabling Pages: those are the user's release steps (§8).

## 4. Anti-goals: it fails if…

- maintainer notes reach the public site: stage history ("Before Layer 1e…", "(Layer 2a-2)"),
  references to plans, reviews or follow-up notes;
- `wb::detail`, private members or implementation headers show up as if they were API;
- explanations attach to the wrong declaration (a comment written for one item shown on its
  neighbour);
- the header comments and the website say different things (one source of truth: the headers);
- the build needs a Python toolchain, a network fetch at build time other than the pinned theme,
  or anything not already allowed by the project's dependency rules;
- the docs CI job slows down or breaks the existing CI jobs.

## 5. Constraints

- Doxygen ≥ 1.10 (the local machine has 1.18.0). `find_package(Doxygen)`; when it is missing and
  `WIDGETBOX_BUILD_DOCS` is ON, configure fails with a clear message.
- `WIDGETBOX_BUILD_DOCS` defaults to OFF, so library users never need Doxygen.
- Theme: doxygen-awesome-css (MIT), pinned to an exact release, fetched with `FetchContent` like the
  other dependencies (CSS and JS only; no system-package override needed).
- License text for the theme ships with the site (MIT notice).
- Existing CI (`ci.yml`) stays as it is. The docs run in their own workflow, `docs.yml`, on
  `ubuntu-latest`, so a docs failure never hides a build failure and the cost is one small job.
- Pushes to main follow the project's rules: the docs commit is pushed after a stage merge with
  green tests, like any other stage.

## 6. Approaches

Considered:

- **A. Doxygen, with the header doc comments converted to `///` (chosen).** A one-off script turns
  the comment block directly above each declaration into `///`, and a human-reviewed pass removes or
  rewords maintainer notes. Headers and site then say the same thing, and new code uses `///`.
  Cost: one large comment-only diff across ~95 headers.
- **B. Doxygen with an input filter converting `//` at build time.** No header changes, but every
  `//` comment is published unreviewed, maintainer notes included, and attachment is less reliable.
  Rejected: fails §4's first and third points.
- **C. Doxygen XML into Sphinx/Breathe or MkDocs.** Prettiest combined site, but adds a Python
  toolchain and still needs A's conversion. Rejected: §4 (no Python), more to maintain.

The user left the choice to the builder's judgment ("whatever you think is best"); A was picked.

### 6.1 Comment conversion

- Rule: a run of `//` lines immediately above a declaration (class, struct, enum, enumerator,
  function, member, alias, variable, concept) with no blank line between becomes `///`. A trailing
  `// …` on the same line as a member or enumerator becomes `///< …`.
- Not converted: file-banner comments after `#pragma once` (they become `@file` briefs only in the
  headers whose banner describes the header to users), section dividers such as
  `// Drag and drop (drag_drop.hpp).`, comments inside function bodies, and everything in
  `include/widgetbox/detail/`.
- The script is a throwaway tool (kept in `tools/docs/`, so future maintainers can see how the
  conversion was done). Its output is reviewed by hand; the review, not the script, is the gate.
- `JAVADOC_AUTOBRIEF = YES`: the first sentence is the brief. No `@brief`/`@param` tags are added
  to existing comments; the prose style stays as it is.

### 6.2 What changes in the prose

- Removed or reworded: stage history and migration notes ("Before Layer 1e, … no longer compiles"),
  stage labels in comments ("(Layer 2b)"), and references to plans, reviews and follow-up notes.
  Migration notes that matter to users move to a `CHANGELOG`-style section only if a later release
  task asks for one; this design drops them from headers.
- Comments that are notes for maintainers (why an implementation works a certain way) stay as `//`
  so they remain in the source but not on the site.
- Nothing else is reworded.

### 6.3 Doxygen configuration

- `docs/Doxyfile.in`, configured by CMake. Key settings: `INPUT` = `include/widgetbox`, the guides,
  `README.md` (as the main page, `USE_MDFILE_AS_MAINPAGE`); `RECURSIVE = YES`;
  `EXCLUDE_PATTERNS = */detail/*`; `EXCLUDE_SYMBOLS = wb::detail wb::detail::*`;
  `EXTRACT_PRIVATE = NO`; `EXTRACT_ALL = NO`; `WARN_IF_UNDOCUMENTED = YES`; `WARN_AS_ERROR` in CI
  only; `GENERATE_TREEVIEW = YES`; `GENERATE_LATEX = NO`; `HTML_COLORSTYLE = TOGGLE` with
  doxygen-awesome's dark-mode toggle; `STRIP_FROM_INC_PATH` so includes read
  `#include <widgetbox/button.hpp>`.
- Guides: the relative links between guides (`](mobile.md)`) and from the README
  (`](docs/guides/theming.md)`) must resolve on the site. Doxygen ≥ 1.10 rewrites links to other
  input `.md` files; the builder verifies every guide link resolves and fixes the ones that do not.
- Optional parts: Doxygen parses the headers on their own, without SDL3, Vulkan, FreeType or
  HarfBuzz. `ENABLE_PREPROCESSING = YES` with `PREDEFINED` turning every optional feature on, so
  `wb::sdl3`, `wb::vulkan`, `wb::code` and the Android/iOS parts are all documented. The docs
  configure needs no backend dependency fetched (builder's call).
- Shaders (`include/widgetbox/shaders/*.glsl`) are not reference input; the effects guide already
  documents the custom-shader ABI.

### 6.4 Coverage check: a baseline gate (user, 2026-12-05)

Measured before conversion: about 4,300 undocumented public entries. About 1,940 have a `//`
comment that the conversion picks up; about 2,400 have none, including 65 classes and structs.

- At launch, every class and struct gets a comment (the 65 included), and so do the most-used entry
  points: the widget types' constructors and setters, `Context`, `Window`, `App`, `Theme` and the
  backend interfaces. Overrides that only restate the base (`typeName`, `role`, `measure`) inherit
  the base's documentation (`INHERIT_DOCS = YES`) rather than getting their own comment.
- The remaining undocumented entries go in a checked-in baseline list, `docs/undocumented.txt`,
  one stable key per entry (qualified name and signature, not file and line, so unrelated edits do
  not churn it).
- CI fails when Doxygen reports an undocumented entry not in the baseline, and when the baseline
  names an entry that is now documented or gone (so the list only shrinks and stays accurate). A
  helper target rewrites the baseline for a deliberate removal.
- Any other Doxygen warning (a broken reference, a bad command) fails the job.
- No filler comments: an entry gets a comment only when it says something the name does not.

### 6.5 Publishing

- `.github/workflows/docs.yml`: on push to main, pull requests and `workflow_dispatch`. Job `build`
  runs on `ubuntu-26.04` like `ci.yml`, installs an exact Doxygen release from its official
  tarball with a checked SHA-256 (the apt version drifts and would change the warning set under
  `WARN_AS_ERROR`; a CI-time download is not a build-time fetch, so §4 allows it; builder's call), configures
  with `-DWIDGETBOX_BUILD_DOCS=ON -DWIDGETBOX_BUILD_TESTS=OFF -DWIDGETBOX_BUILD_EXAMPLES=OFF`, builds
  `widgetbox_docs`, and uploads the site as a Pages artifact. Job `deploy` (main only) uses
  `actions/deploy-pages`.
- The deploy job runs only when repository variable `WB_PAGES_ENABLED` is `true`, so the workflow
  can land while the repo is private and Pages is off, and the build half still checks every push.

## 7. The "made with Claude" note (user)

- README: a line near the top, under the title: **MADE WITH CLAUDE** (bold, capitals).
- Site: the same text in bold capitals in the header of every page (Doxygen `HTML_HEADER` or
  `PROJECT_BRIEF` area), visible in light and dark mode and on phone width.
- Done with a small custom `HTML_HEADER` (doxygen-awesome documents this), generated once from the
  pinned Doxygen version and kept in `docs/`. `PROJECT_BRIEF` cannot be bold (builder's call).
- Exact placement within the header and any link target are left to the builder.

## 8. Release steps that stay with the user

GitHub Pages on a private repository needs a paid GitHub plan, and the site it serves is public
either way. Turning Pages on (Settings → Pages → Source: GitHub Actions), setting
`WB_PAGES_ENABLED=true`, and making the repository public are the user's decisions and actions.
Until then the docs workflow builds and checks but does not deploy.

The user will test the library personally before making it public (user, 2026-12-05). This work
ends with the site building locally and in CI; the release itself is a separate, later step.

## 9. Left to the builder

- the conversion script's language and exact heuristics (it is a one-off tool, not part of the build, so §4's no-Python rule does not apply to it);
- grouping of the reference (Doxygen `@defgroup` modules such as Widgets, Layout, Theming, Text,
  Editor kit, Game kit, Mobile, Backends) and the site's navigation order;
- the doxygen-awesome-css release and which of its extensions (dark-mode toggle, copy button,
  paragraph links) to enable;
- how to verify links between guides (a check script or Doxygen warnings).
