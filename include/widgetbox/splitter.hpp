#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "widgetbox/event.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

// Panes side by side (Horizontal) or stacked (Vertical), with a draggable handle between each
// two visible panes. typeName "Splitter", Role::Splitter, part "handle". The panes are its
// children; a hidden pane takes no space and drops its handle.
//
// Layout: each visible pane gets its main size (along the orientation) and the full cross size;
// the handles, handleThickness() thick, sit between them. The main sizes always add up to the
// room left after the handles (0 or more):
// - A new pane starts at its preferred size; setSizes replaces every visible pane's size at the
//   next layout (entry i for visible pane i; missing entries use the preferred size, extra ones
//   are ignored, NaN and negative ones count as 0), scaled to fit (shared equally when all are 0).
// - When the room changes (a resize, a pane shown, hidden, added or removed), the panes with
//   layout().stretch > 0 absorb the change in proportion to their stretch. With none (or once
//   they all reach their minimums), every pane scales in proportion to its size.
// - No pane goes below its layout().minSize along the axis, unless the room is below the sum of
//   the minimums: then every pane gets its minimum scaled down in proportion (0 with no room),
//   never a negative size. maxSize is not applied.
// Its measure is the sum of the visible panes' preferred main sizes plus the handles, across the
// largest preferred cross size.
//
// Dragging: a mouse or pen press within the handle (or within 3 of its centre line, for a
// handle thinner than 6), or a touch within 8 of the centre line (claimed over the panes), drags
// that handle. It captures the pointer; the handle follows the pointer's travel from the press,
// also outside the window. Only the two neighbouring panes change, each kept at its minimum or
// more (when their two minimums do not fit in their sum, the handle does not move).
// handleMoved(i) fires for each move that changed the sizes; sizesChanged fires when the drag
// ends (release or cancel) with sizes different from where it began. A drag ends early, as if
// released, when one of its two panes is removed or hidden or stops being next to the other;
// a drag whose capture was dropped (the splitter hidden, disabled or moved to another window)
// ends at the splitter's next layout, sizesChanged following that layout. Another pointer's
// press on a handle during a drag is consumed without taking it over.
//
// The cursor is ResizeH (ResizeV when vertical) over a handle and while dragging, Arrow
// elsewhere on the splitter. The handle hovered or dragged last is painted with the animated
// "handle" part style (background over the whole handle, then a centred line borderWidth wide
// in border); the others use the part's resting style for the splitter's state without Hovered
// and Pressed. Keyboard resizing is deferred to Layer 2c.
class Splitter : public Widget {
public:
    explicit Splitter(Orientation o = Orientation::Horizontal) : orientation_(o) {}

    Orientation orientation() const { return orientation_; }
    // The visible panes' main sizes after the last layout (as a drag moves them).
    std::vector<float> sizes() const { return sizes_; }
    // Applied at the next layout, scaled to fit; sizesChanged follows that layout.
    Splitter& setSizes(std::vector<float> sizes);
    // Default 6. Non-finite or negative values count as 0.
    Splitter& setHandleThickness(float t);
    float handleThickness() const { return thickness_; }

    // During a drag: the index of the handle that moved (handle i lies between visible panes i
    // and i + 1).
    Signal<std::size_t> handleMoved;
    // At the end of a drag that changed the sizes, and after a layout that applied setSizes.
    Signal<> sizesChanged;

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    PlatformBackend::Cursor cursor() const override;
    std::string_view typeName() const override { return "Splitter"; }
    Role role() const override { return Role::Splitter; }

protected:
    void paintContent(Painter& p) override;
    bool claimsPointerAt(Vec2 p, PointerType type) const override;
    std::span<const std::string_view> styleParts() const override;
    void afterLayout() override;

private:
    // A pane's remembered main size, kept while it is hidden. The pointer is only compared.
    struct Want {
        const Widget* pane;
        float size;
    };
    struct Drag {
        std::size_t handle = 0;
        const Widget* a = nullptr;  // the panes before and after the handle (compared only)
        const Widget* b = nullptr;
        PointerType type = PointerType::Mouse;
        std::uint64_t id = 0;
        float start = 0;      // the pointer's main coordinate at the press (or the last rebase)
        float last = 0;       // the pointer's main coordinate at its last event
        float a0 = 0, b0 = 0; // the two panes' sizes then
        std::vector<float> begin;  // sizes() when the drag began
    };

    float mainOf(Vec2 p) const { return orientation_ == Orientation::Horizontal ? p.x : p.y; }
    // The handle whose hit zone holds p for that pointer type, or npos.
    std::size_t handleAt(Vec2 p, PointerType type) const;
    Rect handleRect(std::size_t i) const;
    // Whether the drag's two panes are still visible children, next to each other in sizes(),
    // and if so where.
    bool dragPanesValid(std::size_t& handle) const;
    // Ends the drag; emits sizesChanged when the sizes differ from where it began (user code).
    void endDrag();
    void setHover(std::size_t h);
    float remembered(const Widget& pane) const;
    void remember(const Widget& pane, float size);

    Orientation orientation_;
    float thickness_ = 6;
    std::optional<std::vector<float>> pending_;  // setSizes, until the next layout
    bool emitPending_ = false;                   // sizesChanged after the layout that applied it
    std::vector<Want> want_;
    std::vector<float> sizes_;          // as of the last layout (and drag)
    std::vector<const Widget*> panes_;  // the visible panes of the last layout (compared only)
    std::vector<float> handles_;        // each handle's start, relative to bounds()
    std::optional<Drag> drag_;
    std::size_t hover_ = Widget::npos;   // the handle under the pointer, from its last event
    std::size_t active_ = Widget::npos;  // the handle hovered or dragged last (animated style)
};

}  // namespace wb
