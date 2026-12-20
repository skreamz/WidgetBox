# Toast placement and Label text alignment: implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Toasts can be anchored anywhere in their window with an inset. A Label can centre or right-align its text, each wrapped line on its own.

**Architecture:**
- The window's existing ToastStack (`src/core/toast.cpp`) reads a per-window `ToastPlacement` in `arrange` and in its anchors/offsets.
- Label passes a new `textAlign_` to the internal `detail::paintText`.
- `paintRun` (`src/core/widget_text.cpp`) aligns each line of a wrapped GlyphRun by offsetting that line's glyph quads. Public text types are unchanged.

**Tech Stack:** C++26, doctest, CMake/Ninja (`build-gcc`, `build-clang`).

**Spec:** docs/superpowers/specs/2026-12-20-toast-placement-label-align-design.md

## Global Constraints

- **Additive only.** With the defaults, existing apps look and behave exactly as before. `TextOptions` and `GlyphRun` do not change.
- **ToastPlacement default:**
  ```cpp
  ToastPlacement { Align horizontal = Align::End; Align vertical = Align::End; Insets inset{16, 16, 16, 16}; }
  ```
  `Align::Fill` counts as End on both axes. Inset values that are negative or not finite count as 0.
- **Toast width:** 360, or the inset area's width when that is narrower. The gap stays 8 and the most shown stays 4.
- **Label:** `Align::Fill` counts as Start. Alignment never changes a label's measured size.
- **Docs:** every new public member gets a Doxygen comment, and `docs/undocumented.txt` must not grow.
- **Portability:**
  - Clean under the repo warnings with gcc 16.
  - `/usr/bin/g++-15 -fsyntax-only` on changed .cpp files.
  - Local clang `-Werror`, using `ninja -C build-clang -t commands <target>`: keep only the `clang++ ... -c` lines, drop -MD/-MT/-MF and `@…modmap`, and send `-o` to /dev/null.
  - Float literals and `static_cast<float>` wherever an int meets a float (MSVC C4244, clang -Wimplicit-int-float-conversion).
  - No C++26-only library calls such as heterogeneous `map::at`.
- **Git:**
  - Commit trailer, exactly:
    ```
    Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
    Claude-Session: https://claude.ai/code/session_01QXvxqez1FtzKfVmTS4kZNE
    ```
  - Stage files by name. Never push, merge or force.

## Review Focus

1. **A window narrower than 360 plus the inset**, for top-centre and other anchors. Toasts shrink to the inset area and never sit outside it (Task 1, `"toast placement in a narrow window"`).
2. **Placement changed while toasts are showing.** They move on the next update; nothing is lost or re-timed (Task 1, `"changing the placement moves shown toasts"`).
3. **A wrapped label whose lines end in spaces.** Centre and End ignore trailing spaces, because spaces have no quad and line width comes from glyph extents (Task 2, `"wrapped End alignment ignores trailing spaces"`).
4. **An elided single-line label with Center.** It still fills the box and aligns no differently than Start, since the run is as wide as the box (Task 2, `"an elided label aligns like Start"`).
5. **A label wider than its text but not wrapped, then resized.** Centre follows the new width on the next paint, with no stale offset (Task 2, `"centred label follows a width change"`).

---

### Task 1: Toast placement per window

**Files:**
- Modify: `include/widgetbox/toast.hpp`: the `ToastPlacement` struct, the two functions, and the class doc's Layout paragraph.
- Modify: `src/core/toast.cpp`: ToastStack's anchors/offsets and `arrange`; storage for the placement.
- Modify: `src/core/toast_detail.hpp`, if storage or access needs it.
- Test: `tests/core/test_toast.cpp`.

**Interfaces:**
- Produces, in namespace `wb`:
  ```cpp
  struct ToastPlacement { Align horizontal = Align::End; Align vertical = Align::End; Insets inset{16, 16, 16, 16}; };
  void setToastPlacement(Window& w, ToastPlacement p);
  ToastPlacement toastPlacement(const Window& w);
  ```
  `toastPlacement` returns the stored value as set. Cleaning negative or non-finite insets to 0 happens when it is used, not when it is stored.

- [ ] **Step 1: Write the failing tests** in `tests/core/test_toast.cpp`. Use the existing `Fixture` (window 800x600) and `f.ctx.update(0)` after changes.
  - `"toastPlacement defaults to the bottom right with an inset of 16"`: `toastPlacement(f.win)` has horizontal == End, vertical == End, and inset {16,16,16,16}.
  - `"top-centre toasts stack downward, newest at the top"`:
    - Set `{Center, Start, {16,16,16,16}}` and notify a, b, c.
    - `c.bounds().y == 16`, `b.bounds().y == c.bounds().y + c.bounds().h + 8`, `a.bounds().y == b.bounds().y + b.bounds().h + 8`.
    - Each `x == (800 - 360) / 2.f` (= 220), with `w == 360`.
  - `"top-left and bottom-left anchors"`:
    - `{Start, Start}` puts the toast's x at 16 and its y at 16.
    - `{Start, End}` puts its x at 16, with its bottom at 584.
  - `"vertically centred toasts form one centred block"`:
    - Set `{End, Center}` and notify a and b.
    - The block runs from `a.y` to `b.y + b.h`. Its centre is at 300, within 0.5.
    - The newest (b) is below a, 8 apart.
    - `b.x + b.w == 784`.
  - `"the inset replaces the margin"`:
    - Set `{End, End, {10, 20, 30, 40}}`.
    - The toast's right edge is at 770 and its bottom at 560.
  - `"bad insets count as 0"`:
    - Set inset `{-5, NaN, inf, -1}` with `{End, End}`.
    - The right edge is at 800 and the bottom at 600.
  - `"Fill counts as End"`: `{Fill, Fill}` places the toast like the default (right edge 784, bottom 584).
  - `"toast placement in a narrow window"`:
    - Use `Fixture f({300, 400})` and `{Center, Start}`.
    - `w == 300 - 32` (= 268) and `x == 16`.
  - `"changing the placement moves shown toasts"`:
    - Notify one toast with `seconds = 4`, update 1 second, then set `{Center, Start}` and update(0).
    - The toast's y is 16.
    - It is still shown and closes after 3 more seconds (`f.ctx.update(3.01)` sees it closed; reuse the file's closed-check pattern).

- [ ] **Step 2: Run the tests and check they fail.** Run `cmake --build build-gcc --target widgetbox_core_tests 2>&1 | tail -3` (or the test target that holds test_toast.cpp; find it with `grep -rn test_toast tests/CMakeLists.txt`). Expected: a compile error, because `setToastPlacement` is not declared.

- [ ] **Step 3: Implement it.** Store the placement where ToastStack can read it: on the stack, created on demand by `setToastPlacement`, or in a per-window map. `setToastPlacement` calls `invalidateLayout()` on the stack.
  - **Stack area:** anchors stay {0,0,1,1}; offsets come from the cleaned inset `{l, t, -r, -b}`.
  - **Width:** `w = min(360, b.w)`.
  - **x:** Start gives `b.x`, Center gives `b.x + (b.w - w) / 2`, End and Fill give `b.x + b.w - w`.
  - **y, End:** today's loop, newest (last child) first, upward from the bottom.
  - **y, Start:** newest first, downward from `b.y`.
  - **y, Center:** first sum the visible heights plus gaps (H). Start at `b.y + (b.h - H) / 2` and place in child order (oldest at the top, newest at the bottom).
  - Keep the waiting/resume logic exactly as it is.
  - Update the Layout paragraph of `Toast`'s doc comment and the file's top comment. Add Doxygen comments to `ToastPlacement`, `setToastPlacement` and `toastPlacement`.

- [ ] **Step 4: Run the tests and check they pass.** Run `ctest --test-dir build-gcc -R "toast" --output-on-failure`. Expected: all pass, including the existing toast tests unchanged.

- [ ] **Step 5: Run the portability checks** on `src/core/toast.cpp` and `tests/core/test_toast.cpp`: g++-15 `-fsyntax-only` and clang `-Werror`, per the Global Constraints. Expected: no output.

- [ ] **Step 6: Commit.**
  ```bash
  git add include/widgetbox/toast.hpp src/core/toast.cpp tests/core/test_toast.cpp   # plus toast_detail.hpp if changed
  git commit -m "feat(core): toast placement per window: anchor, inset and stacking direction"
  ```

### Task 2: Label text alignment, per line when wrapped

**Files:**
- Modify: `include/widgetbox/widgets.hpp`: Label's `setTextAlign`, `textAlign`, the `textAlign_` member, and its doc.
- Modify: `src/core/widgets.cpp:71`: pass `textAlign_` instead of `Align::Start`.
- Modify: `src/core/widget_text.cpp`: per-line alignment in `paintRun`.
- Modify: `src/core/widget_text.hpp`: the comment on `paintText`, to say alignment is per line.
- Test: `tests/core/test_widgets.cpp`.

**Interfaces:**
- Produces:
  ```cpp
  Label& Label::setTextAlign(Align a);   // invalidates paint only, not layout
  Align Label::textAlign() const;        // default Align::Start
  ```
- `detail::paintText(..., Align h, ...)` now aligns each line of a multi-line run on its own. Other callers pass one-line runs, so they are unaffected. Grep the callers to confirm; if any passes a wrapped run with Center or End, note it in the report.

- [ ] **Step 1: Write the failing tests** in `tests/core/test_widgets.cpp`.
  - **Helper:** add `std::vector<std::pair<float,float>> glyphRows(const wb::DrawList&)`. It groups the glyph quads (texture `kGlyphAtlas`) by their top y, rounded to 0.5, and returns each row's (minX, maxX) from top to bottom.
  - **Setup:** each test builds a Context, a window, and a Label in a fixed-width parent, as nearby Label tests do. It sets the label's width with a fixed `layout().preferred.w`, and reads the content box from `bounds()` minus the style padding.
  - `"Label textAlign defaults to Start"`: `textAlign() == Align::Start`.
  - `"a centred label centres its line"`:
    - Text "Hi" in a 200-wide label, with `setTextAlign(Center)`.
    - The single row satisfies `(minX + maxX) / 2 ≈ content.x + content.w / 2`, within 1.
  - `"an End label ends at the content's right edge"`: the row's maxX ≈ `content.x + content.w`, within 1.
  - `"wrapped Center aligns each line"`:
    - Wrap on, width 120, text "one two three four five six seven".
    - There are at least 2 rows, and every row's centre ≈ the content centre, within 1.
    - The rows' widths are not all equal, so the test proves the lines are aligned one by one.
  - `"wrapped End alignment ignores trailing spaces"`: the same text with wrap and End; every row's maxX ≈ the content's right edge, within 1.
  - `"an elided label aligns like Start"`:
    - Elide on, text far wider than 80, width 80.
    - With Center, the first glyph's x equals the Start case's, within 0.5.
  - `"centred label follows a width change"`:
    - Centre the label at width 200 and paint.
    - Change `preferred.w` to 300, then update and paint.
    - The row centre ≈ the new content centre.
  - `"alignment does not change the measured size"`: `measure` is the same for Start, Center and End.

- [ ] **Step 2: Run the tests and check they fail.** Build the test target that holds test_widgets.cpp. Expected: a compile error, because `setTextAlign` is not a member.

- [ ] **Step 3: Implement it.**
  - **Label:** add `textAlign_`, the setter and the getter. The setter calls `invalidatePaint()`, or this codebase's paint-only invalidation. Map Fill to Start where it is used. Pass `textAlign_` at `widgets.cpp:71`.
  - **paintRun, single line** (`run.lineCount <= 1`): keep today's whole-run offset.
  - **paintRun, several lines:**
    - Group the glyph indices by line, using each `dst` rect's top y (rows share one y in a run).
    - Each line's width is `maxRight - minLeft` of its quads, from `dst`. Spaces have no quad, so trailing spaces drop out.
    - Offset each line by `(box.w - lineW) * f`, where f = 0, 0.5 or 1.
    - Pass `p.glyphRun` an adjusted copy of the run with the shifted `dst`. If profiling shows the copy costs too much, draw line by line, but a copy only when h is Center or End is acceptable.
    - Start keeps the cached run untouched, so it costs nothing.
  - **Docs:** update the comment in `widget_text.hpp`, and add Doxygen comments to the two Label members, saying alignment is per line with wrap and that Fill counts as Start.

- [ ] **Step 4: Run the tests and check they pass.** Run `ctest --test-dir build-gcc -R "Label|label" --output-on-failure`, then the whole suite with `ctest --test-dir build-gcc -j16`. Expected: all pass, and grepping the output for "runtime error" finds nothing.

- [ ] **Step 5: Run the portability checks and the docs check.**
  - g++-15 and clang `-Werror` on the changed .cpp files.
  - Build `widgetbox_docs` if `build-docs` is configured; otherwise check that every new public member has a `///` comment.
  - `git diff docs/undocumented.txt` shows no additions.

- [ ] **Step 6: Commit.**
  ```bash
  git add include/widgetbox/widgets.hpp src/core/widgets.cpp src/core/widget_text.cpp src/core/widget_text.hpp tests/core/test_widgets.cpp
  git commit -m "feat(core): Label text alignment, each wrapped line aligned on its own"
  ```
