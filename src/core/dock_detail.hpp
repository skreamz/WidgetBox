#pragma once
// Internal docking helpers (not installed): the drop overlay of a dock drag.
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "widgetbox/dock.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb::detail {

// The feedback of a dock drag in one window: the preview rectangle (part "preview") and the
// markers (part "marker", the one in use "markerHot"), painted over the window's content. A child
// of the window's overlay, filling it, never hit-test visible, typeName "DockDropOverlay".
//
// One per window per drag (P21): created at the first dragOver of a dock area in that window
// (DockArea::showDrop), placed after the floating frames and before every other overlay child;
// emptied when its area is left (DockArea::dragLeave, a refusal, the drop); it removes itself
// from its own afterLayout() once no dock area of its window is the target or no drag runs.
// Moving between areas of one window reuses it. The tab bar under the pointer shows its insert
// caret through the overlay, which clears it when the feedback changes or goes.
class DockDropOverlay final : public Widget {
public:
    DockDropOverlay();
    ~DockDropOverlay() override;

    std::string_view typeName() const override { return "DockDropOverlay"; }

    // The area whose feedback shows (null: none).
    DockArea* area() const { return area_; }
    // The preview rect in window units (empty: none), the markers' rects and the one in use.
    Rect preview() const { return preview_; }
    std::span<const Rect> markers() const { return markers_; }
    std::optional<std::size_t> hot() const { return hot_; }

    // Shows `area`'s feedback (a marker per rect, sides[i] its glyph); `bar` (may be null) shows
    // its insert caret at `insert`. No user code.
    void show(DockArea& area, Rect preview, std::vector<Rect> markers, std::vector<DockSide> sides,
              std::optional<std::size_t> hot, TabBar* bar, std::optional<std::size_t> insert);
    // Empties it when `area` (null: any) is the one shown; it then goes at its afterLayout.
    void clear(const DockArea* area = nullptr);

    // The window's overlay for a dock drag; created (after the frames) when `create`.
    static DockDropOverlay* of(Window& w, bool create);

protected:
    std::span<const std::string_view> styleParts() const override;
    void paintContent(Painter& p) override;
    void afterLayout() override;

private:
    void setBar(TabBar* bar, std::optional<std::size_t> insert);

    DockArea* area_ = nullptr;
    ScopedConnection areaGone_;
    TabBar* bar_ = nullptr;
    ScopedConnection barGone_;
    Rect preview_{};
    std::vector<Rect> markers_;
    std::vector<DockSide> sides_;
    std::optional<std::size_t> hot_;
};

}  // namespace wb::detail
