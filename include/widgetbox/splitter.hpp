#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/event.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

/// @addtogroup layout
/// @{

/// Panes side by side (Horizontal) or stacked (Vertical), with a draggable handle between each
/// two visible panes. typeName "Splitter", Role::Splitter, part "handle". The panes are its
/// children; a hidden pane takes no space and drops its handle. In a right-to-left layout the first
/// pane of a Horizontal one is at the right; sizes() keep their order, so sizes saved in one
/// direction fit the other.
///
/// Layout: each visible pane gets its main size (along the orientation) and the full cross size;
/// the handles, handleThickness() thick, sit between them. Each pane has a desired size, kept
/// apart from the size it is laid out at:
/// - A new pane desires its preferred size. setSizes sets every visible pane's desired size at
///   the next layout (entry i for visible pane i; missing entries use the preferred size, extra
///   ones are ignored, NaN and negative ones count as 0), scaled to fit (shared equally when all
///   are 0). A drag sets every visible pane's desired size to the size it is laid out at, with the
///   two dragged panes at their new sizes.
/// - When the room changes (a resize, a pane shown, hidden, added or removed), the desired sizes
///   change to fill it: the panes with layout().stretch > 0 absorb the change in proportion to
///   their stretch (their desired size may go below their minimum, or below 0); with none, every
///   pane scales in proportion to its desired size (with no room at all they are left as they
///   were). While a pane is hidden, the visible panes fill the room this way without changing
///   their desired sizes, so a pane shown again (a stretch pane, or every pane after a
///   "maximize") comes back at its earlier size, and a resize meanwhile goes to the stretch panes
///   then. setSizes and drags still set the desired sizes of the visible panes. A pane shown
///   again gets its desired size back at once: the other visible panes give way in proportion to
///   their stretch (when any has some) or to their desired sizes, so a drag or setSizes while it
///   was hidden does not leave it at its minimum.
/// - The laid-out sizes are the desired sizes clamped to the minimums (layout().minSize along the
///   axis): a pane below its minimum gets it, and the others give way in proportion to their
///   size, none below its own minimum. When the room is below the sum of the minimums, every
///   pane gets its minimum scaled down in proportion (0 with no room). No size is negative, and
///   they add up to the room left after the handles. maxSize is not applied.
/// So shrinking the splitter below its minimums and growing it back gives the earlier sizes back.
/// A desired size is kept while its pane is hidden and forgotten when the pane is destroyed.
/// Its measure is the sum of the visible panes' preferred main sizes plus the handles, across the
/// largest preferred cross size.
///
/// Dragging: a mouse or pen press within the handle (or within 3 of its centre line, for a
/// handle thinner than 6), or a touch within 8 of the centre line (claimed over the panes), drags
/// that handle. It captures the pointer; the handle follows the pointer's travel from the press,
/// also outside the window. Only the two neighbouring panes change, each kept at its minimum or
/// more (when their two minimums do not fit in their sum, the handle does not move). A handle
/// held at a minimum stays there until the pointer comes back to where the clamping began, also
/// when a layout moves the panes during the drag. handleMoved(i) fires for each move that
/// changed the sizes. A drag ends:
/// - on the release or a cancel, as it does when one of its two panes is removed or hidden or
///   stops being next to the other (at the next event of its pointer); sizesChanged fires there
///   when a move changed the sizes and sizes() differs from where the drag began (a pane shown,
///   hidden or removed during the drag, or a resize, is a refill and does not count);
/// - at once when its capture is dropped (the splitter or an ancestor hidden or disabled, moved
///   to another window or being removed, or a Window::pushModal that leaves it outside the modal
///   region; Widget::captureDropped). sizesChanged then follows, on the same terms, in
///   afterLayout() after the next update.
/// Another pointer's press on a handle during a drag is consumed without taking it over.
///
/// The cursor is ResizeH (ResizeV when vertical) over a handle and while dragging, Arrow elsewhere
/// on the splitter; a drag keeps ResizeH (ResizeV) wherever the pointer goes, since the capturing
/// widget owns the cursor (Widget::cursor). The handle hovered or dragged is painted with the
/// animated "handle" part style (background over the whole handle, then a centred line borderWidth
/// wide in border); the others use the part's resting style for the splitter's state without
/// Hovered, Pressed and Focused. The handle last hovered or dragged keeps the animated style after
/// the pointer leaves it, so it fades out over the part's transition (moving straight from one
/// handle to another, or to the splitter's own area, snaps the first back; while the splitter is
/// focused there is no fade, and its current handle stays lit).
///
/// Keyboard: a Splitter is focusable while it has a handle and a tab stop (or focus); it skips Tab
/// unless setTabStop(true); a pointer press on a handle makes it the current handle without taking
/// focus (so resizing never blurs the widget being typed in), and focusHandle(i) focuses the
/// splitter with handle i current. While focused, Left/Right (Up/Down when vertical) move the
/// current handle that way by kKeyStep, PageUp/PageDown (PageDown grows the pane before the handle)
/// by kKeyPageStep and Home/End to the limits (pane before the handle at its minimum, pane after it
/// at its minimum), within the two panes' minimums; with a tab stop, Tab (Shift+Tab) moves to the
/// next (previous) handle before leaving, and Shift+Tab into the splitter starts at the last
/// handle. An arrow key that cannot move the handle is not consumed (spatial navigation goes on).
/// The current handle follows its pane when panes are hidden, shown, added or removed. Each key
/// that changed the sizes emits handleMoved then sizesChanged (a key at a limit is consumed and
/// emits nothing); keys are ignored during a drag. The current handle of a focused splitter is
/// painted with the part's Focused state.
class Splitter : public Widget {
public:
    explicit Splitter(Orientation o = Orientation::Horizontal) : orientation_(o) {}

    Orientation orientation() const { return orientation_; }
    /// The visible panes' laid-out main sizes (clamped to their minimums), in child order, as of
    /// the last layout, or of the last drag move since then.
    std::vector<float> sizes() const { return sizes_; }
    /// Sets the visible panes' desired sizes at the next layout, scaled to fit; sizesChanged
    /// follows that layout (from afterLayout()).
    Splitter& setSizes(std::vector<float> sizes);
    /// Default 6. Non-finite or negative values count as 0.
    Splitter& setHandleThickness(float t);
    /// Widget::setTooltip, returning this type for fluent chains.
    Splitter& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    Splitter& setTooltip(RichText text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    Splitter& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    float handleThickness() const { return thickness_; }

    /// Whether Tab stops here (default false). Without it the splitter is neither a Tab stop nor a
    /// target of the arrow keys' spatial navigation; it takes focus only from focusHandle (and
    /// keeps it, Tab leaving it at once). With it, Tab (Shift+Tab) steps through the handles.
    Splitter& setTabStop(bool on) {
        tabStop_ = on;
        return *this;
    }
    bool tabStop() const { return tabStop_; }
    /// Focuses the splitter with that handle current. False (nothing changes) for a handle out of
    /// range (handles lie between visible panes, as of the last layout) or when focus was refused.
    bool focusHandle(std::size_t handle);
    /// The handle the keys move: the last one pressed, focused or reached by Tab (0 at first);
    /// none while there is no handle.
    std::optional<std::size_t> currentHandle() const;

    static constexpr float kKeyStep = 8, kKeyPageStep = 64;

    /// During a drag: the index of the handle that moved (handle i lies between visible panes i
    /// and i + 1).
    Signal<std::size_t> handleMoved;
    /// Connects fn to handleMoved.
    Splitter& onHandleMoved(std::function<void(std::size_t)> fn) {
        handleMoved.connect(std::move(fn));
        return *this;
    }
    /// Once the desired sizes were set: after the layout that applied setSizes (from afterLayout(),
    /// even when sizes() did not change), and at the end of a drag that changed sizes() (see
    /// Dragging). Not for a resize or a minimum, which leave the desired sizes' proportions.
    Signal<> sizesChanged;
    /// Connects fn to sizesChanged.
    Splitter& onSizesChanged(std::function<void()> fn) {
        sizesChanged.connect(std::move(fn));
        return *this;
    }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override;
    bool skipsTab() const override { return !tabStop_; }
    PlatformBackend::Cursor cursor() const override;
    std::string_view typeName() const override { return "Splitter"; }
    Role role() const override { return Role::Splitter; }

protected:
    /// Accessibility: one part per handle (as of the last layout), each a Slider named
    /// "Splitter handle N" (1-based) with the range {0, total, position, kKeyStep}: the handle's
    /// start and the splitter's length along its axis, in layout units, and the value "NN%" of
    /// that length. Both count from where the first pane starts. Increment and Decrement grow and
    /// shrink the pane before the handle by kKeyStep, as the arrow keys do: handleMoved, then
    /// sizesChanged, when it moved.
    void describeAccessibility(AccessInfo& out) const override;
    int accessibilityPartCount() const override;
    void describeAccessibilityPart(int index, AccessInfo& out) const override;
    Rect accessibilityPartRect(int index) const override;
    bool performAccessibilityPartAction(int index, AccessAction action, const AccessArgs& args) override;
    /// @cond WB_INTERNAL
    std::uint64_t accessibilityPartsChange() const override { return handlesChange_; }
    std::shared_ptr<detail::AccessPartTarget> accessibilityPartTarget(int index) override;
    int accessibilityPartOfTarget(const detail::AccessPartTarget& target) const override;
    /// @endcond
    void paintContent(Painter& p) override;
    bool claimsPointerAt(Vec2 p, PointerType type) const override;
    std::span<const std::string_view> styleParts() const override;
    void afterLayout() override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    bool focusOnPress() const override { return false; }
    void focusChanged(bool gained) override;

private:
    /// A pane's desired main size. The pointer is only compared; the entry goes when the pane is
    /// destroyed.
    struct Desired {
        const Widget* pane;
        float size;
        ScopedConnection gone;
    };
    struct Drag {
        std::size_t handle = 0;
        const Widget* a = nullptr;  ///< the panes before and after the handle (compared only)
        const Widget* b = nullptr;
        PointerType type = PointerType::Mouse;
        std::uint64_t id = 0;
        float start = 0;      ///< the pointer's mainOf() at the press (or the last rebase)
        float last = 0;       ///< the pointer's mainOf() at its last event
        float a0 = 0, b0 = 0; ///< the two panes' sizes then
        float cur = 0;        ///< pane a's size now
        std::vector<float> begin;  ///< sizes() when the drag began
        bool moved = false;        ///< a move changed the sizes
    };

    /// The pointer's place along the axis, growing towards the last pane.
    float mainOf(Vec2 p) const {
        if (orientation_ == Orientation::Vertical) return p.y;
        return mirrored_ ? -p.x : p.x;
    }
    /// In an arrange: sets mirrored_. When it changed, a live drag goes on from the pointer's
    /// place, and without one no handle is lit any more. When only the side moved that the first pane stands at, the held
    /// handle stays under the pointer.
    void followStart(bool on, Rect before);
    /// The handle whose hit zone holds p for that pointer type, or npos.
    std::size_t handleAt(Vec2 p, PointerType type) const;
    Rect handleRect(std::size_t i) const;
    /// Whether the drag's two panes are still visible children, next to each other in sizes(),
    /// and if so where.
    bool dragPanesValid(std::size_t& handle) const;
    /// Whether the drag moved a handle and left sizes() other than where it began.
    bool dragChanged() const;
    /// Ends the drag; emits sizesChanged when dragChanged() (user code).
    void endDrag();
    void setHover(std::size_t h);
    Desired* desired(const Widget& pane);
    void setDesired(Widget& pane, float size);
    /// Whether the handle painted with the animated part style shows its hover or drag now.
    bool handleLit() const;
    /// Moves handle h so pane h is `want` main units, within both panes' minimums. False when
    /// nothing changed. Sets sizes_ and the desired sizes; emits nothing.
    void setCurrent(std::size_t h);
    bool moveHandle(std::size_t h, float want);
    /// A key; true when it is ours.
    bool handleKey(const KeyEvent& k);
    /// The keys' move of handle h to `want` (moveHandle), then handleMoved and sizesChanged
    /// (user code) when it moved. False when nothing changed.
    bool keyMove(std::size_t h, float want);
    /// The splitter's length along its axis (layout units).
    float mainLength() const;

    Orientation orientation_;
    float thickness_ = 6;
    std::optional<std::vector<float>> pending_;  ///< setSizes, until the next layout
    bool emitPending_ = false;  ///< sizesChanged in afterLayout (setSizes applied, drag dropped)
    std::vector<Desired> desired_;
    std::vector<float> sizes_;          ///< as of the last layout (and drag)
    std::vector<const Widget*> panes_;  ///< the visible panes of the last layout (compared only)
    /// Those panes' serials: handle i is the one between panes i and i + 1.
    std::vector<std::uint64_t> paneSerials_;
    std::uint64_t handlesChange_ = 1;  ///< bumped when a layout has other panes, or another order
    std::vector<float> handles_;  ///< each handle's start, from where the first pane starts
    bool mirrored_ = false;       ///< the last layout put the first pane at the right
    std::optional<Drag> drag_;
    std::size_t hover_ = Widget::npos;   ///< the handle under the pointer, from its last event
    std::size_t active_ = Widget::npos;  ///< the handle hovered or dragged last (animated style)
    std::size_t current_ = 0;            ///< the handle the keys move
    bool tabStop_ = false;
    bool focusing_ = false;  ///< inside focusHandle
    const Widget* currentPane_ = nullptr;  ///< the pane before the current handle (compared only)
};

/// @}

}  // namespace wb
