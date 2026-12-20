# Toast placement and Label text alignment: design

Date: 2026-12-20. Status: approved by the user (2026-12-20). A small change: two additive library
features, wanted before 1.0.

## Intent

A library user building a racing game reported two gaps:

- **Toasts:** `wb::notify` toasts always stack from the bottom-right corner. On phones, the bottom
  right holds the game's touch pedals; on the desktop, it holds the speedometer. The game draws
  its own top-centre card instead of using toasts.
- **Labels:** a Label always lays its text out from the start edge. To centre a label, the game
  wraps it in a Column with `crossAlign = Center`. That only works for single-line text, and it
  adds a container for every label.

Our own showcase examples (media_player, inventory) ran into the toast limit too.

Success means two things. The game can show organiser messages as standard toasts at top centre
during races and bottom right in menus. And it can centre or right-align labels, including each
line of wrapped text, without wrapper containers.

## Goals

- **Toast placement per window:**
  - `wb::setToastPlacement(Window&, ToastPlacement)` and `wb::toastPlacement(const Window&)`.
  - `ToastPlacement { Align horizontal = Align::End; Align vertical = Align::End; Insets inset{16, 16, 16, 16}; }`.
  - Start, Center and End anchor the stack on each axis. `Align::Fill` counts as End on both axes.
- **Stacking away from the anchored edge:**
  - From the bottom (End), toasts stack upward, as today, with the newest nearest the bottom.
  - From the top (Start), toasts stack downward, with the newest nearest the top.
  - Centred vertically, the visible toasts form one block centred in the stack's area, with the newest at the bottom of the block.
  - Horizontally, toasts are placed at the left, centre or right of the inset area.
- **Live changes:** changing the placement re-places the toasts already showing on the next layout. Hidden, waiting and timer behaviour are unchanged.
- **Inset:** replaces the fixed 16 margin. Toast width stays 360, or the inset area's width when that is narrower. Inset values that are negative or not finite count as 0.
- **Label alignment:**
  - `Label& Label::setTextAlign(Align)` and `Align Label::textAlign() const`.
  - Start (the default), Center and End align each line within the label's content box; Fill counts as Start.
  - With wrap on, each line is aligned on its own. Without wrap, the single line (elided or not) is aligned.
  - Measuring is unchanged: alignment never changes a label's size.
- **Compatibility:** existing apps look and behave exactly as before, since the defaults reproduce today's layout.

## Non-goals

- No per-toast placement override: mixed anchors would need several stacks at once.
- No toast width setting and no slide animations.
- No text alignment from theme files yet, and no justify. Both can be added later without breaking anything.
- No alignment for other text widgets (Button, TextEdit and so on).

## Anti-goals

- Any change to existing apps' layout or to the public text API (`TextOptions`, `GlyphRun`).
- A pixel or behaviour change for default toasts or Labels.

## Approaches

- **Toasts:**
  - **Chosen:** a per-window setting applied by the existing ToastStack's arrange.
  - Rejected: a per-toast option, since it needs several stacks; and both together, which the user does not need.
- **Label:**
  - **Chosen:** a widget property, like the existing `setWrap` and `setElide`.
  - Rejected: a theme Style property, a larger surface and not asked for.
  - Per-line alignment is done inside the library's internal text painting (`src/core/widget_text.cpp`, `paintRun`): it groups the shaped glyphs by line and offsets each line. The public `TextOptions` and the text backends are left untouched.

## Constraints

- C++26, with the repo's warnings, held to the clang 20 and gcc 15 minimums. Check new code with g++-15 `-fsyntax-only` and with local clang `-Werror`. The project-memory traps apply (MSVC C4244, clang `-Wimplicit-int-float-conversion`, C++26-only library calls).
- **Docs:** new public API gets Doxygen comments, so `docs/undocumented.txt` must not grow. Update `toast.hpp`'s layout paragraph and Label's documentation.
- **Tests:** doctest cases in the existing toast and Label test files. Toast positions are checked for each anchor, both stacking directions, the inset, a narrow window, and a live change. For Labels, the line offsets are checked for Center and End, with wrap and without, by inspecting the draw list's glyph positions (as other text tests do), not by pixel comparisons.

## Left to the builder

- How `paintRun` finds line boundaries in a `GlyphRun`: by the glyph rows' y, or from data the shaper already keeps. The goal is the right width for each line, with trailing spaces ignored.
- Where the placement is stored: on the Window, or on its ToastStack, created on demand.
- Whether a demo changes: optional. If an example already shows toasts, showing a top-centre one there is welcome but not required.
