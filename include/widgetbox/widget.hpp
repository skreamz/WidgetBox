#pragma once

#include <array>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "widgetbox/backend.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/gesture.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/transform.hpp"
#include "widgetbox/widget_state.hpp"

namespace wb {

/// @addtogroup widgets
/// @{

class Context;
class Strings;
class Window;
class Painter;
class Menu;
// Drag and drop (drag_drop.hpp).
enum class DropAction : std::uint8_t;
class DragData;
struct DragOptions;
struct DragEvent;
struct DropHandler;
namespace detail {
struct DragHooks;
struct DragHooksDeleter {
    void operator()(DragHooks* h) const noexcept;
};
struct AnimatorCore;
struct OwnText;
struct SkinClocks;
struct WidgetVisual;
struct WidgetVisualDeleter {
    void operator()(WidgetVisual* v) const noexcept;
};
struct FocusNav;
struct FocusNavDeleter {
    void operator()(FocusNav* n) const noexcept;
};
struct GestureList;
struct GestureListDeleter {
    void operator()(GestureList* l) const noexcept;
};
// A style part of a widget: 0 is the widget itself, i + 1 is styleParts()[i].
using PartSlot = std::uint8_t;
// Accessibility (accessibility.hpp).
struct AccessOverrides;
struct AccessOverridesDeleter {
    void operator()(AccessOverrides* o) const noexcept;
};
class AccessTreeBuilder;
class SourceWalk;
// What a queued accessibility action on a part was asked for, whatever number the part has by then
// (Widget::accessibilityPartTarget).
struct AccessPartTarget {
    std::uint64_t key = 0;     ///< a row's key (kept on its data by the view), a tab's or column's id, a date, or
                               ///< the serial of the pane before a splitter's handle
    std::uint64_t second = 0;  ///< a cell's column (its lasting name), or the pane after a handle
    bool cell = false;
    bool gone = false;  ///< its row went
};
}  // namespace detail
// Accessibility (accessibility.hpp: include it to describe a widget or set its role).
enum class AccessRole : std::uint8_t;
enum class AccessAction : std::uint8_t;
struct AccessInfo;
struct AccessArgs;

enum class Role {
    Generic, Panel, Label, Button, Window, Image, Checkbox, Radio, Slider, ProgressBar, TextField,
    Dropdown, ScrollArea, Separator, Popup, Tooltip,
    // The editor chrome (Layer 2a-2).
    Menu, MenuItem, MenuBar, Toolbar, ToolButton, Splitter, Dialog, Toast,
    // The data views (Layer 2b).
    ListView, TreeView, ViewItem, TableView, TableHeader, GridView,
    // Docking (Layer 2c).
    TabBar, TabView, DockArea, DockStack, DockPanel, DockFrame,
    // The property grid (Layer 2d-2).
    PropertyGrid, PropertyRow, PropertyCategory,
    // The text editor (Layer 2e).
    TextEdit,
    // An on/off switch (batch 7).
    Switch
};

/// Where something goes in the room it has. Across, Start is the side where the layout starts: the left one,
/// or the right one in a right-to-left layout (Widget::layoutDirection). Down, Start is the top.
enum class Align { Start, Center, End, Fill };

/// The side a layout starts from: LeftToRight for English, RightToLeft for Arabic or Hebrew
/// (Context::setLayoutDirection, Widget::setLayoutDirection, languageDirection).
enum class LayoutDirection : std::uint8_t { LeftToRight, RightToLeft };

/// Where a Row, Column or Panel, or each line of a WrapRow, places its children along its own
/// direction when they leave space over (setMainAlign). Center floors where the group starts to a
/// whole layout unit (never before the leading edge), the children following at the exact spacing;
/// SpaceBetween floors the children between the first and the last. What stands at an edge (the
/// first child of Start and SpaceBetween, the last of End and SpaceBetween) stands exactly there,
/// on a fraction too.
enum class MainAlign : std::uint8_t {
    /// Packed at the leading edge, the spare space after them. The default.
    Start,
    /// Packed, with half the spare space on each side.
    Center,
    /// Packed, the last ending exactly at the trailing edge.
    End,
    /// The first at the leading edge, the last ending at the trailing edge, the spare space shared
    /// among the gaps. One child sits at the leading edge.
    SpaceBetween
};

/// Where a reveal puts its target along each axis that scrolls (Widget::scrollIntoView,
/// ScrollArea::scrollToChild, ItemView::scrollToIndex, TextEdit::revealPosition). The offset is
/// then clamped to the content as before, so a target near an end may stop short of the place.
enum class RevealAlign : std::uint8_t {
    /// The least scroll: none when the target already shows, else the nearer edge is brought in
    /// (the leading edge for a target larger than the view). The default everywhere.
    Nearest,
    /// The target's leading edge at the view's leading edge.
    Start,
    /// The target's centre at the view's centre.
    Center,
    /// The target's trailing edge at the view's trailing edge.
    End
};

/// How Widget::measureText, drawText and drawTextAt lay text out and colour it. The same spec
/// measures and draws, so the two agree. The default is the widget's own style, starting where the
/// layout starts and centred down, on one line.
struct TextSpec {
    /// The style that gives the font (family, size, weight, slant), the letter spacing, the line
    /// height, the outline, the shadow and the colour. Null is the widget's own style(). A style
    /// from Widget::resolveStyle, style() or partStyle() already has the font scale in its size,
    /// which is used as it is. It must outlive the call.
    const Style* style = nullptr;
    /// Instead of the style's size: a size as a theme writes it, which the call multiplies by the
    /// font scale (Widget::fontFactor). One that is not a positive number is ignored.
    std::optional<float> fontSize{};
    /// Instead of the style's weight (100 to 900, clamped).
    std::optional<int> fontWeight{};
    /// The glyphs' colour; unset is the style's foreground. The outline and the shadow keep theirs,
    /// and draw under a transparent colour too.
    std::optional<Color> color{};
    /// Across: Start (the left, or the right in a right-to-left layout), Center or End. Fill counts as
    /// Start.
    Align align = Align::Start;
    /// Down: Start (top), Center or End (bottom). Fill counts as Start.
    Align verticalAlign = Align::Center;
    /// Wrapping, eliding, the line limit and the width they work to (`maxWidth`). letterSpacing
    /// and lineHeight replace the style's when they are not 0. `options.align` is not read: use
    /// `align`.
    TextOptions options{};
};

/// Fractions of the parent rect (as in Godot).
struct Anchors { float left = 0, top = 0, right = 0, bottom = 0; };

/// A per-axis size preference. An unset axis is measured. Built implicitly from a Size, so
/// `layout().preferred = Size{w, h}` sets both axes.
struct PreferredSize {
    OptionalFloat w, h;
    PreferredSize() = default;
    PreferredSize(Size s) : w(s.w), h(s.h) {}
};

/// Non-finite or negative sizes, margins and stretch are treated as 0 by the layouts
/// (maxSize: NaN means unbounded). In a right-to-left layout `left` in the margin is the right side,
/// where the layout starts; in the anchors and offsets it is so where the parent mirrors its places
/// (Canvas::setMirrored).
struct LayoutParams {
    Size minSize{};
    Size maxSize{std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity()};
    /// Both axes set: the widget is not measured. One axis set: it is measured with that axis's
    /// available size equal to the preference, then that axis is overridden. A preference, not a
    /// cap: Align::Fill and stretch still size the widget.
    PreferredSize preferred;
    float stretch = 0;
    Align crossAlign = Align::Fill;
    Insets margin{};
    Anchors anchors{};
    Insets offsets{};
    int gridColumn = 0, gridRow = 0, gridColumnSpan = 1, gridRowSpan = 1;
    /// Width over height; 0 (the default), a negative or a non-finite value means none. Measure
    /// reports a size with this ratio: the preferred axis set gives the other, else the measured
    /// width gives the height, shrunk with the ratio kept when it overflows the available size.
    /// In a Row, WrapRow, Column, Grid, FlowGrid or Canvas the widget gets the largest box with this
    /// ratio inside the room the layout gives it, then clamped to minSize and maxSize (a minimum
    /// wins over the ratio). Across a Row, a WrapRow's line or a Column it is placed by crossAlign
    /// and along it centred; in a Grid or FlowGrid cell or a Canvas child's anchored rect crossAlign
    /// places it on both axes. Align::Fill counts as Center.
    float aspectRatio = 0.f;
    /// On: in a Row, WrapRow, Column or Grid the widget never shrinks below its min-content size on the
    /// layout's main axis (a Grid: across its stretch columns and down its stretch rows), what it
    /// measures with zero room on that axis: the widest word (or other unbreakable piece) of a wrapping
    /// Label, Checkbox, Radio or Switch, a WrapRow's widest child, other widgets their natural size. In
    /// a FlowGrid its columns are at least as wide as its min-content width needs (a span-n child's
    /// divided across its n columns and their gaps), so fewer columns fit. maxSize still caps it and a
    /// larger minSize wins. When every child is at its floor (in a FlowGrid: when even one column is
    /// too narrow) the rest overflows and is clipped, as without it. Default off: children shrink in
    /// proportion to their natural size, text included.
    bool minContent = false;
};

/// A per-position tooltip (Widget::tooltipAt): the text, and the rect the tooltip opens below,
/// centred, in the answering widget's own frame (window layout units when it is not transformed).
/// An empty text means "no tooltip here".
struct TooltipSpot {
    std::string text;
    Rect anchor;
    friend bool operator==(const TooltipSpot&, const TooltipSpot&) = default;
};

/// The side of its spot a tooltip shown with Window::showTooltip(anchor, spot, side) opens on:
/// below it or above it, centred. It flips to the other side when that one has more room.
enum class TooltipSide : std::uint8_t { Below, Above };

/// How a show, hide or removal treats the widget's appear and disappear animations
/// (Style::triggers.appear and .disappear; not the theme's state transitions): Animated plays
/// them (setVisible(true) plays appear; setVisible(false) and remove() play the exit as a ghost
/// first), Immediate skips them. The toolkit's own removals, hides and re-shows of its internal
/// parts are Immediate.
enum class Transition : std::uint8_t { Animated, Immediate };

/// A direction of spatial focus navigation (arrow keys, the D-pad and the stick).
enum class NavDirection : std::uint8_t { Up, Down, Left, Right };

/// What spatial navigation does at a focus group's edge on one axis, when the group's own search
/// finds nothing in that direction (and the group's neighbour for it, if any, does not apply):
/// Escape searches the next group out (the window last), Stop keeps focus where it is (the move is
/// consumed), Wrap goes to the far end of the group in the focused widget's row or column.
enum class FocusWrap : std::uint8_t { Escape, Stop, Wrap };

/// Widget::setFocusGroup. remember: the group records the widget last focused inside it, and
/// entering it (Widget::enterFocus, or navigation into it from outside) returns there.
struct FocusGroup {
    FocusWrap horizontal = FocusWrap::Escape, vertical = FocusWrap::Escape;
    bool remember = true;
};

/// What an app's Edit menu asks of the text with the caret (Window::performEdit). A later 1.x release may
/// add values at the end: a switch over them needs a default, and a widget returns false for the ones
/// it does not know.
enum class EditAction { Undo, Redo, Cut, Copy, Paste, SelectAll };

/// Which sides of a widget's background bleed out to the window's edge. See
/// Widget::backgroundRect().
struct SafeAreaBleed {
    bool left = false, top = false, right = false, bottom = false;
    static constexpr SafeAreaBleed all() { return {true, true, true, true}; }
    friend bool operator==(const SafeAreaBleed&, const SafeAreaBleed&) = default;
};

/// The base of every widget: a node of a window's tree that owns its children, is laid out,
/// painted and styled by the theme, and receives input.
class Widget {
public:
    Widget() = default;
    Widget(const Widget&) = delete;
    Widget& operator=(const Widget&) = delete;
    virtual ~Widget();

    /// "Not a child" from indexOf; as an insert() index it means "last".
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);

    /// Creates a child of type T owned by this widget, last among the children.
    template <class T, class... A>
    T& add(A&&... args) {
        return insert<T>(npos, std::forward<A>(args)...);
    }
    /// Creates a child of type T at position min(index, children().size()). Children order is
    /// paint, hit-test and Tab order.
    template <class T, class... A>
    T& insert(std::size_t index, A&&... args) {
        assert(!dying_ && "do not add children from a destroyed handler");
        // Built here, not in std::make_unique, so an int argument to a float parameter
        // (add<Slider>(0, 100, 50)) converts in this header, where the conversion warning is
        // silenced: inside <memory> MSVC /W4 reports it (C4244), though the same constructor call
        // written directly with those constants does not warn. Clang's system-header exemption
        // covered it there and the pragma keeps that here.
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wimplicit-int-float-conversion"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244)
#endif
        std::unique_ptr<T> child(new T(std::forward<A>(args)...));
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif
        T& ref = *child;
        attach(std::move(child), index);
        return ref;
    }
    /// child's position among children(), or npos when it is not a child of this widget.
    std::size_t indexOf(const Widget& child) const;

    /// Moves this live subtree under newParent, at position min(index, number of newParent's
    /// other children); the same parent reorders. Immediate, also while dispatching.
    /// - Within one window, focus, hover, pointer captures, popups anchored inside and pending
    ///   afterLayout requests are kept, and an event being bubbled continues along the new
    ///   ancestors. Focus and hover kept inside update focusWithinChanged and hoverWithinChanged
    ///   on the old and new ancestor chains. Under a hidden or disabled new parent (or
    ///   ancestor), the subtree is released as setVisible(false) / setEnabled(false) would:
    ///   focus (blurred fires), hover and captures drop.
    /// - To another window of the same Context, it first closes (Popup::close) every open popup
    ///   of the old window that lies in the subtree or is anchored in it, then runs the old
    ///   window's unavailable path (blurred fires, hover and captures drop, the tooltip hides).
    ///   A modal in the subtree leaves the old window's modal stack; an open Dialog is rejected
    ///   there (focus returns in the old window, then finished(Rejected) runs; its handlers may
    ///   moveTo or re-open the dialog, which is not a nested move). When the move then no longer
    ///   applies (or becomes a same-window move), each such Dialog that is still closed is hidden
    ///   (setVisible(false); no second finished), one a handler re-opened stays open.
    ///   Pending afterLayout requests move to the new window. Then windowChanged(old) runs on
    ///   every widget of the subtree, top-down, in a dispatch scope. An event being bubbled
    ///   (a move from handleEvent) stops: it belongs to the old window.
    /// Returns false, changing nothing, when this widget, newParent or an ancestor of either is
    /// dying or awaiting a deferred removal; and when a handler run by a cross-window move
    /// (closed, blurred) changed the tree so that the move no longer applies (this widget's
    /// parent or window changed, or a refusal below now holds), or left focus, a capture, an
    /// open popup or a modal in the subtree. Throws std::logic_error for a widget with no parent (a window
    /// root, an overlay, a detached top), a newParent that is this widget or inside it, a widget
    /// or newParent that is not in a window of the same Context, and for a moveTo of a widget
    /// that is already being moved (from a handler the move runs).
    /// The old parent's childDetached runs when the parent changes (not for a reorder).
    bool moveTo(Widget& newParent, std::size_t index = npos);

    /// Deferred while the context is dispatching, immediate otherwise. No-op for a window root.
    /// Transition::Animated (the default), on a widget that is effectively visible in a window and
    /// whose style has a disappear trigger: it is hidden at once as setVisible(false) hides it,
    /// plays the exit as a ghost (exiting()), and counts as awaiting removal (removalPendingFor is
    /// true, moveTo refuses); the removal follows when the exit ends, at most
    /// Animator::kMaxExitSeconds of animation time later. Calling remove() again, remove(Immediate),
    /// setVisible(true), removing an ancestor, or destroying its window or the Context removes it
    /// at once (showing a widget whose removal waits for its exit does not keep it). An exit with
    /// nothing to animate is a plain removal. Focus, hover and captures leave (blurred fires)
    /// before the exit's first values are applied; if a host setter throws there, the widget is
    /// removed as if the exit had finished and the error comes out of the next Context::update().
    /// Transition::Immediate never plays the exit.
    void remove(Transition mode = Transition::Animated);

    /// Gesture recognisers (gesture.hpp), in attach order: the order they are offered a pointer
    /// within this widget. addGesture<R>(args...) creates an R owned by this widget; the
    /// unique_ptr overload takes one (std::invalid_argument for null). removeGesture ignores a
    /// recogniser that is not this widget's; it stops it silently at once and destroys it when the
    /// outermost dispatch ends (at once outside one). A widget without recognisers stores one null
    /// pointer for them.
    ///@{
    template <class R, class... A>
    R& addGesture(A&&... args) {
        static_assert(std::is_base_of_v<GestureRecognizer, R>, "R must derive from wb::GestureRecognizer");
        auto r = std::make_unique<R>(std::forward<A>(args)...);
        R& ref = *r;
        addGesture(std::unique_ptr<GestureRecognizer>(std::move(r)));
        return ref;
    }
    GestureRecognizer& addGesture(std::unique_ptr<GestureRecognizer> r);
    void removeGesture(GestureRecognizer& r);
    ///@}
    /// Empty without any.
    std::span<const std::unique_ptr<GestureRecognizer>> gestures() const;

    /// The widget's place in the tree. parent() is null for a window's root and a detached
    /// widget; window() and context() are null outside a window.
    ///@{
    Widget* parent() const { return parent_; }
    std::span<const std::unique_ptr<Widget>> children() const { return children_; }
    Window* window() const { return window_; }
    Context* context() const;
    ///@}

    /// The first descendant (recursive: the whole subtree, depth-first in child order; otherwise
    /// the direct children only) that is a T (dynamic_cast) and, for a non-empty tag, whose
    /// tag() equals it; null for none. Widgets awaiting removal (and their subtrees) are
    /// skipped, and a widget awaiting removal finds nothing. Runs no user code.
    template <class T = Widget>
    T* findChild(std::string_view tag = {}, bool recursive = true) const {
        T* found = nullptr;
        visitFindable(tag, recursive, [](Widget& w, void* out) {
            T* t = dynamic_cast<T*>(&w);
            if (t) *static_cast<T**>(out) = t;
            return t != nullptr;
        }, &found);
        return found;
    }
    /// Every descendant findChild would consider a match, in its order (depth-first in child
    /// order). Runs no user code.
    template <class T = Widget>
    std::vector<T*> findChildren(std::string_view tag = {}, bool recursive = true) const {
        std::vector<T*> found;
        visitFindable(tag, recursive, [](Widget& w, void* out) {
            if (T* t = dynamic_cast<T*>(&w)) static_cast<std::vector<T*>*>(out)->push_back(t);
            return false;
        }, &found);
        return found;
    }
    /// Whether w is a descendant of this widget: a parent chain from w reaches it. False for the
    /// widget itself. A popup's anchor is not its ancestor (the popup lives in the overlay).
    bool isAncestorOf(const Widget& w) const;
    /// Whether this widget or a descendant holds its window's focus.
    bool hasFocusWithin() const;
    /// Whether this widget or a descendant is its window's hovered widget (see Hovered).
    bool hasHoverWithin() const;

    /// Layout units, window-relative, as laid out. This is the widget's own frame: render
    /// transforms (setRenderTransform) of the widget or its ancestors move where it is drawn, not
    /// its bounds. Widget APIs that speak of window points or window layout units for a widget's
    /// own geometry (a row under a point, a part's rect) mean this frame, which is the window's
    /// when nothing in the chain is transformed; mapToWindow and mapFromWindow convert.
    Rect bounds() const { return bounds_; }
    /// The part of bounds() that can show, in the widget's own frame (the frame of bounds() and
    /// of the positions its handleEvent receives): the bounds intersected with the childClipRect()
    /// of every ancestor whose clipsChildren() is true and, in a window, with the window's rect
    /// ({0, 0, layoutSize()}). Clips above a render transform are mapped down as bounding boxes
    /// (exact for translation and scale; under rotation visibleAt is exact). Empty when nothing
    /// shows (clipped away, past the window edge, the widget or an ancestor is hidden, or a
    /// transform of the chain is singular). Without transforms, the frame is the window's.
    Rect visibleBounds() const;
    /// Whether the window point (layout units) lands on the widget where it is drawn: inside the
    /// window, inside every clipping ancestor's childClipRect() and inside bounds(), each tested
    /// in its own frame through the render transforms, with nothing hidden and no singular
    /// transform on the way. Pointer inside tests (hover while captured, a click's release) and
    /// light dismiss use it. Opacity plays no part.
    bool visibleAt(Vec2 windowPoint) const;

    /// visible() is the widget's own flag; hit-testing also skips widgets under a hidden ancestor.
    /// Hiding or disabling a widget immediately clears its window's hover, pressed and pointer
    /// capture state for it and its descendants.
    /// setVisible(v) is setVisible(v, Transition::Animated). Hiding a widget that is effectively
    /// visible in a window and whose style has a disappear trigger plays that animation: visible()
    /// is false at once, the subtree becomes unavailable as above and leaves the layout, and the
    /// widget is painted (never hit, focused or laid out) at its last bounds while exiting(); the
    /// exit restores the values it changed when it ends. setVisible(true) during the exit stops it
    /// (values restored) and plays the appear trigger again; setVisible(false, Immediate) ends it.
    /// An exit with nothing to animate is a plain hide; the subtree is released before the exit's
    /// first values are applied, and a host setter that throws there leaves a plain hide, its
    /// error rethrown by the next Context::update().
    /// A widget that becomes effectively visible plays its appear trigger, and every newly visible
    /// descendant its own (see AnimationTriggers). setVisible(true, Transition::Immediate) shows
    /// without playing them: the virtualized views (ListView, TreeView, TableView, GridView) re-show
    /// recycled rows and cells that way, so scrolling never replays on-appear; a TabView page
    /// switch uses setVisible(true) and plays the page's appear.
    ///@{
    void setVisible(bool v);
    void setVisible(bool v, Transition mode);
    bool visible() const { return visible_; }
    ///@}
    /// Whether an exit animation (remove() or setVisible(false)) is playing.
    bool exiting() const;
    /// enabled() is effective: false if any ancestor is disabled.
    /// A disabled widget takes no input, and neither do the widgets around and under it where it
    /// lies: a press, a tap or a hold there does nothing. Only scrolling goes on: a touch drag that
    /// starts on it, and the wheel over it, scroll the nearest enabled ScrollArea around it that can
    /// scroll that way, as from an enabled widget (but a drag in a TextEdit's find bar does not scroll
    /// the text under it; the wheel does). A finger or pen that went down on it is dead until it
    /// lifts, also where it slides off it or the widget is enabled meanwhile: no widget gets its Moves
    /// or its Up, but the ScrollArea that pans.
    /// A mouse or pen over it shows its tooltip (setTooltip).
    ///@{
    void setEnabled(bool e);
    bool enabled() const;
    ///@}

    /// Hit-testing skips a widget that is not hit-test visible, but still tests its children.
    /// Row, Column, Grid, FlowGrid, WrapRow and Canvas start not hit-test visible; other widgets start
    /// visible. A change re-hit-tests the hover after the next layout; the same value is a no-op.
    ///@{
    void setHitTestVisible(bool v);
    bool hitTestVisible() const { return hitTestVisible_; }
    ///@}

    /// Extends where a pointer finds this widget beyond its bounds, by each edge's inset (a small
    /// button that is easy to hit). Slop is resolved per container during the top-down hit
    /// test: a container tries its children topmost first by their real bounds, as always; when
    /// none holds the point, its children with a slop are tried next, before the container
    /// itself and anything painted beneath it. Among the enabled, hit-test visible ones whose
    /// grown bounds contain the point, the nearest bounds win, and a tie goes to the topmost. So
    /// a sibling's real bounds beat a neighbour's slop, a widget painted above (a higher sibling,
    /// a popup) wins with its real bounds, and a TouchButton's slop inside a TouchControls beats
    /// a full-screen game view below the TouchControls. A hidden or input-excluded subtree is
    /// never hit, as before. Presses, hover, drag-and-drop targets and the rest of the pointer
    /// routing use it alike; accessibility bounds do not change. Negative and NaN insets count
    /// as 0; default none, which costs nothing. A change re-hit-tests the hover after the next
    /// layout.
    ///@{
    Widget& setHitSlop(Insets slop);
    Insets hitSlop() const;
    ///@}

    /// A different tag re-resolves the style without animating.
    ///@{
    void setTag(std::string t);
    const std::string& tag() const { return tag_; }
    ///@}

    /// The type name theme rules match (Selector::type), such as "Button"; "Widget" by default.
    virtual std::string_view typeName() const { return "Widget"; }
    /// The kind of widget, which gives its default accessible role (defaultAccessRole).
    virtual Role role() const { return Role::Generic; }
    /// The widget's name for screen readers, unless setAccessibleName or a label (setLabeledBy)
    /// overrides it. Some widgets set it themselves (a Dialog from its title); setLabel repaints.
    ///@{
    std::string_view label() const { return label_; }
    void setLabel(std::string l);
    ///@}

    /// Text shown in a tooltip when a mouse or pen rests on this widget, or on a descendant
    /// without a tooltip of its own, for Window::kTooltipDelay seconds (empty: none). Disabled
    /// widgets show theirs too, which can say why they are disabled. A tooltip
    /// shown for this widget's own tooltip (hover, keyboard or gamepad focus, or
    /// Window::showTooltip(anchor) with no given text) follows a change in place: a new non-empty
    /// text, rich text or content factory rebuilds it (Window::refreshTooltip: the same cause,
    /// spot, side and timers, so a "Volume 40%" readout updated live stays up), and one waiting
    /// to show shows the new tooltip when its delay ends. When the widget is left with no tooltip
    /// at all, a tooltip shown or pending for it, or for a descendant that used it, hides (a hover
    /// one shows again from the next hover change). A widget whose tooltip is not the one showing
    /// (another widget, an ancestor a nearer tooltip hides) changes nothing. The same text is a
    /// no-op. Returns Widget&; the built-in widgets re-declare it returning their own type, so
    /// `add<Button>("Save").setTooltip("...").onClick(...)` chains. A custom widget can do the same
    /// with a one-line forwarding overload (one for each overload, the RichText one too).
    ///
    /// The RichText overload shows styled text (RichText::parse markup: bold, colours, inline
    /// prompts and images) in a wrapped Label tagged "tooltip-text" inside the tooltip, at most
    /// Window::kTooltipMaxWidth wide. A plain text and a rich text replace each other; an empty
    /// RichText (no items) clears the tooltip, and the same rich text again is a no-op. With a
    /// rich text set, tooltip() is its RichText::plainText(), which is also what screen readers
    /// read: the accessible description and the tooltip's name.
    ///@{
    Widget& setTooltip(std::string text);
    Widget& setTooltip(RichText text);
    const std::string& tooltip() const;
    ///@}
    /// The rich text set by setTooltip(RichText), or null when the tooltip is plain (or none).
    const RichText* richTooltip() const;
    /// A tooltip of any widget: `make` is called each time the tooltip opens (after the hover
    /// delay, or by Window::showTooltip), and the widget it returns is shown inside the tooltip,
    /// at most Window::kTooltipMaxWidth wide, in the tooltip's padding. It is hidden when the
    /// tooltip hides and destroyed at the next update (never inside the hide, which runs no user
    /// code). The widget takes no input: pointer input passes through it, as through the tooltip,
    /// and nothing in it can be focused. A null result shows no tooltip; a throw shows none and
    /// comes out of the next Context::update(). `make` runs in a dispatch scope: it may remove
    /// widgets (the anchor too, which then shows nothing) or destroy the window. An empty
    /// function clears it. Precedence, on one widget: a tooltipAt spot, then the content, then
    /// the rich text, then the plain text. Content and a text may both be set: the content shows
    /// and tooltip() stays the text, which screen readers read as the description and as the
    /// tooltip's name. With no text, screen readers get no description of the widget and the
    /// tooltip is named only by its anchor, so set a short text too. Setting a factory (even a
    /// new non-empty one in place of another) rebuilds a shown tooltip that shows this widget's
    /// tooltip with it, as setTooltip does; clearing it hides one when no text is left.
    /// Returns Widget&; the built-in widgets re-declare it returning their own type, as for
    /// setTooltip.
    Widget& setTooltipContent(std::function<std::unique_ptr<Widget>()> make);
    /// Whether setTooltipContent set a factory.
    bool hasTooltipContent() const;
    /// A tooltip that depends on where the pointer is (a tab, a cell whose text is elided).
    /// On every mouse or pen hover change, and on every Move over the same hovered widget, the
    /// window asks the hovered widget (a disabled one counts here; it is asked again when it is
    /// enabled or disabled) and then its ancestors, innermost first, with the pointer's window
    /// point: the first answer wins, and an answer with an empty text means "no tooltip
    /// here" (the walk ends). With no answer, the tooltip() chain applies, anchored at the hovered
    /// widget, as above. An answer that differs from the pending or shown one (text or anchor)
    /// hides the tooltip and restarts the Window::kTooltipDelay timer; the same answer changes
    /// nothing (a tooltip hidden by a key-down or press stays hidden). The tooltip opens below the
    /// spot's anchor, centred (Popup::openNear, the hovered widget as anchor). The point is in the
    /// asked widget's own frame and the anchor is read in it too (the window maps it to the drawn
    /// box with mapRectToWindow); both are window units when nothing is transformed. Default:
    /// nullopt.
    /// It runs during pointer routing: it must not change the widget tree and must not throw (a
    /// throw counts as no answer).
    virtual std::optional<TooltipSpot> tooltipAt(Vec2 /*point*/) const { return std::nullopt; }

    /// The Menu shown for a context click on this widget or a descendant (null: none, and clears).
    /// A secondary-button (button 2) mouse or pen Down is routed as usual, then the hit widget's
    /// nearest ancestor-or-self whose context menu (contextMenuFor: a widget may pass a target or a
    /// point on, or open nothing) is in the same window shows it with its
    /// top-left at the pointer (Menu::showAt, the hit widget as target). A touch held
    /// GestureSettings::longPressSeconds within touchSlop opens it the same way, at the finger
    /// (lifting that finger activates no item; see docs/guides/gestures.md). The Menu key or
    /// Shift+F10, when the focused widget and its ancestors decline it, shows the focused widget's
    /// nearest such menu below it, from the keyboard (Menu::showBelow), before key bindings; with
    /// nothing focused those keys open nothing. A right press while another button of the same
    /// pointer holds its capture (mid-drag) is delivered to the capturer and opens nothing. Every
    /// open Menu chain of the window (a menu bar's menu, another context menu) closes before the
    /// menu opens, unless the target is inside it. A menu in another window, or one the widget
    /// is inside, is skipped. Destroying the menu clears it. Returns Widget&.
    ///@{
    Widget& setContextMenu(Menu* m);
    Menu* contextMenu() const { return contextMenu_; }
    ///@}

    /// Accessibility (accessibility.hpp). What a screen reader is told about this widget comes
    /// from describeAccessibility (below); these app-set overrides are applied after it. An empty
    /// name or description, or a nullopt role, clears that override (the description's own value
    /// returns). Storage for them is allocated on the first non-empty set. Each change calls
    /// notifyAccessibilityChanged; the same value is a no-op. Runs no user code.
    ///@{
    void setAccessibleName(std::string name);
    void setAccessibleDescription(std::string description);
    void setAccessibleRole(std::optional<AccessRole> r);
    ///@}
    /// Makes this widget a heading for screen readers, which can jump from one to the next: its role
    /// is AccessRole::Heading and AccessInfo::level is `level`, 1 (the page's title) to 9, clamped.
    /// 0 or less clears both, and the widget's own role and level return. Android and iOS have no
    /// levels and get a plain heading. A role set with setAccessibleRole wins over it, whichever was
    /// set first; the level then counts only if that role is Heading too. (Heading set by
    /// setAccessibleRole alone has no level, and Windows tells a heading only by its level.)
    /// Meant for a Label. Only the role and the level change: a Button keeps its name and actions
    /// but is no longer called a button. A hidden widget keeps the setting and has no node until it
    /// shows. A row of a list, tree or table is no widget, so it cannot be one, but a widget its
    /// delegate shows in the row can; the view uses that one again for other rows, so set or clear
    /// it each time the delegate binds. Calls notifyAccessibilityChanged on a change; the same level
    /// is a no-op. Runs no user code.
    void setAccessibleHeading(int level);
    /// Names this widget after `label`, usually the Label beside it: its accessible name is then
    /// the label's (setAccessibleName, label() or text, whichever the label is read by), read at
    /// each description, so it follows a changed or translated text. It wins over the widget's own
    /// label() and text; a name set here with setAccessibleName wins over it, and a label with an
    /// empty name leaves the widget its own. In both cases labeledBy() still gives the label, but
    /// screen readers are told of no relation to it (AccessInfo::labeledBy). A hidden label, or one
    /// in another window, names its control all the same. One label may name several widgets. The
    /// link is one step: the label's own link is not followed, so two widgets may name each other.
    /// Null clears it, as does destroying the label; moving either widget keeps it. The widget
    /// itself as `label` does nothing. For names only: a click on the label does not focus this
    /// widget. Runs no user code.
    ///@{
    void setLabeledBy(Widget* label);
    Widget* labeledBy() const;
    ///@}
    /// Marks the widget's value as not acceptable, with `reason` saying why in a sentence for the
    /// user ("Not a date (expected 2026-12-31)"); an empty reason clears the mark. While marked
    /// the widget has WidgetState::Invalid (`:invalid` in theme files: the built-in themes draw
    /// the border of the text fields, Button, Dropdown, ColorButton and TextEdit, and a Checkbox's
    /// or Radio's indicator, in the danger colour) and its accessibility description is the
    /// reason (in place of the tooltip or the description describeAccessibility gives; an
    /// accessible description the app set with setAccessibleDescription still wins; a TimeField
    /// names its current segment before the reason). Nothing
    /// clears it but this call: the owner of the check (DateField, a dialog, a PropertyGrid)
    /// clears it when the value is fixed. Input is not refused. Runs no user code; the same
    /// reason again is a no-op.
    Widget& setInvalidReason(std::string reason);
    /// The reason set by setInvalidReason (empty: valid).
    const std::string& invalidReason() const;
    /// Hides this widget and its whole subtree from screen readers (decoration, a duplicate of
    /// something already described). Default false.
    ///@{
    void setAccessibilityHidden(bool h);
    bool accessibilityHidden() const { return accessHidden_; }
    ///@}
    /// Forces this widget's window to be described again at the next accessibility flush even
    /// when nothing repaints (a description that depends on state paint does not show). Cheap:
    /// it sets a flag, and does nothing outside a window. The windows of the widgets this one
    /// labels (setLabeledBy) are described again too. Runs no user code.
    void notifyAccessibilityChanged();
    /// Resets `out`, calls describeAccessibility, then applies the overrides (name, description,
    /// role, heading) and the label (setLabeledBy: the name, and out.labeledBy). Strings in `out` keep their
    /// capacity; out.value is kept as it is when out.valueRevision is the nonzero
    /// accessibilityValueStamp(). Runs no user code beyond the virtuals.
    void describeAccessibilityInto(AccessInfo& out) const;

    /// Drag and drop (drag_drop.hpp: include it to call these). setDragSource makes this widget a
    /// drag source: a press on it (or on a descendant, unless a nearer one is a source too, or a
    /// descendant between the two consumed the Down) that moves past the drag threshold (a long
    /// press for touch) calls prepare(data, options), whose true starts the drag. setDropHandler gives the default drop hooks (dragOver, dragLeave,
    /// drop) their callbacks, so a plain widget accepts drops without subclassing. A null prepare
    /// and a handler with all three callbacks empty clear them. Both are kept in one block
    /// allocated on first use. Returns Widget&.
    ///@{
    Widget& setDragSource(std::function<bool(DragData&, DragOptions&)> prepare);
    Widget& setDropHandler(DropHandler handler);
    bool isDragSource() const;
    /// Whether a DropHandler with at least one callback is set (TextField and TextEdit then
    /// leave their drops to it alone).
    bool hasDropHandler() const;
    ///@}

    /// Render transform and opacity: how the widget and its subtree are drawn, applied at paint
    /// time around the layout (never relayouting). The transform maps the widget's own frame
    /// (its bounds(), as laid out) into its parent's: RenderTransform::matrix(bounds()). A call
    /// with a non-finite component is ignored. A change repaints and re-hit-tests the hover
    /// after the next update. Kept in a block allocated on first use: a widget whose transform
    /// and opacity were never set costs one null pointer.
    /// Input follows the drawing: hit-testing maps the pointer through each transform, and every
    /// pointer, scroll and drag position a widget is given is in its own frame (mapFromWindow).
    /// A widget is neither drawn nor hit when any level of its chain is singular (a scale of 0);
    /// a capture it holds is dropped at its pointer's next event. Popups and menus open at their
    /// anchor's drawn box when they are placed (at layout; a transform change alone does not
    /// move an open popup). Painting still culls a subtree with its parent: a child translated
    /// outside its parent's ink is not drawn while the parent is culled (off-screen or clipped
    /// away), so slide the parent, not only the child, in from outside the view. A widget that
    /// moves its own bounds by pointer deltas (a dragged frame) should not carry a scale or
    /// rotation of its own while dragged: its frame moves with it, so the deltas drift.
    ///@{
    void setRenderTransform(const RenderTransform& t);
    RenderTransform renderTransform() const;
    ///@}
    /// A multiplier on every vertex alpha of the widget and its subtree, clamped to [0, 1] (NaN
    /// is ignored). Nested opacities multiply; overlapping children of a translucent parent show
    /// through each other (no group compositing). An effective opacity of 0 skips painting but
    /// not hit-testing (use setVisible(false) or setHitTestVisible(false)). A change repaints.
    ///@{
    void setOpacity(float alpha);
    float opacity() const;
    ///@}
    /// The product of this widget's and every ancestor's opacity().
    float effectiveOpacity() const;
    /// Visual effects (effects.hpp). A set value is a code override of the style's effects
    /// (Style::effects, from the theme), sanitised (detail::sanitize); std::nullopt returns to the
    /// style's. Kept in the visual block. A change repaints, never relayouts. Returns *this.
    /// A widget whose effects, or a part's (partStyle's Style::effects), are time-driven
    /// (Effects::timeDriven) ticks while it is drawn: its update requests a redraw (Widget::tick
    /// is not called for it); the tick stops when the effects are no longer time-driven, the
    /// widget is no longer drawn, or an update finds it not painted since the update before
    /// (culled by a clip or its ink bounds: scrolled out, say), and starts again when it is
    /// painted or setEffects (or setSkin) is called while it is drawn.
    Widget& setEffects(std::optional<Effects> e);

    /// Lets the widget's background reach under the window's safe-area insets (a header under the
    /// notch) while its content, children, hit testing and bounds() stay where layout put them.
    /// Default: no side bleeds. See backgroundRect().
    ///@{
    Widget& setSafeAreaBleed(SafeAreaBleed b);
    SafeAreaBleed safeAreaBleed() const { return safeAreaBleed_; }
    ///@}
    /// The rect paint() draws the shadow, the fill or skin and the border on: bounds(), with each
    /// bleeding side whose edge lies on the matching edge of the window's rootRect() (the
    /// contentRect() moved up by the keyboard lift; within 0.5 layout units, in window
    /// coordinates) moved out to the window's layout edge (0 or layoutSize()). A bleed only grows
    /// the box: an edge already past the window's edge stays. So a header lifted by the keyboard
    /// less than the top inset still reaches the window's top (y 0), one lifted past it keeps its
    /// own box, and a footer lifted off the bottom reaches down to the window's bottom. Other
    /// edges stay. Computed from the current layout at paint time, so a safe-inset change shows
    /// on the next paint. It is bounds() when nothing bleeds, the widget or an ancestor is
    /// transformed, or the widget is not in a window. inkBounds() includes it. A bleed is clipped
    /// by any ancestor that clips its children: bleed works for widgets whose ancestors up to the
    /// root do not clip. The base paint() (Panel), TabBar, TableHeader and a Dialog's scrim draw
    /// on it and so bleed; other built-in widgets paint their own box from bounds() and do not.
    Rect backgroundRect() const;
    /// The resolved effects: the override, else style().effects, with the values animations
    /// write (AnimProperty::EffectAmount .. EffectColor, ShaderParam) applied. Always sanitised.
    /// While animated values apply, the reference is to this widget's scratch, which each call
    /// rewrites: it is valid until the next effects() call on this widget, or until its style,
    /// effects or animated values change. Copy it to keep it.
    const Effects& effects() const;
    /// Skins in code (skin.hpp), keyed by part and state: sets the entry for (part, states), or
    /// removes it with std::nullopt. `part` is a styleParts() name, or "" for the widget itself;
    /// an unknown part is ignored. The entries apply after every theme rule, each as a StylePatch
    /// of its fields (PartSkin::effects sets the part's whole Style::effects), in order of how
    /// many states they name, ties in the order they were first set (replacing an entry keeps its
    /// place). An entry matches when state().hasAll(states). A change re-resolves the
    /// styles at once without starting a transition (a running state transition heads for the
    /// new target), repaints, and never relayouts. Called from a state signal handler (focused,
    /// say), it leaves that state change to the next update, which transitions and starts its
    /// triggers as usual. Kept in the visual block; setting an entry allocates, applying one
    /// does not.
    Widget& setSkin(std::string_view part, WidgetStates states, std::optional<PartSkin> s);
    /// setSkin("", WidgetStates{}, s).
    Widget& setSkin(std::optional<PartSkin> s) { return setSkin({}, WidgetStates{}, std::move(s)); }
    /// Removes every entry.
    Widget& clearSkins();
    /// Style patches in code, keyed by part and state like setSkin: sets the entry for (part,
    /// states), or removes it with std::nullopt. `part` is a styleParts() name, or "" for the
    /// widget itself; an unknown part is ignored. An entry matches when state().hasAll(states).
    /// The entries apply after every theme rule and after the code skins (setSkin), so they win
    /// over both, in order of how many states they name, ties in the order they were first set
    /// (replacing an entry keeps its place). Animated style values (AnimProperty) still apply on
    /// top. A change re-resolves the styles at once without starting a transition (a running
    /// state transition heads for the new target). It relayouts when the old or the new entry
    /// sets padding, borderWidth, fontSize or fontFamily, and otherwise only repaints. A patch's
    /// fontSize is multiplied by the font factor (Widget::fontFactor) like a theme's. Called from
    /// a state signal handler, it leaves that state change to the next update, as setSkin does.
    /// Kept in the visual block; setting an entry allocates, applying one does not.
    Widget& setStylePatch(std::string_view part, WidgetStates states, std::optional<StylePatch> p);
    /// setStylePatch("", WidgetStates{}, p).
    Widget& setStylePatch(std::optional<StylePatch> p) {
        return setStylePatch({}, WidgetStates{}, std::move(p));
    }
    /// Removes every style patch (setStylePatch); relayouts if one set a layout field.
    Widget& clearStylePatches();
    /// A process-unique id, never reused (so unique within a Context): a stable key for this
    /// widget's caches (an effect layer's), unlike its address. Never 0.
    std::uint64_t serial() const { return serial_; }
    /// Whether the animation step ticks this widget: startTicking (until tick returns false), a
    /// time-driven effect, or an animated skin (a sprite sheet still changing frames, while it is
    /// drawn and painted).
    bool isTicking() const;
    /// Scales the animation time of this widget's subtree: its ticks and onTick dt, its animation
    /// instances (those started on a widget of the subtree, theme triggers included), its exits
    /// (an exit ghost plays on), its TransientLayers, and its style and theme transitions. Scales
    /// multiply down the tree (effectiveTimeScale). Default 1; 0 freezes the subtree, which then
    /// requests no redraws and does not count in Context::timeUntilNextTimer. A NaN, negative or
    /// infinite value counts as 0 (an infinite one is not a huge speed-up). Timers
    /// (Context::addTimer, wb::Timer) are never scaled. Set to 0 in an update that took long, the
    /// subtree first gets the time that passed before (its widgets tick once more, in that update);
    /// set back, at most 1/60 s of it. A widget moved out of a frozen subtree
    /// runs again at once. Requests a redraw when the value changes. Returns *this.
    Widget& setTimeScale(float s);
    /// The scale setTimeScale set (after the NaN, negative and infinite rule): 1 by default.
    float timeScale() const { return timeScale_; }
    /// The scale this widget's animation time runs at: the product of timeScale() over this
    /// widget and its ancestors, times Animator::timeScale() (1 outside a window). Always finite
    /// (a product too large for a float is FLT_MAX). Style and theme transitions use the product
    /// without the Animator's scale, as they always have. It can be 0 in a tick: the one for the time
    /// before a freeze (setTimeScale). Cached: O(1) unless the subtree's
    /// scale or its place in the tree changed.
    float effectiveTimeScale() const;
    /// The product of every ancestor's and this widget's renderTransform().matrix(bounds()),
    /// root first: maps this widget's frame to window layout units. Identity when no widget of
    /// the chain is transformed. O(depth).
    Affine2 windowTransform() const;
    /// A window point (layout units) in this widget's frame; nullopt through a singular chain.
    std::optional<Vec2> mapFromWindow(Vec2 windowPoint) const;
    /// A point in this widget's frame mapped to the window (layout units), through
    /// windowTransform().
    Vec2 mapToWindow(Vec2 p) const;
    /// The axis-aligned box of r (this widget's frame) mapped to the window.
    Rect mapRectToWindow(Rect r) const;
    /// A host property animations can drive by name (AnimProperty::Custom, a theme's `x-<name>`):
    /// `set` receives each value (from the animation step, a start or a stop; never from layout
    /// or paint), `get` gives the value a key that starts from the current value reads (an empty
    /// `get` reads 0). Both are user code: they may remove widgets (deferred) or start and stop
    /// animations, and a throw propagates (see AnimationBuilder for the destructor's start).
    /// Registering a name again replaces it (also from inside its own setter); an empty `set`
    /// removes it, and its running tracks stop writing. Never relayouts by itself.
    void setAnimatableProperty(std::string name, std::function<void(float)> set, std::function<float()> get);
    /// Drops the style values animations wrote (AnimProperty::Background, Foreground,
    /// BorderColor, Radius, SkinTint, SkinFrame) and the effect values
    /// (EffectAmount .. EffectColor, ShaderParam): style() is the theme's, effects() the resolved
    /// effects and the skin's frame the frame clock's again at once. An animation still running on
    /// them writes them again at its next update. Repaints, never relayouts.
    void clearAnimatedStyle();

    /// Moves its window's focus here. A no-op unless the widget is focusable, effectively visible
    /// and enabled, and attached to a window. The previous holder's `blurred` fires first, then
    /// this widget's `focused`; both widgets' Focused state is already updated. It does not
    /// scroll the widget into view (keyboard and gamepad navigation do): call scrollIntoView().
    void focus();
    /// Whether this widget holds its window's focus (a focused descendant does not count, nor
    /// does a player's focus, Window::playerFocus, though that sets the Focused state too).
    bool hasFocus() const;
    /// Whether the window's focus or any player's focus (Window::playerFocus) holds this widget:
    /// the Focused state. For painting what focus shows (an item view's current-cell ring); to
    /// gate input, use hasInputFocus(). A widget focused by two players (or by the window and a
    /// player) has one internal state for all of them: an item view's current item is shared.
    bool hasAnyFocus() const { return state_.has(WidgetState::Focused); }
    /// Whether this widget holds the focus the event being routed came through: a scoped
    /// player's focus for that player's pad events (Window::playerFocus), else the window's
    /// focus (keys, text, pads with no scoped player, and outside routing). Widgets gate their
    /// own key and pad handling on it (an item view's D-pad moves, a ScrollArea's line steps),
    /// so an event reaches them the same through either focus, and one bubbling up from a
    /// descendant that holds the other focus is left alone.
    bool hasInputFocus() const;
    /// Overrides focusable() without a subclass: true makes the widget a focus target (focus(),
    /// Tab, spatial navigation, a click), false takes that away, and nullopt goes back to
    /// focusable(). Taking it away from the focused widget blurs it, as disabling does (its
    /// `blurred` fires). Updates the accessibility tree. Returns *this.
    Widget& setFocusable(std::optional<bool> f);
    /// Whether the library treats the widget as focusable: the setFocusable value when set,
    /// otherwise interactive() or focusable(). Everything that asks whether a widget can take
    /// focus asks this.
    bool isFocusable() const { return focusableOverride_ ? *focusableOverride_ : interactive_ || focusable(); }
    /// Makes a plain widget take input without a subclass, for the activation signals
    /// (`activated`, `doubleClicked`, `secondaryClicked`): true makes it focusable (as
    /// setFocusable(true) does, unless setFocusable(false) is set), so it takes focus on a press
    /// and from Tab, Enter and Space activate it, and it gets the activation Action in the
    /// accessibility tree. Turning it off blurs the focused widget, as setFocusable(false) does.
    /// Widgets that already take input (every widget whose isFocusable() is true: Button and its
    /// kinds, Checkbox, Radio, Dropdown, Slider, TextField, TextEdit, the item views, MenuItem,
    /// TabBar, ToolButton...) emit the signals without it. Default false. Returns *this.
    Widget& setInteractive(bool on);
    /// Whether setInteractive(true) is set.
    bool interactive() const { return interactive_; }
    /// Whether a completed primary click (mouse, pen or touch) activates the widget. Default
    /// true. When false, the press still focuses the widget (when it is focusable, as before),
    /// but the click neither calls activate() nor emits `activated`: a Button's `clicked` does
    /// not fire either. Enter, Space and gamepad A (the window's focus and a player's) and the
    /// accessibility Activate action still activate it, and `doubleClicked` and
    /// `secondaryClicked` are unchanged. A slot or a grid cell that a click only selects and
    /// that the keyboard or a pad uses: connect `activated` for the keys and the pad, and
    /// `doubleClicked` for the mouse. ItemView rows already behave this way (a click selects
    /// the row, a double click or Enter emits the view's `activated`); this setting does not
    /// change them. Returns *this.
    Widget& setActivateOnClick(bool on) {
        activateOnClick_ = on;
        return *this;
    }
    /// Whether a primary click activates the widget (setActivateOnClick; default true).
    bool activateOnClick() const { return activateOnClick_; }
    /// Overrides cursor() without a subclass: the pointer cursor shown over this widget (also
    /// while it holds a mouse or pen capture); nullopt goes back to cursor(). When the widget owns
    /// the cursor now (it is hovered, or the capturer), the cursor changes at once. Runs no user
    /// code. Returns *this.
    Widget& setCursor(std::optional<PlatformBackend::Cursor> c);
    /// The cursor the window shows for this widget: the setCursor value when set, otherwise
    /// cursor().
    PlatformBackend::Cursor effectiveCursor() const { return cursorOverride_ ? *cursorOverride_ : cursor(); }
    /// Focus into this subtree: this widget when it can take focus (focusable, enabled, drawn, in a
    /// window, not awaiting removal and in the modal region); otherwise, for a remembering focus
    /// group, the remembered descendant when it can; otherwise the first descendant Tab would stop
    /// at (Window::focusFirstIn). Returns whether focus is now here or inside. It does not change
    /// Window::focusVisible() or scroll anything into view.
    bool enterFocus();

    /// Focus maps for spatial navigation (Tab and Shift+Tab ignore them). While this widget has
    /// focus, navigating in `d` goes to `target` instead of the spatial guess: a target that can
    /// take focus gets it, a container is entered through its enterFocus(), and a target that
    /// can do neither (hidden, disabled, destroyed, awaiting removal, in another window, outside
    /// the modal region, or this widget) is ignored. On a focus group it applies when the group's
    /// own search in `d` finds nothing. Null clears the direction (also a blockFocus). A target
    /// that is an ancestor container of the focused widget acts as a block (its enterFocus()
    /// finds focus already inside and keeps it on the same widget). The target is watched: its
    /// destruction clears it. Returns *this.
    Widget& setFocusNeighbor(NavDirection d, Widget* target);
    /// Navigation in `d` from this widget (or, on a group, out of its edge in `d`) stays put and is
    /// consumed. setFocusNeighbor for `d` replaces it.
    Widget& blockFocus(NavDirection d);
    /// Makes this widget a focus group (std::nullopt: a plain widget again, its memory dropped).
    /// Spatial navigation from a widget inside searches its innermost group first; FocusGroup's
    /// wrap rules apply at the group's edges. Every focus change records the newly focused widget
    /// in each remembering group among its ancestors; memory never moves focus by itself.
    Widget& setFocusGroup(std::optional<FocusGroup> g);
    /// Null when the widget is not a focus group.
    const FocusGroup* focusGroup() const;
    /// Makes this subtree a focus area for one player's pad (Window::playerFocus has the
    /// routing): that player's D-pad, stick, A and B act inside it with a focus of its own, while
    /// the window's focus (keyboard, mouse, touch, accessibility) is unchanged. nullopt (the
    /// default) or a negative player removes it. A change clears the player focus it no longer
    /// scopes.
    ///@{
    Widget& setPlayerScope(std::optional<int> player);
    std::optional<int> playerScope() const;
    ///@}
    /// Asks each ancestor, innermost first, to reveal this widget where it is drawn: revealRect()
    /// gets the widget's bounds (grown by the focus ring's offset + width while the ring shows)
    /// mapped through the render transforms of the widget and of the widgets between it and that
    /// ancestor (as bounding boxes) and clipped by the clipping ones among them, in the
    /// ancestor's frame, read again after every inner one has scrolled. Keyboard and gamepad
    /// focus navigation reveal the same way (and move focus by where widgets are drawn). `align`
    /// places the widget in each ancestor (RevealAlign). This call animates in a ScrollArea with
    /// smooth scrolling on (ScrollArea::setSmoothScrolling); focus navigation's reveals stay
    /// instant.
    void scrollIntoView(RevealAlign align = RevealAlign::Nearest);

    /// Includes Disabled when the widget is effectively disabled.
    WidgetStates state() const;
    /// A child styled by its parent's state: when this widget's style resolves (theme rules,
    /// skins, setSkin and setStyle patches, and their transitions), its state counts as
    /// state() | (parent()->state() & bits), so an icon inside a checkable Button gets
    /// `Icon.heart:checked` rules while the Button is checked (bits Checked), or follows the
    /// Button's hover and press (Hovered, Pressed). Only the parent's own state() is read (not
    /// what it inherits in turn). A change of the parent's state restyles the child in the next
    /// update, with the child's transition. state() itself, accessibility and the focus ring are
    /// unchanged: the bits only style. Default none (the empty mask), which costs nothing.
    /// Returns *this.
    Widget& setInheritedStates(WidgetStates bits);
    /// The bits setInheritedStates set (empty: none).
    WidgetStates inheritedStates() const { return inheritedStates_; }

    /// Marks this widget and every ancestor for measuring and arranging again, and its window
    /// for a layout pass on the next update.
    void invalidateLayout();
    /// Requests a redraw (Context::requestRedraw) without a layout pass; a no-op outside a window.
    void invalidatePaint();

    /// measure(available) through a cache of the last two available sizes (compared exactly;
    /// NaN counts as +inf). A miss after invalidateLayout() on this widget or a descendant, or
    /// when the window's layoutEpoch() changed (theme, scale or font changes). Layout containers
    /// measure their children with it; a container that calls measure() directly still works,
    /// uncached.
    Size measureCached(Size available);
    /// arrange(r), unless r equals the rect of the last arrangeCached and nothing in the subtree
    /// was invalidated since (and the window's layoutEpoch() is the same).
    void arrangeCached(Rect r);

    /// Mutable access invalidates layout, so edits apply on the next update().
    ///@{
    LayoutParams& layout() { invalidateLayout(); return layout_; }
    const LayoutParams& layout() const { return layout_; }
    ///@}

    /// Scopes a theme to this widget's subtree (null: inherit again). Re-resolves the subtree
    /// without animating and invalidates layout and paint.
    void setTheme(std::shared_ptr<const Theme> t);
    /// The nearest scoped theme, else the context's (themes::dark() for a detached widget). The
    /// search walks up the parents, except that at a widget whose themeSource() is non-null it
    /// continues from that widget instead (a Popup continues from its anchor).
    const Theme& theme() const;
    /// Exempts this subtree from the user's text size (default false): inside it, font sizes are
    /// scaled by the scale preset's font scale alone (clamp(scalePreset().fontScale, 0.5, 4)),
    /// ignoring the system and app text scale (Context::textScale). For a HUD whose layout is
    /// tuned to fixed sizes while its menus follow the system. Inherited through the parents (not
    /// through a Popup's anchor). A change of fixedTextSize() here re-resolves the subtree's
    /// styles without animating, invalidates its layout, and runs Widget::themeChanged() on it in
    /// the next update (not Context::themeChanged or fontFactorChanged). Moving a widget across
    /// the boundary (moveTo) does the same for the widget moved.
    Widget& setFixedTextSize(bool on);
    /// Whether this widget or an ancestor set setFixedTextSize(true).
    bool fixedTextSize() const;
    /// The factor this widget's font sizes are multiplied by: Context::fontFactor(), or in a
    /// fixedTextSize() subtree clamp(scalePreset().fontScale, 0.5, 4); 1 outside a Context.
    /// style(), partStyle(), resolveStyle() and TextSpec::fontSize already include it; a custom
    /// widget scaling a font size of its own multiplies by it.
    float fontFactor() const;
    /// Gives this subtree a layout direction of its own; nullopt: inherited again. When that changes
    /// layoutDirection() here, the subtree lays out again and is redrawn, and so do the popups
    /// that belong to it. Styles are not resolved again. The same value again does nothing.
    Widget& setLayoutDirection(std::optional<LayoutDirection> d);
    /// The direction in force: this widget's own, else that of the nearest ancestor that has one,
    /// else the Context's. The search goes the way theme()'s does, so a popup, menu or tooltip
    /// follows the widget it belongs to; a DockSpace's floating frames and windows follow it too.
    /// Outside a Context a widget with none set is LeftToRight. Until RightToLeft is set somewhere in
    /// the Context this costs next to nothing.
    LayoutDirection layoutDirection() const;
    /// r (in the frame of bounds(), as paint() and pointer positions are) reflected left to right
    /// inside bounds() when layoutDirection() is RightToLeft; r itself otherwise. For a widget that
    /// draws or hit-tests parts of its own: work a part's place out as for left to right, and
    /// reflect it once, where both paint() and handleEvent() get it from.
    Rect mirrored(Rect r) const;
    /// The current, animated style. The first call resolves it. A theme mutated in place (or
    /// a different theme object) is picked up, without animating, on the next Context::update().
    /// A Hovered rule that changes layout (padding, font size or family) re-lays out the window,
    /// and a widget that then moves or shrinks out from under a resting pointer loses the hover,
    /// which undoes the rule, and so on: hover may flip every frame. Keep hover rules to colours,
    /// borders, radius and shadow.
    const Style& style() const;
    /// theme().resolve(type, tag, states, part) with the font scale (Widget::fontFactor) in its
    /// fontSize, as style() has it: the look of something another widget draws, such as a grid's
    /// cells, for measuring its text (TextSpec::style). It is what the theme says: another widget's
    /// own setSkin and setStylePatch are not in it.
    Style resolveStyle(std::string_view type, std::string_view tag, WidgetStates states,
                       std::string_view part = {}) const;

    /// The size of `text` in layout units as drawText draws it. With no `spec.options.maxWidth` the
    /// width is unlimited, so to measure wrapped or elided text set it to the width of the box
    /// it will be drawn in. {0, 0} for a widget outside a Context. While a transform that scales is
    /// pushed, text is shaped for the bigger or smaller pixels, and the drawn size can differ from
    /// this one by the rounding of glyphs to pixels. Lays out through the Context's text cache, so
    /// calling it every frame is cheap.
    Size measureText(std::string_view text, const TextSpec& spec = {}) const;
    /// Draws `text` in `box` (layout units) as a Label of that style does: placed by
    /// `spec.align` and `spec.verticalAlign`, and clipped to `box` when it is bigger. Each of
    /// several lines is aligned on its own, by its glyphs. With Start, one that does not fit shows
    /// the start of its paragraph: cut at the right when that reads left to right, else at the left. With
    /// Center it is cut at both sides, and with End at the side where the layout starts.
    /// `box` is a real place: reflect it with mirrored() for a right-to-left layout. With no
    /// `spec.options.maxWidth`, text that wraps, elides or has a line limit fits the box's width. Returns the
    /// text's own box, before any clipping, also for text that draws nothing because it is transparent, so
    /// something can be placed beside it. Call it while painting. A widget outside a Context and a `box` that
    /// is not finite draw nothing and return an empty rect.
    Rect drawText(Painter& p, std::string_view text, Rect box, const TextSpec& spec = {}) const;
    /// Draws `text` at `point`, which the alignments place on the text's box: Start puts its left
    /// (or top) there, Center its middle, End its right (or bottom); in a right-to-left layout Start puts
    /// its right there and End its left. It is never clipped. Several lines
    /// are aligned one by one. Otherwise as drawText.
    Rect drawTextAt(Painter& p, std::string_view text, Vec2 point, const TextSpec& spec = {}) const;

    /// Everything paint() may draw outside bounds(): the bounds, united with the shadow's quad
    /// (offset, expanded by 1.5 * blur) and, while it shows, the focus ring; then outset by the
    /// effects' reach: a spread's (detail::spreadReach; Outline: its radius; Glow and
    /// DropShadow: radius * 3 + |offset|) plus a deform's (detail::deformReach: its amplitude;
    /// ScalePulse: (that ink's half-diagonal + the spread's reach) * amplitude / 100, as the
    /// spread pulses with the composite). Painting skips a widget whose ink bounds miss the clip, and its whole subtree with it (children are
    /// expected inside their parent's ink; one that overflows a culled, non-clipping parent is not
    /// painted). The anti-aliasing fringe (half a physical pixel outside the shapes) is not
    /// included, so at a clip edge it may be culled with its widget. Override when paint() draws
    /// further out.
    virtual Rect inkBounds() const;

    /// Layout containers call it through measureCached, so it must have no side effect that
    /// paint relies on: state that paint reads is recorded again in arrange().
    virtual Size measure(Size /*available*/) { return {0, 0}; }
    /// Sets bounds() and places the children. A scrolling ancestor (ScrollArea) may later move an
    /// arranged subtree by shifting every bounds() without calling arrange again, so an override
    /// must keep positions it derives relative to bounds(), not as window coordinates.
    virtual void arrange(Rect r) {
        bounds_ = r;
        if (r.w != resizedSize_.w || r.h != resizedSize_.h) sizeChanged();
        if (style_.self.current.triggers.disappear) noteArrangedDirection();
    }
    /// Shadow, background (skin or rounded fill), border, then paintContent. Transparent colors
    /// emit nothing. Children are painted afterwards by Context::paintWindow.
    virtual void paint(Painter&);
    /// Handles an event routed to this widget, positions in its own frame. Returning true
    /// consumes it; false passes it on to the parent.
    virtual bool handleEvent(const Event&) { return false; }
    /// Whether the widget can take focus (focus(), Tab and spatial navigation). Default false.
    /// setFocusable overrides it; the library asks isFocusable(), which also counts
    /// interactive().
    virtual bool focusable() const { return false; }
    /// Whether the widget takes text input while focused. Focusing such a widget starts the
    /// platform's text input (PlatformBackend::setTextInput); focusing one that does not stops it.
    virtual bool acceptsTextInput() const { return false; }
    /// The pointer cursor shown while a mouse or pen hovers this widget (the window sets it through
    /// PlatformBackend::setCursor on every mouse or pen hover change). While a mouse or pen holds a
    /// live capture (a press on this widget, until its release, a Cancel or the capture being
    /// dropped), the capturer owns the cursor: its window shows the capturer's cursor() wherever
    /// the pointer is, and hover changes do not set it; when the capture ends, the hovered
    /// widget's cursor (Arrow for none) returns. A drag session's own cursor (drag_drop.hpp:
    /// Arrow over a target, NotAllowed elsewhere) wins over both. setCursor overrides it; the
    /// window asks effectiveCursor().
    virtual PlatformBackend::Cursor cursor() const { return PlatformBackend::Cursor::Arrow; }
    /// Where text input goes (the content box and the caret), for a widget that accepts it.
    virtual std::optional<TextInputArea> textInputArea() const { return std::nullopt; }
    /// The platform text input hints (the keyboard kind) while this widget is focused and accepts
    /// text input. Asked during focus changes (also while a focused widget is being destroyed) and
    /// by refreshTextInput(), so it must not throw and must not change the widget tree; answer from
    /// state, as acceptsTextInput() does. The default is TextInputOptions{}: ordinary text.
    virtual TextInputOptions textInputOptions() const { return {}; }

    /// Fires children-first, while the widget is still fully alive (derived parts intact) and
    /// already detached from its parent. remove()/destroyWindow() calls made from a handler are
    /// deferred until the outermost dispatch scope ends. ~Widget itself runs no user code.
    /// Siblings are torn down back to front. It fires only on removal or window/context
    /// teardown (never for widgets outside a window tree). Handlers must not throw (teardown is
    /// noexcept, so a throw terminates) and must not add children to a dying widget (debug assert).
    Signal<> destroyed;
    /// Fires when the widget gains focus, through focus() or focus navigation. A blurred handler
    /// that moves focus on again suppresses it for the widget that would have received it.
    Signal<> focused;
    /// Fires when the widget loses focus: another widget is focused, or the widget is
    /// removed, hidden (or an ancestor is) or disabled. On removal it fires before any destroyed.
    /// It is only emitted for a widget whose `focused` signal fired.
    Signal<> blurred;
    /// The activation signals (gap 40), emitted on a widget that takes input: one made
    /// setInteractive(true), or any isFocusable() widget (Button, Checkbox, TextField...). The
    /// pointer ones go to the widget the press hit: a hit-test visible child takes the press
    /// itself (make decorations setHitTestVisible(false)). Each runs inside a dispatch scope, so a
    /// slot may remove the widget (the removal waits for the scope's end); a widget awaiting
    /// removal is not signalled. Positions are relative to the top-left of bounds().
    ///@{
    /// Fires after activate() (the override's work first: a Button's `clicked`, then this): when
    /// a primary click completes on the widget, on Enter or Space (not their repeats) or gamepad
    /// A while it is focused, and on the accessibility Activate action. Not emitted when
    /// activate() removed the widget.
    Signal<> activated;
    /// A primary Down that is the second of a double click (PointerEvent::clicks 2, mouse, pen or
    /// touch), after the Down's dispatch, with the press position. The two clicks still each
    /// emit `activated`; a third click emits nothing here.
    Signal<Vec2> doubleClicked;
    /// A secondary click: the right button (2) released inside the widget, where it was pressed;
    /// or a touch held still for the long-press time (GestureSettings::longPressSeconds, the
    /// drag long press's kLongPressSeconds by default) within the touch slop, at that deadline
    /// while the finger is still down. The held finger then clicks nothing on release, and its
    /// press gets a Cancel. A long press arms only while this signal has a connection; it yields
    /// to a context menu of the widget or a nearer ancestor, to a widget whose acceptsTouchHold is
    /// true, to a recogniser's long press and to a drag press (setDragSource: the drag wins). The
    /// position is the press's, or the finger's last within the slop.
    Signal<Vec2> secondaryClicked;
    ///@}
    /// The new bounds size (layout units), when a layout pass changes it: on the first layout
    /// (from 0 to its first size) and on every later size change, never on a move alone. A
    /// size that changes and changes back within one update emits nothing. Emitted after the
    /// layout pass, outside every arrange and inside a dispatch scope (the after-layout step of
    /// Context::update, in tree order, parents first, before the afterLayout() hooks), so a
    /// handler may run user code. Whatever a handler invalidates is laid out again in the same
    /// update (the second layout round), and the sizes that round changes are emitted after it;
    /// sizes changed by the second round's handlers wait for the next update. A widget whose
    /// removal is pending is not signalled. A handler connected after the widget's first layout
    /// gets the next change, not a replay of the current size. The root's resized is its window's
    /// resize signal in layout units (Window::resized gives the logical size). A widget with no
    /// connection costs a size compare per arrange.
    Signal<Size> resized;
    /// True when the hover (the window's hovered widget, see Hovered) enters this widget's
    /// subtree, false when it leaves it: the same enter and leave rules and the same order as
    /// hoverWithinChanged (innermost first; on one hover change, the leaves before the enters),
    /// so moving between a widget and its descendants fires nothing on it. Emitted after the
    /// event dispatch that changed the hover, or later in the same update for a change made
    /// elsewhere (a hide, a removal, a layout that moved widgets under a resting pointer), in a
    /// dispatch scope, so handlers may run user code (removals are deferred). A widget that is
    /// destroyed, awaiting removal or in another window by then is not signalled. Only changes
    /// that happen while the signal has a connection are emitted.
    Signal<bool> hoverChanged;

    /// A per-frame handler without a subclass: fn(dt) runs in every Context::update through the
    /// base tick() (same dt and rules as tick: seconds scaled by effectiveTimeScale(), not while
    /// it is 0, but for the one tick that startTicking describes) and keeps running while it returns true. Setting a handler starts
    /// ticking; on a widget in no window yet (a constructor) it starts when the widget is added
    /// to one. Once it returns false it is removed; call onTick again for a new run. An empty fn
    /// removes the handler. The handler may remove its own widget (removal is deferred) or set
    /// another handler; it is never called after the widget is destroyed. A subclass that
    /// overrides tick() without calling Widget::tick never calls it.
    Widget& onTick(std::function<bool(float dt)> fn);

protected:
    /// Level 1 of the animation engine: once called, tick(dt) runs in every Context::update (its
    /// animation step, inside a DispatchGuard, with dt * effectiveTimeScale(), the Animator's
    /// scale times the subtree's (setTimeScale); not while that is 0, but for one tick when it became
    /// 0 with time still to give, after a long update's wait or while a sleeper was being woken: its dt is
    /// the time before, so never divide a dt by the scale)
    /// until it returns false,
    /// and each update in which a tick ran requests a redraw (except for a widget that is not drawn
    /// and whose ticksWhenHidden() is false). Idempotent while ticking; call it again to tick again
    /// after tick returned false.
    /// Does nothing for a widget in no window (call it once the widget is in one). A destroyed
    /// widget is never ticked. tick is user code: it may remove widgets (deferred), start
    /// animations and throw (the exception propagates from update()).
    /// Calling it again while sleeping (see sleepTicking) wakes the widget: its next tick runs in
    /// the next update, its dt covering the time slept.
    /// Started inside an update, before its animation step, the first tick runs in that update with
    /// at most 1/60 s (times effectiveTimeScale()) of its dt: the wait before it was not this
    /// animation's. A widget that ticks already gets the whole dt, also when it begins something new.
    void startTicking();
    /// One animation step for a widget that startTicking started: `dt` is in seconds, already
    /// scaled by effectiveTimeScale(). Return true to keep ticking. The base runs the onTick
    /// handler, if one is set, and returns its answer; with none it returns false.
    virtual bool tick(float dt);
    /// For a ticking widget that has nothing to show until a moment ahead (a delay): skips its
    /// ticks until `seconds` of animation time (dt * effectiveTimeScale()) have passed, then ticks once with
    /// a dt covering the whole wait. Meanwhile the widget requests no redraw and
    /// Context::timeUntilNextTimer reports the wake (unless the widget is not drawn and its
    /// ticksWhenHidden() is false), so the frame clock can sleep. Call it from
    /// tick (returning true) or anywhere while ticking; does nothing while not ticking or for
    /// a non-positive or NaN `seconds`. startTicking wakes it early.
    void sleepTicking(float seconds);
    /// Wakes a sleeping widget (its next tick runs in the next update) and returns the animation
    /// seconds it slept, which that tick's dt then leaves out: a widget about to change its
    /// animated state applies them first. 0 when it is not sleeping.
    float wakeTicking();
    /// Whether this widget needs its ticks while it is not drawn (hidden, or an ancestor is, or scaled
    /// to nothing). true (default): it ticks and asks for frames wherever it is. Return false when
    /// tick only moves what is seen: while it is not drawn it then asks for no frame and does not wake
    /// the app. It still ticks in the updates that run for other reasons, and dt covers the time
    /// between. An onTick handler that tick passes on to (Widget::tick) rests with it: return true
    /// while one that matters is set. Asked often: keep it cheap, and run no user code.
    virtual bool ticksWhenHidden() const { return true; }
    /// For a widget whose tooltipAt answers changed without the pointer moving (its data was
    /// replaced or moved): when the window's tooltip, pending or shown, is a tooltipAt spot (not
    /// the tooltip() chain) for this widget or a descendant, it hides, and the next pointer Move
    /// asks again and starts afresh even at the same answer. Runs no user code.
    void tooltipSpotsChanged();
    /// Draws the widget's own content. The base paint() calls it after the background and border,
    /// before the focus ring; the children paint afterwards.
    virtual void paintContent(Painter&) {}
    /// Painted after the children, over them and outside their clip (a ScrollArea's scrollbars).
    virtual void paintOverChildren(Painter&) {}
    /// A transform pushed around the children's paint, inside their clip (a ScrollArea's
    /// overscroll stretch). Paint only: hit-testing, bounds() and windowTransform() ignore it.
    /// nullopt (default) pushes nothing; a singular one paints no children. Runs no user code.
    virtual std::optional<Affine2> childrenPaintTransform() const { return std::nullopt; }
    /// Whether a point inside bounds() belongs to this widget even where a child lies there (a
    /// mouse scrollbar drawn over the content). Hit-testing then stops at this widget. `type` is
    /// the pointer's; wheel events and hover refresh test as Mouse (or the hovering pen).
    virtual bool claimsPointerAt(Vec2 /*p*/, PointerType /*type*/) const { return false; }
    /// For a widget that scrolls its children: moves every descendant's bounds() by `delta`
    /// without measuring or arranging anything, then marks the hover for a refresh after the
    /// next update's layout step and requests a redraw. Moves nothing and returns false when an
    /// open popup's anchor is in this subtree (popups follow their anchor only at layout), and
    /// outside a window: the caller must then arrange the children again.
    bool translateChildren(Vec2 delta);
    /// Scrolls so that windowRect (layout units) shows, when this widget scrolls its children.
    /// Returns whether anything moved. The children must be placed at once, so that an outer
    /// ancestor's reveal() sees them where they now are.
    virtual bool reveal(Rect /*windowRect*/) { return false; }
    /// As reveal(), placing windowRect in the viewport by `align` (scrollIntoView passes its align
    /// here). Override this one in a widget that can place what it reveals. The default calls
    /// reveal(windowRect) for every align, and ScrollArea's sends Nearest through reveal(): an
    /// override of reveal() alone runs for every Nearest reveal, while the other aligns reach it
    /// only on a widget that does not derive from ScrollArea.
    virtual bool revealRect(Rect windowRect, RevealAlign /*align*/) { return reveal(windowRect); }
    /// Asks for afterLayout() once, right after the next layout pass of this widget's window
    /// (Context::update), outside every arrange and inside a dispatch scope, so it may run user
    /// code. A no-op outside a window. Whatever afterLayout() invalidates is laid out again in
    /// the same update (a second layout round), and requests made by first-round afterLayout()
    /// calls run after it; requests made by the second round's calls wait for the next update.
    void requestAfterLayout();
    /// Runs once after the layout pass that requestAfterLayout asked for.
    virtual void afterLayout() {}
    /// Called in Context::update() after the theme or the fonts this widget uses changed (see
    /// Context::themeChanged): on every widget in every window for a Context-wide change (a font
    /// factor change, Context::fontFactorChanged, included), on a subtree for Widget::setTheme and
    /// for a change of fixedTextSize() (setFixedTextSize, or a move across its boundary), and on
    /// each widget that re-resolved against a theme edited in place (a ThemeFile reload,
    /// Theme::rule). Parents before children, at most once per update, before the Context's
    /// signals. style() is already the new theme's. Override it to drop caches
    /// built from the theme or the fonts (measured text, shaped runs) and invalidate what depends
    /// on them; that is laid out in the same update. Runs inside a dispatch scope: it may run user
    /// code and remove widgets (a widget removed, or added, by an earlier call is not called). If
    /// it throws, the exception propagates from update() and the widgets not yet called, then the
    /// signal, are called in the next update.
    virtual void themeChanged() {}
    /// Called in Context::update() after Context::setStrings or setRegion, on every widget in
    /// every window, hidden ones too: parents before children, once per update, before
    /// Context::stringsChanged. Override it to rebuild texts made from Context::strings() or
    /// Context::region() and invalidate what depends on them; that is laid out in the same update.
    /// Every window lays out and is redrawn anyway, so a widget that reads them in measure() and
    /// paint() and keeps nothing needs no override. A widget outside a window is not called, nor
    /// is one that joins later: it reads the texts when it needs them, or in its first measure().
    /// An override calls its base class's: many widgets keep their own texts right in it.
    /// Dispatch scope, removals and a call that throws are as for themeChanged().
    virtual void stringsChanged() {}
    /// Sets the platform cursor to cursor() again when this widget owns it: it holds the newest
    /// live mouse or pen capture (its window's, else another window's of the Context: one mouse;
    /// wherever the pointer is), or, with no such capture anywhere, it is its window's mouse or pen
    /// hover. The window asks cursor() only when the owner changes: a widget whose
    /// cursor depends on where the pointer is over it (a Splitter's handles) calls this when its
    /// answer changes. Nothing during a drag session. Runs no user code; a throwing setCursor is
    /// swallowed.
    void refreshCursor();
    /// For a widget whose acceptsTextInput() or textInputOptions() answer changed while it is
    /// focused (a TextEdit made read-only, a TextField made a password field): starts, changes or
    /// stops the platform's text input at once (PlatformBackend::setTextInput). Nothing when it
    /// is not the focused widget or nothing changed. Runs no user code besides those two queries.
    void refreshTextInput();
    /// Called by the input router when a click completes (pointer Down, then Up inside this
    /// widget, with the same pointer captured throughout), on Enter or Space (gamepad A) while
    /// focused, and by the accessibility Activate action. Overrides need not emit `activated`:
    /// the library emits it after this returns, for a widget that takes input. Default: nothing.
    virtual void activate() {}
    /// Children are clipped to childClipRect() while painting, hit-testing and in visibleBounds().
    virtual bool clipsChildren() const { return false; }
    /// Where a widget that clipsChildren() clips them: bounds() by default. It must lie within
    /// bounds() and is read only after arrange (a Toolbar keeps its trailing padding clear).
    virtual Rect childClipRect() const { return bounds_; }
    /// Where theme() continues after this widget (instead of its parent); null means the parent.
    /// A chain that leads back to this widget goes on from the parent.
    virtual const Widget* themeSource() const { return nullptr; }
    /// Call from handleEvent while a pointer event is routed (elsewhere it asserts in debug builds
    /// and returns false), with e as this widget's handleEvent received it. If e's pointer is
    /// captured by this widget or a descendant, the capture moves to this widget, keeping its
    /// buttons, and its release can no longer be a click. The old capturer receives a
    /// PointerAction::Cancel through its own handleEvent only (no bubbling), and Pressed is
    /// refreshed on both. Returns false (changing nothing) otherwise.
    bool capturePointer(const PointerEvent& e);
    /// Whether e's pointer is captured by this widget right now. False after the capture was
    /// dropped (the widget was hidden or disabled) or moved to another widget.
    bool holdsCapture(const PointerEvent& e) const;
    /// Lets go of e's pointer capture held by this widget, as the window does when a capturer is
    /// hidden: Pressed is refreshed, and the window ignores the rest of that pointer's gesture
    /// until its next Down (no widget gets its Moves or its release, so it clicks nothing).
    /// captureDropped is not called. Nothing when this widget does not hold it. Runs no user
    /// code.
    void dropPointerCapture(const PointerEvent& e);
    /// Drop hooks, asked by the drag session (drag_drop.hpp). dragOver answers the action this
    /// widget accepts for the event (Ignore: not a target; the session then asks the parent).
    /// Defaults: the DropHandler's over (Ignore without one), its leave, its drop (false without
    /// one). They run user code and may call Context::cancelDrag.
    ///@{
    virtual DropAction dragOver(const DragEvent& e);
    virtual void dragLeave();
    virtual bool drop(const DragEvent& e, DropAction action);
    ///@}
    /// Starts a drag of `data` with this widget as its source, from handleEvent while a Down or
    /// Move of e's pointer is routed and captured by this widget or a descendant (captureWithin):
    /// the capturer, unless it is this widget, gets PointerAction::Cancel and the session takes
    /// the pointer. Returns false, starting nothing, otherwise, or while a drag is active.
    ///@{
    bool startDrag(const PointerEvent& e, DragData data, DragOptions options);
    bool startDrag(const PointerEvent& e, DragData data);
    ///@}
    /// The data of the drag this widget is the source of, while that drag runs and until its
    /// drop begins (null otherwise, and for every other widget), so a source can keep what it
    /// carries current while the drag is in flight (an item view's keys when its rows shift).
    /// Targets see the changes from their next hook on.
    DragData* sourceDragData();
    /// Escape (key-down, not a repeat) while this widget holds a pointer of its window: the
    /// window asks each holder, before routing the key by focus, to cancel its pointer gesture
    /// (a column drag, a resize, a marquee). True consumes the Escape. Default false. May run
    /// user code; the key event itself is never sent to a widget without focus.
    virtual bool cancelPointerGesture() { return false; }
    /// Named style parts (for example {"indicator"}), each with its own Style resolved as
    /// theme().resolve(typeName(), tag(), state(), part). The list must not change over the
    /// widget's life (a style first resolved in a base constructor, before the derived list
    /// exists, is resolved again on the next access).
    virtual std::span<const std::string_view> styleParts() const { return {}; }
    /// The current, animated style of styleParts()[i]. Resolved lazily, like style(), and
    /// snapped with it. A state change starts its transition together with the widget's, but
    /// it runs for the part's own transitionSeconds. An out-of-range i asserts and returns
    /// style().
    const Style& partStyle(std::size_t i) const;
    /// style() for slot 0, otherwise partStyle(slot - 1).
    const Style& slotStyle(detail::PartSlot slot) const;
    /// th.resolve for styleParts()[part] in `state`, then the code skins (setSkin) and style
    /// patches (setStylePatch) that match: for a widget that draws a part in states other than
    /// its own (TabBar's tabs, Splitter's resting handles). A cache of these results keys on codeSkinVersion() too.
    Style resolvePartIn(const Theme& th, WidgetStates state, std::size_t part) const {
        return resolveSlot(th, state, part + 1);
    }
    /// Changes with every setSkin, clearSkins, setStylePatch or clearStylePatches that changes the
    /// code skins or style patches (0 before any).
    std::uint64_t codeSkinVersion() const;
    /// Called by the window when this widget gains (true) or loses (false) focus: hasFocus() has
    /// already changed, and the focused or blurred signal follows. Unlike those signals it cannot
    /// be disconnected, so a widget keeps its own focus bookkeeping here (TextField's caret timer).
    /// It is not called on the destructor path (a focused widget destroyed without teardown), so
    /// the destructor must clean up too. It must run no user code and must not throw.
    virtual void focusChanged(bool /*gained*/) {}
    /// Called by the window when the hovered widget (see Hovered) enters this widget's subtree
    /// (true: it is now this widget or a descendant, and was not before) or leaves it (false).
    /// On a hover change, the old hovered widget and its ancestors that are not ancestors (or
    /// self) of the new one get false first; then the new hovered widget and its ancestors that
    /// were not ancestors of the old one get true; innermost first in both. Ancestors are
    /// parents, not a popup's anchor. O(depth) per hover change. A same-window moveTo that keeps
    /// the hover inside the moved subtree gives false to the old parent and its ancestors below
    /// the nearest common ancestor of the old and new parents (before the move), then true to the
    /// new parent and its ancestors below it (after), innermost first; the moved subtree is not
    /// told (as focusWithinChanged). Like focusChanged it must run no user
    /// code and must not throw (it runs inside setVisible, setEnabled and teardown); it is not
    /// called on widgets that are being destroyed without teardown.
    virtual void hoverWithinChanged(bool /*inside*/) {}
    /// Called by the window when the focused widget enters this widget's subtree (true: it is
    /// now this widget or a descendant, and was not before) or leaves it (false). On a focus
    /// change, the old focused widget and its ancestors that are not ancestors (or self) of the
    /// new one get false first, then the new one and its ancestors that were not ancestors of the
    /// old one get true; innermost first in both, O(depth). Removing a subtree that holds focus
    /// tells the whole old chain (innermost first) before the subtree is detached. A same-window
    /// moveTo of a subtree that holds focus gives false to the old parent and its ancestors below
    /// the nearest common ancestor of the old and new parents (before the move), then true to the
    /// new parent and its ancestors below it (after), innermost first; the moved subtree is not
    /// told. It is not called on widgets being destroyed without teardown. It must
    /// run no user code and must not throw (it runs inside focus changes, setVisible, setEnabled
    /// and teardown).
    virtual void focusWithinChanged(bool /*inside*/) {}
    /// Whether Tab and Shift+Tab pass over this focusable widget. It still takes focus by click,
    /// focus(), arrow keys and the D-pad (spatial navigation ignores it), and Tab moves on from
    /// it as usual while it has focus. A Toolbar's ToolButtons skip Tab except its current item,
    /// an unchecked Radio skips Tab while an enabled, visible sibling is checked, and menu bar
    /// titles always skip it. It must run no user code and must not throw.
    virtual bool skipsTab() const { return false; }
    /// Whether a pointer press on this focusable widget focuses it (default true). A widget that
    /// returns false keeps focus where it was on a press and may still take it from focus(),
    /// Tab and the arrow keys. Consulted only by the press; it must run no user code.
    virtual bool focusOnPress() const { return true; }
    /// Called when the window drops a live pointer capture this widget holds because it (or an
    /// ancestor) was hidden, disabled, moved to another window or is being removed, or because
    /// Window::pushModal left it outside the new modal region: the pointer's rest of the gesture
    /// (its Moves, its release) is ignored, and no Cancel is delivered. Also when the same button
    /// of that pointer goes down again and its release never came; this widget may then get that
    /// Down next, before any afterLayout(). holdsCapture() is already false for it. It must run no
    /// user code and must not throw (it runs inside setVisible, setEnabled, moveTo and pushModal);
    /// a widget that owes a signal requests afterLayout().
    virtual void captureDropped(PointerType /*type*/, std::uint64_t /*pointerId*/) {}
    /// Whether a live pointer capture of this widget's window is held by this widget or a
    /// descendant. O(captures * depth). Runs no user code.
    bool captureWithin() const;
    /// Whether e's pointer is captured by this widget or a descendant right now (live, not
    /// dropped). Runs no user code.
    bool captureWithin(const PointerEvent& e) const;
    /// Whether w or one of its ancestors awaits a deferred removal (remove() while dispatching, or
    /// remove() waiting for its exit animation).
    /// False outside a context.
    bool removalPendingFor(const Widget& w) const;
    /// Sets or clears the Checked state bit (re-resolving the style and repainting on a change).
    void setCheckedState(bool on) { setStateFlag(WidgetState::Checked, on); }
    /// Sets or clears the ReadOnly state bit (as setCheckedState; TextField and TextEdit use it).
    void setReadOnlyState(bool on) { setStateFlag(WidgetState::ReadOnly, on); }
    /// Sets or clears the Invalid state bit (as setCheckedState; setInvalidReason uses it).
    void setInvalidState(bool on) { setStateFlag(WidgetState::Invalid, on); }
    /// Opens the context menu of this widget or its nearest ancestor (setContextMenu), as the
    /// Menu key does: only a menu of this window that is in the modal region's reach, after every
    /// other open menu chain closes, opened from the keyboard (the first enabled item focused,
    /// mnemonics shown), but with its top-left at windowPoint (window layout units: map a point of
    /// this widget's frame with mapToWindow; flipped and
    /// clamped into the window like a context click). For a widget that stands for many items (a
    /// list's current row). Returns whether a menu opened; false outside a window. Runs user
    /// code (the menu's aboutToOpen, closed handlers of the menus it closes).
    bool showContextMenuAt(Vec2 windowPoint);
    /// Called on the old parent after `child` left it: by moveTo to another parent (not a reorder
    /// within this one; child is already under its new parent), and by removal (child already
    /// detached, before its teardown: its destroyed has not fired). Not when this widget is
    /// itself being destroyed (its children's teardown tells it nothing), nor by window or
    /// Context teardown. It must run no user code and must not throw (it runs inside moveTo and
    /// removal); a widget that owes a signal requests afterLayout().
    virtual void childDetached(Widget& /*child*/) {}
    /// Called after moveTo changed window() (old is the previous window), on every widget of the
    /// moved subtree, top-down, inside a dispatch scope. It may run user code and move other
    /// widgets. Popups of the old window anchored in the subtree are already closed, so an
    /// override that owns popups moves them (closed) into the new window's overlay.
    virtual void windowChanged(Window* /*old*/) {}
    /// The menu a context click or context-menu key on `target` (this widget or a descendant)
    /// opens, asked by the window on target and then its ancestors in turn (see setContextMenu):
    /// nullopt passes the question to the parent, a Menu opens (when it is in this window), and
    /// null opens nothing (the walk stops). `point` is the click's point in this widget's own
    /// frame (window layout units when nothing is transformed), nullopt from the keys. Besides a
    /// context click or key, it is asked at every touch Down that reaches this widget and at the
    /// touch hold's deadline (the touch hold, docs/guides/gestures.md section 9), and by the
    /// touch-selection edit bar to decide on and open More (also while a scroll moves the bar).
    /// Default: contextMenu() when set, else nullopt. It runs no user code; it may only change
    /// this widget's own setContextMenu.
    virtual std::optional<Menu*> contextMenuFor(Widget& /*target*/, std::optional<Vec2> /*point*/) {
        return contextMenu_ ? std::optional<Menu*>(contextMenu_) : std::nullopt;
    }
    /// The touch hold (docs/guides/gestures.md). Whether a touch held still at
    /// `point` (this widget's frame) should be given to this widget at the deadline (touchHeld)
    /// instead of opening a context menu. Asked at a touch Down, target first, then each
    /// ancestor, and again at the deadline; it runs no user code and has no side effect.
    /// Default false.
    virtual bool acceptsTouchHold(Vec2 /*point*/) const { return false; }
    /// Called at the hold's deadline on the innermost widget whose acceptsTouchHold was true,
    /// after the window gave it the finger's capture. `e` is the finger's last event (its Down or
    /// last Move) mapped to this widget's frame, with `action` as received. handleEvent then gets
    /// the finger's later Moves, its Up or its Cancel. Runs inside a dispatch scope. Default:
    /// nothing.
    virtual void touchHeld(const PointerEvent& /*e*/) {}
    /// On a touch hold that opens a context menu: called on every widget from the hit target up
    /// to the menu's owner, innermost first, before the menu opens, with the finger's point in
    /// this widget's frame. Do here what a secondary press does in handleEvent (ItemView selects
    /// the pressed row, TextEdit puts its caret). User code may run. Default: nothing.
    virtual void touchContextPress(Vec2 /*point*/) {}

    /// The app's Edit menu, for a custom text widget (or a canvas with an undo of its own).
    /// Window::performEdit and Window::canPerformEdit ask the focused widget, then its ancestors, and the
    /// first whose canPerformEditAction is true gets the action. Override both; the defaults return false.
    ///
    /// canPerformEditAction: whether `a` would do something now (Copy: there is a selection, Undo: there
    /// is a step to undo). It may be asked for every action in every frame, so it must be cheap, change
    /// nothing and run no user code. For Paste ask PlatformBackend::hasClipboardText(), which does not
    /// read the clipboard.
    ///
    /// performEditAction: does what the action's key does in the widget, and returns whether it did
    /// anything. It is called only after canPerformEditAction was true. It runs inside a dispatch scope:
    /// its handlers may remove the widget or destroy the window, and both stay alive until it returns.
    /// The widget may be without the focus (an app asks while a menu is open).
    ///
    /// A text widget that can't do the action now keeps it from its ancestors: with nothing to undo in a
    /// field, Undo does nothing, rather than undoing something else around it. The window takes a widget
    /// for a text widget when acceptsTextInput() is true or role() is Role::TextField or Role::TextEdit, so
    /// give a read-only text widget one of these roles. A subclass of TextField or TextEdit that overrides
    /// these calls the base version for what it doesn't do itself. Its edit menu's items and its touch edit
    /// bar follow them, its keys don't.
    ///@{
    virtual bool performEditAction(EditAction /*a*/) { return false; }
    virtual bool canPerformEditAction(EditAction /*a*/) const { return false; }
    ///@}

    /// Accessibility, for custom widgets (accessibility.hpp; the tree and its bridge run these
    /// only while a screen reader is active). describeAccessibility fills `out`, which arrives
    /// reset; the default: role defaultAccessRole(role()), name label(), description tooltip(),
    /// states disabled (!enabled()), focusable, focused (hasFocus()) and checked (state().has(
    /// WidgetState::Checked)), and the actions Activate and Focus when focusable(), ShowMenu with a
    /// contextMenu(). An override usually calls the base and then adds to it. It must not change
    /// anything.
    virtual void describeAccessibility(AccessInfo& out) const;
    /// The stamp of the value describeAccessibility gives (AccessInfo::valueRevision), asked just
    /// before it: nonzero for a value that is costly to copy (TextEdit's document), unique to that
    /// value's content. When `out` already holds it, out.value arrives kept (not reset) and the
    /// describe leaves it. Default 0: the value arrives reset.
    virtual std::uint64_t accessibilityValueStamp() const { return 0; }
    /// Runs an action a screen reader asked for, returning whether it did anything. It runs
    /// inside a dispatch scope and may run user code; it should do what the same action does by
    /// hand. Default: Activate calls activate() when enabled(), Focus calls focus(), ShowMenu
    /// opens the context menu at the centre (showContextMenuAt), anything else returns false.
    virtual bool performAccessibilityAction(AccessAction action, const AccessArgs& args);
    /// Whether the app named the widget (setAccessibleName, or a label by setLabeledBy that has a
    /// name), which describeAccessibilityInto applies after describeAccessibility:
    /// a description that depends on being named (an Image is decoration until it has a name)
    /// reads it.
    bool hasAccessibleNameOverride() const;
    /// Accessibility parts: items of this widget that are not widgets (a list's rows, a tab bar's
    /// tabs). Node part i + 1 is part i. describeAccessibilityPart fills `out`, which arrives
    /// reset; accessibilityPartRect is the part's box in this widget's own frame (the frame of
    /// bounds()); performAccessibilityPartAction runs an action on part `index`, as
    /// performAccessibilityAction does for the widget.
    /// The index contract: the part virtuals are only ever called with
    /// 0 <= index < accessibilityPartLimit(), checked when the call is made (an id the platform
    /// kept after the parts shrank is rejected, and an action on a part gone since it was
    /// requested is a no-op). The parts in the tree are the accessibilityPartCount() parts from
    /// accessibilityFirstPart() on, [first, first + count), clipped to [0, limit);
    /// AccessTree::node describes any other index below the limit on demand. The defaults: the
    /// first part is 0 and the limit is the count. A virtualised view identifies its parts by
    /// absolute row index, so a row keeps its node id while the view scrolls: the limit is its
    /// full row count, and the first part and the count are its realised rows.
    /// accessibilityPartParent nests parts: the index of the part that holds part `index` (a
    /// table row holding its cells), or -1 (the default) for the widget itself. It must be below
    /// `index`; a parent part that is not built (outside [first, first + count), or not below
    /// `index`) puts the part under the widget in the tree.
    /// accessibilityPartTakesPress says whether a press of the primary button, or a touch, at `p` (a
    /// point of the part's rect, in the same frame) goes to part `index` rather than to something else
    /// the widget has there: a scroll bar over a row, a tab's close button, the edge that resizes a
    /// column. Only a TestDriver asks it, to press a part it found; the accessibility tree and its
    /// rects do not depend on it. It need not look at child widgets, must change nothing and run no
    /// user code. Default: true.
    ///@{
    virtual int accessibilityPartCount() const { return 0; }
    virtual int accessibilityPartLimit() const { return accessibilityPartCount(); }
    virtual int accessibilityFirstPart() const { return 0; }
    virtual int accessibilityPartParent(int /*index*/) const { return -1; }
    virtual void describeAccessibilityPart(int /*index*/, AccessInfo& /*out*/) const {}
    virtual Rect accessibilityPartRect(int /*index*/) const { return {}; }
    virtual bool accessibilityPartTakesPress(int /*index*/, Vec2 /*p*/, PointerType /*type*/) const { return true; }
    virtual bool performAccessibilityPartAction(int /*index*/, AccessAction /*action*/,
                                                const AccessArgs& /*args*/) {
        return false;
    }
    ///@}
    /// @cond WB_INTERNAL
    /// For parts whose numbers may name another item later (an item view's rows and cells, tabs). An
    /// action asked for by part number runs in the next update, and must then reach the item it
    /// was asked for.
    /// Another value after every change of what the part numbers name. A request made after a change the
    /// tree has not described yet is refused: its number is from before. Runs no user code.
    virtual std::uint64_t accessibilityPartsChange() const { return 0; }
    /// Binds a part to its item, for as long as the caller keeps the result. Null (the default):
    /// the number stays the part's. Runs no user code.
    virtual std::shared_ptr<detail::AccessPartTarget> accessibilityPartTarget(int /*index*/) { return nullptr; }
    /// The part a target of this widget is now, -1 when its item is gone or not shown. Runs no user
    /// code.
    virtual int accessibilityPartOfTarget(const detail::AccessPartTarget& /*target*/) const { return -1; }
    /// @endcond
    /// Whether the parts replace the child widgets in the tree (a view whose rows are drawn by
    /// recycled child widgets): the children are then skipped, except where
    /// accessibilityPartOfChild places them. Default false.
    virtual bool accessibilityHidesChildren() const { return false; }
    /// With accessibilityHidesChildren(): the part a shown descendant of this widget belongs to
    /// (a row delegate's content: its row; a column delegate's widget: its cell). The builder asks
    /// it of the children, top down: a descendant mapped to a built part becomes a node under that
    /// part, with its own description and subtree; one mapped to -1 (the default) is walked
    /// through to its children; one mapped to a part that is not built is left out, with its
    /// subtree. Hidden widgets (a parked row) are never asked. It must change nothing.
    virtual int accessibilityPartOfChild(const Widget& /*descendant*/) const { return -1; }

private:
    /// The router's activation (non-virtual): activate(), then `activated` when the widget takes
    /// input (takesActivation()) and activate() did not remove it. Runs in a dispatch scope.
    void runActivate();
    /// Whether the activation signals apply: interactive() or isFocusable().
    bool takesActivation() const { return interactive_ || isFocusable(); }
    /// Emits sig (doubleClicked or secondaryClicked) with the window point mapped to the top-left
    /// of bounds(), when takesActivation() and the widget is not awaiting removal. Runs in a
    /// dispatch scope.
    void emitPointerActivation(Signal<Vec2>& sig, Vec2 windowPoint);
    friend class Window;
    friend class Context;
    friend class CommandRegistry;  // rejects scope widgets that are being destroyed
    friend struct TestAccess;
    /// @cond WB_INTERNAL
    friend struct detail::AnimatorCore;  // tracks, ticks and the visual block's owners
    friend struct detail::SkinClocks;    // the skin paint helpers' frame clocks (skin_paint.cpp)
    friend struct detail::OwnText;       // appTexts_
    /// @endcond
    friend class ScreenStack;            // setInputExcluded on a screen leaving in a transition
    friend class Minimap;                // focusRingShows() for its Circle paint
    friend class WorldAnchorLayer;       // setInputExcluded on a slot faded to opacity 0
    friend class ValueBar;               // the next four: invalidateDrawnPaint, takeRest and dueOf
    friend class Counter;
    friend class Crosshair;
    friend class Switch;                 // and setStateFlagUndrawn, beginTime
    friend class ScrollArea;             // hasTickHandler, takeRest and dueOf
    friend class ProgressBar;            // drawn
    friend class Slider;                 // drawn
    friend class Image;                  // drawn and invalidateUndrawnLayout
    friend class TransientLayer;         // takeRest and dueOf
    /// @cond WB_INTERNAL
    friend struct detail::FocusNav;      // links itself into rememberedBy_
    friend class detail::AccessTreeBuilder;  // describes widgets and their parts, runs actions
    friend class detail::SourceWalk;         // themeSource() and directionSource()
    /// @endcond

    /// @cond WB_INTERNAL
    // The description while there is an invalid reason, in place of the widget's own (in `out`): a
    // TimeField names its current segment too.
    virtual void internalDescribeInvalid(std::string& out, const std::string& reason) const { out = reason; }
    // The description while there is one of the app's (setAccessibleDescription), in the same way: a
    // button that shows a binding says that too.
    virtual void internalDescribeApp(std::string& out, const std::string& app) const { out = app; }
    /// @endcond

    static void paintTree(Widget& w, Painter& p, Rect clip);
    static void paintChildren(Widget& w, Painter& p, Rect clip);
    detail::WidgetVisual& visual();
    /// appear: queue the child's appear trigger (a new child; moveTo decides for itself).
    void attach(std::unique_ptr<Widget> child, std::size_t index, bool appear = true);
    /// Whether setHitSlop gave this widget a slop (not all 0).
    bool hasHitSlop() const;
    /// Counts a child with a slop in (linked) or out of parent's WidgetVisual::slopChildren.
    static void slopChildLinked(Widget& parent, bool linked);
    /// Whether this widget and every ancestor are visible, in a window, with none dying.
    bool shownInWindow() const;
    /// While on, the widget and its subtree are drawn as usual but never hit-tested (pointer input
    /// passes to what lies below) and never focused (focus(), Tab and spatial navigation skip
    /// them). Focus already inside stays: the caller moves it first. Turning it on drops the
    /// pointer captures held inside (Window::dropCapturesIn: the rest of each gesture is ignored,
    /// so a held press never clicks). Re-hit-tests the hover after the next update. Runs no user
    /// code. (ScreenStack's exiting screen; a WorldAnchorLayer slot faded to opacity 0.)
    void setInputExcluded(bool on);
    /// Whether something of this widget is drawn: in a window, with this widget and every
    /// ancestor visible or exiting (a ghost), none dying, and no transform of the chain singular.
    /// Changes to a widget that is not drawn request no redraw. O(depth). ownTransform false
    /// leaves this widget's own transform out (an animation may be growing it from scale 0).
    bool drawn(bool ownTransform = true) const;
    /// invalidateLayout() for a widget that is not drawn(): no layout pass (so no redraw) when it is
    /// hidden and no parent measures it all the same. One under a singular transform keeps its room.
    void invalidateUndrawnLayout();
    /// invalidatePaint(), unless this widget is in a window and not drawn() there.
    void invalidateDrawnPaint();
    /// Sets or clears a state bit of a widget that is not drawn(). Asks for no redraw, unless the new
    /// state's style changes a size that still counts (invalidateUndrawnLayout), or plays an enter
    /// or leave animation on a widget that is only scaled to nothing.
    void setStateFlagUndrawn(WidgetState flag, bool on);
    /// Whether an onTick handler is set.
    bool hasTickHandler() const;
    /// For a ticking widget whose animation changes course: the animation seconds that its next tick
    /// would give the old course, to be applied to it first. They are the time it slept (it wakes) and
    /// what the running update's dt has beyond one frame; the new course gets that frame. Its own
    /// tick then uses dueOf(dt). 0 when there is nothing: taken already, its tick has run, or it
    /// began to tick in this update.
    float takeRest();
    /// For the tick of a class that calls takeRest: dt without the part taken before this tick.
    /// Only that class leaves it out: a subclass's tick is given all of the time. It is a share of
    /// dt, so an override may pass on the dt in parts, or scaled. Outside a tick: dt itself.
    float dueOf(float dt);
    /// Context::time() for an animation that starts now and is timed by it. The time() of the coming
    /// update less one frame while wb::App's handlers run ahead of that update.
    double beginTime() const;
    /// Whether its window has a layout pending (bounds may change before the next paint).
    bool layoutAwaited() const;
    /// Queues this subtree's appear triggers for the next appear phase (Context::update).
    void queueAppear();
    /// Whether remove() or setVisible(false) would play an exit: in a window of a live Context,
    /// shown, not exiting or awaiting removal, with a disappear trigger.
    bool canExit() const;
    /// Starts the disappear trigger as an exit (remove() when `removes`). False when there is
    /// none to play (then nothing changed).
    bool startExit(bool removes);
    /// Ends a running exit at once: stops its animation (values restored) and forgets it.
    void cancelExit();
    /// Why moveTo(newParent) may not run: nullptr when it may. `refused` is set for the cases
    /// that return false (dying or awaiting removal) rather than throw.
    const char* moveRefusal(const Widget& newParent, bool& refused) const;
    /// Detaches this widget from its parent and inserts it under newParent at index.
    void reparent(Widget& newParent, std::size_t index);
    /// After a same-window move: notifyUnavailable() when a new ancestor is hidden or disabled
    /// (as setEnabled(false) marks it when the ancestors are only disabled).
    void releaseIfUnavailable();
    static void runWindowChanged(Widget& top, Window* old);
    /// invalidateLayout() for this widget and every descendant (their caches are all stale).
    void invalidateLayoutTree();
    /// Clears both caches when the window's layout epoch differs from the one they were taken in.
    void syncLayoutEpoch();
    /// Calls hoverWithinChanged(inside) and, when hoverChanged has a connection, queues its
    /// emission in the window (Window::emitHoverSignals). No user code; the queueing never throws.
    void hoverWithinNotify(bool inside);
    /// findChild and findChildren: calls fn(w, out) on each candidate whose tag matches, in
    /// their order, until it returns true. Skips pending removals (see findChild).
    void visitFindable(std::string_view tag, bool recursive, bool (*fn)(Widget&, void*), void* out) const;
    void setWindow(Window* w);
    /// Called by setWindow for each widget put in a window, also one just added (which gets no
    /// windowChanged). Inside an attach, so an override runs no user code.
    virtual void joinedWindow() {}
    void removeNow();
    void setState(WidgetStates s) { state_ = s; }
    void setStateFlag(WidgetState flag, bool on);
    /// Tells the window that this subtree can no longer be hovered, pressed or captured.
    void notifyUnavailable();
    /// visibleBounds() when the chain has a render transform (widget_visual.cpp).
    Rect visibleBoundsTransformed() const;
    /// Whether paint() draws the focus ring: focused, focus visible, and a visible ring style.
    bool focusRingShows() const;
    /// Starts the visual tick (WidgetVisual::effectTick) when the effects are time-driven (it then
    /// requests a redraw) or a skin image animates (a finite WidgetVisual::skinNextFrame), and the
    /// widget is drawn, in a live Context (animator.cpp). Idempotent.
    void startEffectTick();
    static std::uint64_t nextSerial();
    void snapStyle() const;
    void snapStyle(const Theme& th) const;
    /// th.resolve for slot `slot` (0 the widget, i + 1 styleParts()[i]; wider than a PartSlot so
    /// that a part past the 255th never aliases another) in `state`, then the code skins
    /// (setSkin) and the style patches (setStylePatch) that match.
    Style resolveSlot(const Theme& th, WidgetStates state, std::size_t slot) const;
    /// After a setSkin or clearSkins change: re-resolves without animating and repaints.
    void skinsChanged();
    /// Keeps the direction of this arrange, for a widget that can leave with an animation: its ghost is
    /// painted as it was laid out last.
    void noteArrangedDirection();
    /// arrange() gave bounds a size other than resizedSize_: with no `resized` connection it
    /// takes the size, else the widget is queued for emitResized (no user code runs here).
    void sizeChanged();
    /// The after-layout step: emits `resized` when the size differs from the one last emitted.
    void emitResized();
    /// Whether a comes before b in a pre-order walk of their window (parents before children,
    /// siblings in child order, the root's tree before the overlay's).
    static bool treeOrderLess(const Widget* a, const Widget* b);
    /// After a setStylePatch or clearStylePatches change: as skinsChanged, and relayouts when
    /// `layout` (a removed or added entry sets a layout field).
    void stylePatchesChanged(bool layout);
    /// The code-skin re-resolve: each track's target is resolved again in the state it was
    /// resolved in (never the live state(), so a state change made before a signal handler
    /// called setSkin still transitions and starts its triggers in the next update). A running
    /// transition keeps its start and elapsed time and heads for the new target; a resting track
    /// takes it at once. A style not yet resolved, resolved against another theme or generation,
    /// or with a stale part list is left for the next snap.
    void reresolveSkins() const;
    /// Whether the widget's or a part's effects are time-driven.
    bool effectsTimeDriven() const;
    bool partEffectsTimeDriven() const;
    /// Animated style values (widget_visual.cpp): the overrides are written into
    /// style_.self.current after every snap and style update ("applied"), and taken out again
    /// (the theme's values restored) before an update computes the next style.
    void applyStyleOverrides() const;
    void unapplyStyleOverrides() const;
    /// field: 0 background, 1 foreground, 2 border (c), 3 radius (r).
    void setStyleOverride(std::uint8_t field, Color c, float r);
    void clearStyleOverride(std::uint8_t field);
    bool hasStyleOverride(std::uint8_t field) const;
    /// Starts a transition when the state changed, then advances it. Returns true while something
    /// that is drawn() animates. One that is not advances too, but requests a redraw only when its
    /// size changes and a layout still counts it (invalidateUndrawnLayout).
    /// `th` must be theme(). `frozen`: its subtree's time scale is 0, so a running transition
    /// holds (no advance, no redraw) unless reduced motion snaps it.
    bool updateStyle(float dt, const Theme& th, bool frozen = false);
    /// Gives a running transition `dt` seconds more, or its end (`snap`). Returns whether a value that
    /// layouts read changed.
    bool advanceStyle(float dt, bool snap);
    /// Gives a running transition what the running update's dt has beyond one frame, once. Returns as
    /// advanceStyle.
    bool takeStyleRest();
    /// A time scale of this widget is about to become 0 (`on`), or was 0 until now: brings the
    /// subtree's running transitions up to now, or lets them go on with one frame of this update.
    void holdStyles(bool on);
    /// Remembers the update in which something changed that styleState() reads.
    void noteStateChange();
    /// `inherited` is the parent's theme() (null: look it up). `scale` is the parent's
    /// subtreeTimeScale(): each widget's dt is dt * its own subtree scale.
    static bool updateStyleTree(Widget& w, float dt, const Theme* inherited = nullptr, float scale = 1.f);
    static void snapStyleTree(const Widget& w);
    /// Context::setTheme(t, seconds): every track blends from its current values to the theme's
    /// over `seconds` (OutCubic), with the layout values taken at once. `th` must be theme().
    void transitionStyle(const Theme& th, float seconds);
    static void transitionStyleTree(Widget& w, float seconds, const Theme* inherited = nullptr);
    /// The single destruction path: guard, mark dying, clear the window's focus/hover/capture for the
    /// subtree (blurred fires), children first (each detached), emit destroyed, delete.
    static void teardown(std::unique_ptr<Widget> self) noexcept;

    Widget* parent_ = nullptr;
    Window* window_ = nullptr;
    std::uint64_t serial_ = nextSerial();
    std::vector<std::unique_ptr<Widget>> children_;
    Rect bounds_{};
    SafeAreaBleed safeAreaBleed_{};
    bool visible_ = true;
    bool enabled_ = true;
    bool dying_ = false;
    bool pendingRemoval_ = false;  ///< queued by Context::deferRemove, cleared by its flush
    bool appearQueued_ = false;    ///< in AnimatorCore::appears
    bool moving_ = false;          ///< inside moveTo (a nested moveTo of this widget throws)
    bool hitTestVisible_ = true;
    bool inputExcluded_ = false;   ///< setInputExcluded
    bool accessHidden_ = false;    ///< setAccessibilityHidden
    bool interactive_ = false;     ///< setInteractive
    bool activateOnClick_ = true;  ///< setActivateOnClick
    std::optional<bool> focusableOverride_;                  ///< setFocusable
    std::optional<PlatformBackend::Cursor> cursorOverride_;  ///< setCursor
    WidgetStates state_{};  ///< Disabled is derived, never stored
    std::uint64_t stateChangedIn_ = 0;  ///< noteStateChange: AnimatorCore::round
    WidgetStates inheritedStates_{};  ///< setInheritedStates
    /// The state the style resolves in: state(), plus the parent's inheritedStates_ bits.
    WidgetStates styleState() const;
    std::string tag_;
    std::string label_;
    /// The tooltip's text. A rich text's is made again when it is read after a change of
    /// Context::strings (its prompts have names).
    mutable std::string tooltip_;
    /// Which texts of this widget the app set (detail::OwnText::Part bits): the library's own texts
    /// never replace those.
    std::uint8_t appTexts_ = 0;
    /// setTooltip(RichText) and setTooltipContent (allocated on first use; widget.cpp).
    struct TooltipExtras {
        std::optional<RichText> rich;
        std::function<std::unique_ptr<Widget>()> content;
        std::shared_ptr<const Strings> madeFrom;  ///< the texts that tooltip_ was made with, for `rich`
    };
    std::unique_ptr<TooltipExtras> tooltipExtras_;
    /// Whether this widget has a tooltip of any kind (text, rich or content).
    bool hasOwnTooltip() const;
    /// The window's tooltip follows a change of this widget's own tooltip (setTooltip's rule):
    /// rebuilt in place when it shows this widget's tooltip and one is left, hidden when none is.
    /// May run a content factory (user code).
    void ownTooltipChanged();
    Menu* contextMenu_ = nullptr;
    ScopedConnection contextMenuGone_;  ///< contextMenu_->destroyed: forget it
    LayoutParams layout_;
    std::shared_ptr<const Theme> theme_;
    /// The drag source and drop handler (allocated on first use).
    std::unique_ptr<detail::DragHooks, detail::DragHooksDeleter> dragHooks_;
    /// The render transform and opacity (allocated on first use; widget_visual.cpp).
    std::unique_ptr<detail::WidgetVisual, detail::WidgetVisualDeleter> visual_;
    /// Focus neighbours, the focus group and its memory (allocated on first use; focus_nav.cpp).
    std::unique_ptr<detail::FocusNav, detail::FocusNavDeleter> focusNav_;
    /// The gesture recognisers (allocated on first use; gesture.cpp).
    std::unique_ptr<detail::GestureList, detail::GestureListDeleter> gestures_;
    /// The accessible name, description, role and heading overrides and the label link (allocated on first
    /// use; accessibility.cpp).
    std::unique_ptr<detail::AccessOverrides, detail::AccessOverridesDeleter> accessOverrides_;
    /// This widget's description may have changed with no repaint in its Context: the windows of
    /// the widgets it labels (setLabeledBy) are described again. Runs no user code.
    void tellLabeled();
    /// The focus groups that remember this widget (an intrusive list through their FocusNavs, so
    /// remembering allocates nothing): ~Widget clears each one's memory (focus_nav.cpp).
    detail::FocusNav* rememberedBy_ = nullptr;

    /// Layout caches (measureCached, arrangeCached). Entry 0 is the most recently used.
    struct MeasureEntry {
        Size available;
        Size result;
    };
    std::array<MeasureEntry, 2> measureCache_{};
    std::uint8_t measureEntries_ = 0;
    bool measureStale_ = true, arrangeStale_ = true;
    /// Queued in the window's resizedQueue_ (sizeChanged), until the after-layout step.
    bool resizeQueued_ = false;
    /// Owed a themeChanged() call at the next theme-change step (Context::notifyThemeChanged).
    bool themeChangeDue_ = false;
    /// Owed a stringsChanged() call at the next strings step (Context::notifyStringsChanged).
    bool stringsChangeDue_ = false;
    /// Sets `due` (one of the two above) on this widget and every descendant.
    void markTree(bool Widget::* due);
    /// Marks this subtree owed a themeChanged() call, when it is in a window; with `signal`, the
    /// Context's themeChanged signal is owed too.
    void markThemeChanged(bool signal = true);
    /// Set by setFixedTextSize (fixedTextSize() is this or an ancestor's).
    bool fixedTextSize_ = false;
    /// Set by setLayoutDirection (layoutDirection() is this, an ancestor's or the Context's).
    std::optional<LayoutDirection> layoutDirection_;
    std::optional<LayoutDirection> arrangedDirection_;  ///< noteArrangedDirection
    /// setTimeScale (finite, >= 0).
    float timeScale_ = 1;
    /// subtreeTimeScale's cache. A stale widget's descendants are all stale (computing one
    /// computes its ancestors first), so invalidateTimeScale stops at a stale one.
    mutable float subtreeTimeScale_ = 1;
    mutable bool timeScaleStale_ = true;
    /// The product of timeScale() over this widget and its ancestors (finite; FLT_MAX at most).
    float subtreeTimeScale() const;
    /// Marks this widget's and its descendants' cached subtreeTimeScale stale.
    void invalidateTimeScale();
    /// fixedTextSize() changed for this subtree: snaps its styles, invalidates its layout and owes
    /// it a themeChanged() call.
    void fixedTextSizeChanged();
    /// layoutDirection() changed for this subtree: it lays out again, and so do its popups and the
    /// floating frames and windows of its docks.
    void layoutDirectionChanged();
    /// Where layoutDirection() continues after this widget (instead of its parent); null means the
    /// parent. A floating dock frame gives its DockSpace, whose theme it does not take. The chain can
    /// lead back to this widget (a popup whose anchor is in a float of the dock it holds): follow it
    /// with detail::SourceWalk, which ends such a loop with the direction of the popup's window.
    virtual const Widget* directionSource() const { return themeSource(); }
    Rect arrangedRect_{};
    /// The size `resized` last reported, or the last arranged size while it had no connection.
    Size resizedSize_{};
    std::uint64_t layoutEpoch_ = 0;  ///< the window's layoutEpoch() the caches were taken in

    /// Lazily resolved (hence mutable) so style() is valid before the first update().
    /// The skin clocks: the Context::time() at which `to`'s skin, mark and focusRingSkin became
    /// the resolved image (a state change, setSkin, a theme change or the first resolve). The same
    /// image across a re-resolve keeps its clock; a changed one (changed frames included)
    /// restarts it. A restart keeps the outgoing skin's and mark's clock time in skinFromAt and
    /// markFromAt: a cross-fade draws the outgoing image (Style::skinFrom, markFrom) held at the
    /// frame it showed when the transition began.
    struct StyleTrack {
        Style current, from, to;
        bool animating = false;
        double skinSince = 0, markSince = 0, ringSince = 0;
        double skinFromAt = 0, markFromAt = 0;
    };
    struct StyleState {
        StyleTrack self;
        std::vector<StyleTrack> parts;  ///< one per styleParts() entry
        float elapsed = 0;              ///< shared: parts start with the widget's transition
        const Theme* theme = nullptr;   ///< what it was resolved against
        std::uint64_t generation = 0;
        WidgetStates resolvedState{};
        WidgetStates fromState{};       ///< the state the latest transition left
        bool resolved = false;
        bool resolvedInWindow = false;  ///< resolved while in a window (a later theme change notifies)
        bool animating = false;         ///< any track
        /// A theme transition's duration (Context::setTheme(t, seconds)), which replaces the
        /// tracks' own transitionSeconds and ease (OutCubic) while it runs; 0: none.
        float themeSeconds = 0;
        std::uint64_t begunIn = 0;      ///< the update (AnimatorCore::round) of which the transition gets one frame
    };
    mutable StyleState style_;

    /// Before t.to becomes `next`: restarts t's skin clocks whose image differs between t.to and
    /// `next`, or all of them on the track's first resolve.
    void restartSkinClocks(StyleTrack& t, const Style& next, bool first) const;
};

/// @}

}  // namespace wb
