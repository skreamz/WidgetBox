#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "widgetbox/command.hpp"
#include "widgetbox/dock_layout.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class DockFrame;
class DockSpace;
class DockStack;
class Menu;
class Splitter;
class Window;

/// The format a dock drag carries its panels in (a DockDragData value).
inline constexpr std::string_view kDockPanelFormat = "widgetbox/dock-panels";

/// The panels a dock drag carries: the DockSpace they belong to (an identity only, never
/// dereferenced: compare it with an area's space()), their ids in tab order, and whether the drag
/// is a whole stack's (its empty tab-strip area dragged: every panel of the stack, its current
/// kept) rather than one tab's.
struct DockDragData {
    const DockSpace* space = nullptr;
    std::vector<std::string> panels;
    bool wholeStack = false;
};

/// Where a dock drag would land (DockArea::dropSpotAt): the layout node `target` and the side as the
/// layout stores it (DockSide: right to left, a spot at the left has DockSide::Right; Center: into
/// that stack before tab `tabIndex`, counted among the stack's tabs before the move as dockPanelsAt
/// counts them; npos: at the end), the share `fraction` the panels take on a side, whether it is the
/// area's edge (the whole area's root as target) and whether a marker gave it, and the preview
/// rectangle in window units, where it shows (the target's rect cut to the fraction on that side; the
/// stack's content for Center).
struct DockDropSpot {
    DockNodeId target = 0;
    DockSide side = DockSide::Center;
    std::size_t tabIndex = static_cast<std::size_t>(-1);
    float fraction = 0.5f;
    bool areaEdge = false;
    bool marker = false;
    Rect preview;
};

/// Where DockSpace::addPanel puts a new panel: beside (or, Center, into the stack of) the panel
/// `relativeTo`, the new panel taking `fraction` of the target's room. An empty (or unknown)
/// relativeTo means: Center into the active stack, else the first; a side at the main area's edge.
/// Left means before and Right after, as everywhere in a layout (DockSide): {"scene", DockSide::Left}
/// is left of the scene, and right of it in a right-to-left layout.
struct DockPlacement {
    std::string relativeTo{};
    DockSide side = DockSide::Center;
    float fraction = 0.25f;
};

/// A dockable panel: a vertical box whose children are its content, with a stable id (unique in
/// its DockSpace), a title and an optional icon (shown on its tab), and flags. typeName
/// "DockPanel", Role::DockPanel, not hit-test visible (a press on its empty area reaches the
/// stack below).
///
/// Panels are created by DockSpace::addPanel and live under the DockSpace: in a DockStack while
/// docked, in the DockSpace's hidden parking child while closed (or hidden by a maximised
/// panel). Docking moves them with Widget::moveTo, so their children, state and focus survive.
/// Removing a panel (remove()) takes it out of the dock layout; moving it (moveTo) to a parent
/// that is not a dock widget unregisters it from its DockSpace.
///
/// Its stack's minimum size is its panels' largest layout().minSize plus the tab bar's height,
/// taken when the DockSpace rebuilds its widgets: a minSize change applies at the next docking
/// change or relayout of the DockSpace (its next afterLayout), not at once.
class DockPanel : public BoxLayout {
public:
    DockPanel(std::string id, std::string title);
    ~DockPanel() override;

    const std::string& id() const { return id_; }
    /// A title or icon change updates the panel's tab.
    ///@{
    DockPanel& setTitle(std::string title);
    const std::string& title() const { return title_; }
    DockPanel& setIcon(std::optional<Icon> icon);
    const std::optional<Icon>& icon() const { return icon_; }
    ///@}
    /// Whether its tab shows a close button and the user may close it (default true).
    DockPanel& setClosable(bool on);
    bool closable() const { return closable_; }
    /// Whether it may be floated (default true).
    DockPanel& setFloatable(bool on);
    bool floatable() const { return floatable_; }
    /// Whether it may go to an OS window (default false): a float of only detachable panels gets
    /// its own OS window where the platform supports multiple windows (DockSpace, "OS windows"),
    /// and an OS window's dock area takes only detachable panels.
    DockPanel& setDetachable(bool on);
    bool detachable() const { return detachable_; }
    /// Asked before every close (close(), DockSpace::closePanel, the tab's close button, a middle
    /// click); false keeps the panel open. Null: always closable.
    DockPanel& setCanClose(std::function<bool()> fn);
    /// The host's state for this panel, saved with the layout and restored with it. A state a
    /// restore held for this id while no restorer could take it (a placeholder, or a panel with
    /// no restorer then) is delivered once: here when `restore` is set, or at addPanel when the
    /// panel already has a restorer.
    DockPanel& setStateSaver(std::function<std::string()> save,
                             std::function<void(std::string_view)> restore);
    const std::function<std::string()>& stateSaver() const { return save_; }
    const std::function<void(std::string_view)>& stateRestorer() const { return restore_; }

    /// The DockSpace it is registered with (null once unregistered).
    DockSpace* dockSpace() const { return space_; }
    /// Registered and in a dock tree (not closed).
    bool isOpen() const;
    /// In a floating area of the layout.
    bool isFloating() const;
    /// Makes it the current tab of its stack and its stack the active one, focuses its first
    /// focusable descendant unless focus is already inside it, and raises its frame (or its OS
    /// window: PlatformBackend::raiseWindow, with PlatformCapabilities::raiseWindows). Nothing
    /// for a closed panel.
    void activate() override;
    /// DockSpace::closePanel(*this); false when unregistered.
    bool close();

    /// Widget::setTooltip, returning this type (the tab shows it too).
    DockPanel& setTooltip(std::string text);
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    DockPanel& setTooltip(RichText text);
    /// Widget::setTooltipContent, returning this type for fluent chains.
    DockPanel& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    /// Emitted when the panel is closed and when it is shown again.
    Signal<> closed, opened;
    DockPanel& onClosed(std::function<void()> fn) {
        closed.connect(std::move(fn));
        return *this;
    }
    DockPanel& onOpened(std::function<void()> fn) {
        opened.connect(std::move(fn));
        return *this;
    }

    std::string_view typeName() const override { return "DockPanel"; }
    Role role() const override { return Role::DockPanel; }

    /// The tab this panel shows (title, icon, closable, tooltip).
    TabInfo tabInfo() const;

protected:
    /// Accessibility: a Group named by title() (unless it has a label). Activate, while open and
    /// enabled, is activate().
    void describeAccessibility(AccessInfo& out) const override;

private:
    friend class DockSpace;
    void infoChanged();

    std::string id_;
    std::string title_;
    std::optional<Icon> icon_{};
    bool closable_ = true, floatable_ = true, detachable_ = false;
    std::function<bool()> canClose_;
    std::function<std::string()> save_;
    std::function<void(std::string_view)> restore_;
    DockSpace* space_ = nullptr;
};

/// A tab stack of DockPanels: a TabView whose pages are the panels. typeName "DockStack",
/// Role::DockStack, part "empty" (the "Drop panels here" text of an empty main area). Its bar is
/// tagged "active" while it is its DockSpace's active stack (the one holding focus, or the last
/// one that did). Built and removed by its DockSpace; hosts never add pages to it directly.
/// A double click on a tab toggles maximise; a tab's close request closes that panel. Its bar's
/// drag-out is on: a tab dragged off the bar starts a dock drag (kDockPanelFormat, Move only, the
/// panel's title and icon on the drag) of its panel, and a press-drag on the empty tab-strip area
/// (past kDragThreshold; touch: a long press) drags the whole stack, its order and current kept;
/// inside a DockFrame that press moves the frame instead (DockFrame). A dock drag's
/// DragOptions::previewSize is the size its panels would float at (a whole stack's: the stack's
/// size), so its preview outside every window is the would-be window. A dock drag released over no
/// target (inside or outside the window; not cancelled, not over one of its DockSpace's areas)
/// floats its panels there, in an OS window or a new DockFrame (DockSpace, "Where a panel floats";
/// DockSpace::setFloatingAllowed; a non-floatable panel stays where it was). Its bar's context menu
/// is its DockSpace's tab menu (DockSpace::setTabMenuBuilder), the one of its window.
class DockStack : public TabView {
public:
    /// Only DockSpace can make one, so a host cannot add a stack outside its DockSpace.
    class Passkey {
        Passkey() = default;
        friend class DockSpace;
    };
    /// An empty stack; its DockSpace fills it.
    explicit DockStack(Passkey);
    ~DockStack() override;

    /// The current page as a panel (null when empty).
    DockPanel* currentPanel() const;
    /// The layout node this stack shows.
    DockNodeId node() const { return node_; }
    DockPanel* panelAt(std::size_t index) const;

    /// TabView's helpers and setters, returning this type.
    DockStack& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    DockStack& setTooltip(RichText text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    DockStack& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    /// The DockSpace's layout follows (layoutChanged at the next update).
    DockStack& setCurrent(std::size_t index);
    /// TabView::setPageInfo, returning this type.
    DockStack& setPageInfo(std::size_t index, TabInfo info) {
        TabView::setPageInfo(index, std::move(info));
        return *this;
    }
    DockStack& onCurrentChanged(std::function<void(std::optional<std::size_t>)> fn) {
        currentChanged.connect(std::move(fn));
        return *this;
    }

    /// The English of what an empty stack shows. It shows StringId::DockEmpty of Context::strings.
    static constexpr std::string_view kEmptyText = "Drop panels here";

    std::string_view typeName() const override { return "DockStack"; }
    Role role() const override { return Role::DockStack; }

    /// TabView's, noting whether a primary press is on the empty tab-strip area.
    bool handleEvent(const Event& e) override;

protected:
    std::span<const std::string_view> styleParts() const override;
    void paintContent(Painter& p) override;
    void childDetached(Widget& child) override;
    void focusWithinChanged(bool inside) override;

private:
    friend class DockSpace;
    /// Fills a dock drag of tab `index` (TabBar::dragStarting). Its `finished`, like the whole
    /// stack's, holds the DockSpace's lifetime handle, the panel ids and the size taken at the
    /// drag's start, never the stack: the stack may be gone when the drag ends.
    void tabDragStarting(std::size_t index, DragData& data, DragOptions& options);
    /// The whole-stack drag of a press on the empty tab-strip area (the drag source's prepare).
    bool prepareStackDrag(DragData& data, DragOptions& options);
    /// The DockFrame holding this stack, if any.
    DockFrame* frame() const;
    DockSpace* space_ = nullptr;
    DockNodeId node_ = 0;
    bool stripPress_ = false;  ///< the last primary press was on the empty tab-strip area
    ScopedConnection barSlots_[5];  ///< the bar's slots, dropped when the bar leaves
};

/// A widget tree of dock stacks and splitters. typeName "DockArea", Role::DockArea. Its child is the
/// top node's widget (a DockStack or a Splitter tagged "dock"); a DockSpace also has its hidden
/// parking child. The visible children fill its bounds.
///
/// Every area is a drop target for dock drags (kDockPanelFormat) of its own DockSpace, as Move. Hit
/// order at a drag position (DockSpace's constants): a marker under the pointer; else a stack's tab
/// bar tabs the panels in at TabBar::insertionIndexAt (bars win over the edge zone); else the area
/// edge (within kEdgeZone of its bounds) docks across the whole area at kEdgeFraction; else a
/// stack's content: the nearest edge whose distance, as a share of the content's width or height, is
/// below kSideZone (ties: Left, Right, Top, Bottom, as stored) splits it at kSplitFraction, otherwise Center.
/// The markers (kMarkerSize, kTouchMarkerSize for touch, kMarkerGap apart) are five around the
/// hovered stack's content centre (Center and the four sides) and four at the area's edge midpoints,
/// inset by the gap; a marker or zone whose result the layout refuses is skipped (a refused marker
/// is not shown). Refused: the dragged panel's own single-panel stack, Center on the content of its
/// own multi-panel stack (its tab bar still reorders), a whole stack onto itself, a drag of another
/// DockSpace, and in an OS window's area (osWindow()) a drag carrying any non-detachable panel. A drop overlay in the window's overlay (one per window per drag, from the drag's first
/// dock dragOver there to its end, after the floating frames and before every other overlay child)
/// shows the preview rectangle and the markers (the one in use "markerHot") while an area accepts,
/// and the tab bar under the pointer shows its insert caret; refused, the overlay is empty and the
/// drag shows NotAllowed. A drop that would change nothing (a tab on its own slot) is taken but
/// changes nothing and emits no layoutChanged. A drop that puts panels anywhere but the maximised
/// panel's stack ends the maximise (DockSpace).
///
/// A drop goes where the marker, the zone or the edge is on the screen, in either layout direction. When
/// the direction changes under a drag, or the window is resized, the markers and the preview are worked
/// out anew from where the pointer is.
class DockArea : public Widget {
public:
    /// Only DockSpace and DockFrame can make one: an area outside a DockSpace accepts nothing.
    /// (DockSpace, itself a DockArea, is made by hosts as usual.)
    class Passkey {
        Passkey() = default;
        friend class DockSpace;
        friend class DockFrame;
    };
    /// An area not yet attached to a DockSpace (the DockSpace sets it).
    explicit DockArea(Passkey) {}

    /// The DockSpace this area belongs to (set by the DockSpace, not an ancestor walk).
    DockSpace* space() const { return space_; }
    bool isFloating() const { return floating_; }
    /// The OS window this floating area fills (a float of its DockSpace in its own window), else
    /// null (the main area, a DockFrame's area).
    Window* osWindow() const;
    /// Its stacks, in tree order (depth first).
    std::vector<DockStack*> stacks() const;
    /// The visible stack whose bounds hold the point, if any. The point, here and in dropSpotAt,
    /// is in this area's own frame: window layout units unless the area or an ancestor has a
    /// render transform (map a window point with mapFromWindow). The drop feedback (markers,
    /// preview) is drawn through the area's transforms, where it is hit. A transform between the
    /// area and its stacks is not supported.
    DockStack* stackAt(Vec2 point) const;
    /// The stack showing layout node `id`, if any.
    DockStack* stackOf(DockNodeId id) const;

    /// Where a dock drag of `data` at `point` would land in this area; nullopt when nothing
    /// there accepts it (another DockSpace's drag, a refused target, outside the area). Runs no
    /// user code. `type` sizes the markers.
    std::optional<DockDropSpot> dropSpotAt(Vec2 point, const DockDragData& data,
                                           PointerType type = PointerType::Mouse) const;

    /// Widget::setTooltip, returning this type.
    DockArea& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    DockArea& setTooltip(RichText text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    DockArea& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    std::string_view typeName() const override { return "DockArea"; }
    Role role() const override { return Role::DockArea; }
    Size measure(Size available) override;
    void arrange(Rect r) override;

protected:
    DropAction dragOver(const DragEvent& e) override;
    void dragLeave() override;
    bool drop(const DragEvent& e, DropAction action) override;
    void windowChanged(Window* old) override;

private:
    friend class DockSpace;
    friend class DockFrame;
    /// The DockSpace for an area that fills an OS window: laid out as its dock is.
    const Widget* directionSource() const override;
    /// Whether its last layout went from right to left. Drops go by what shows.
    bool fromRight() const;
    DockSpace* space_ = nullptr;
    bool floating_ = false;
    bool ownWindow_ = false;  ///< it fills an OS window
    std::optional<bool> fromRight_;  ///< the direction of its last layout
    Size laidOutIn_{};  ///< its window's size then; none for a frame's area
    std::uint64_t turns_ = 0;  ///< Context::layoutTurns_ then; none for a frame's area
    struct DropScan;
    /// The spot at p and the markers to show (no user code). With `frameFloat` (a frame being
    /// moved: the float at that index), only the markers count and the spots are those
    /// dockFloatAt takes.
    DropScan scanDrop(Vec2 p, const DockDragData& data, PointerType type,
                      std::optional<std::size_t> frameFloat = std::nullopt) const;
    /// The layout node this area shows at its top (the main root, or its float's root).
    DockNodeId rootNode() const;
    /// Empties this area's feedback in its window's drop overlay.
    void hideDrop();
    bool handlerTarget_ = false;  ///< the last over of a non-dock drag went to the DropHandler
};


namespace detail {
void raiseDockFrameOf(Widget& target);
class DockDropOverlay;
}

/// A floating dock area inside the window: a child of the window's overlay holding a floating
/// DockArea (area()), built and removed by its DockSpace for each floating area of its layout.
/// typeName "DockFrame", Role::DockFrame; its style draws its background, border, radius and shadow,
/// and the area fills it inside the border.
///
/// Its rect (frameRect(), window layout units) is the float's rect in the layout. It is kept so that
/// its tab strip stays reachable: with c the window's contentRect() and w its width, y in [c.y, c.y
/// + c.h - kKeepVisible] and x in [c.x - w + kKeepVisible, c.x + c.w - kKeepVisible] (also when the
/// window shrinks: the clamp runs from its afterLayout(), never from arrange), and its size never
/// goes below its content's minimum (the stacks' minimums, the splitters' handles, the border). It
/// is placed like a Canvas child of the overlay (top-left anchors, offsets spanning its rect minus
/// contentRect()'s origin).
///
/// Pointer: a press anywhere in it raises it above the other frames (popups, dialogs and toasts stay
/// above every frame), also when a widget inside consumes the press. Dragging the empty tab-strip
/// area of any of its stacks moves it (a captured gesture, not a drag session); while it moves, the
/// markers (not the zones) of the dock area under the pointer show, and releasing on one docks the
/// whole frame there (DockSpace's layout: dockFloatAt), so a plain move never docks. Its edges
/// (kResizeZone; touch kTouchResizeZone) and corners resize it, showing Cursor::ResizeH, ResizeV,
/// ResizeNWSE or ResizeNESW. Escape during a move or resize puts it back where it was. The new rect
/// goes into the layout at the release (layoutChanged).
///
/// It is laid out in the direction of its DockSpace, unless it is given one of its own. Its rect and its
/// edges are real places: they stay when the direction changes, and only what is inside mirrors.
class DockFrame : public Widget {
public:
    /// Only DockSpace can make one.
    class Passkey {
        Passkey() = default;
        friend class DockSpace;
    };
    /// A frame holding an empty floating area; its DockSpace places and fills it.
    explicit DockFrame(Passkey);
    ~DockFrame() override;

    static constexpr float kResizeZone = 6, kTouchResizeZone = 12, kKeepVisible = 32;
    static constexpr Size kDefaultSize{320, 240};
    /// How far the pointer is inside the top corner of a frame, or OS window, that a drag's release makes:
    /// the left corner, or the right one in a right-to-left layout.
    static constexpr Vec2 kGrabOffset{20, 12};

    DockArea& area() const { return *area_; }
    /// The DockSpace it belongs to (null once that is gone).
    DockSpace* dockSpace() const { return space_; }
    Rect frameRect() const { return rect_; }
    /// Moves and sizes it (window layout units), clamped as above, and records the rect in its
    /// DockSpace's layout (layoutChanged at the next update when it changed).
    DockFrame& setFrameRect(Rect r);
    /// The rect r becomes in a content rect c for a frame whose minimum size is `min`.
    static Rect clampRect(Rect r, Rect c, Size min);

    /// Widget::setTooltip, returning this type for fluent chains.
    DockFrame& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    DockFrame& setTooltip(RichText text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    DockFrame& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    std::string_view typeName() const override { return "DockFrame"; }
    Role role() const override { return Role::DockFrame; }
    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    PlatformBackend::Cursor cursor() const override;

protected:
    bool claimsPointerAt(Vec2 p, PointerType type) const override;
    bool cancelPointerGesture() override;
    /// A dropped capture (a dialog opening, the frame hidden or disabled) ends a move or resize
    /// where it is, without docking and without user code: the move's markers go, the cursor
    /// resets, and the rect is clamped and recorded at afterLayout (layoutChanged).
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    void afterLayout() override;
    void hoverWithinChanged(bool inside) override;

private:
    friend class DockSpace;
    /// The DockSpace: laid out as its dock is, wherever the window's overlay goes.
    const Widget* directionSource() const override;
    /// Real sides of the frame, whatever the layout direction.
    enum Edge : int { kLeft = 1, kRight = 2, kTop = 4, kBottom = 8 };
    struct Gesture {
        PointerType type;
        std::uint64_t id;
        int edges;  ///< 0: a move
        Vec2 start;
        Rect startRect;
        Vec2 last;  ///< where the pointer is
    };
    int edgesAt(Vec2 p, PointerType type) const;
    /// Its smallest size: the content's minimum plus the border.
    Size minimum() const;
    /// Shows r (no clamp, no layout record).
    void place(Rect r);
    /// Requests the clamp (afterLayout) when the window's content rect changed. No user code.
    void noteWindow();
    /// The move's markers at p (the area under the pointer, this frame skipped).
    void moveFeedback(Vec2 p);
    void endFeedback();
    /// Ends the gesture; restore: back to its start rect.
    void endGesture(bool restore);
    /// Raises it among its window's frames (detail::raiseDockFrameOf). No user code.
    void raise();
    /// @cond WB_INTERNAL
    friend void detail::raiseDockFrameOf(Widget& target);
    /// @endcond

    DockArea* area_ = nullptr;
    DockSpace* space_ = nullptr;
    DockNodeId root_ = 0;  ///< the root node of the float it last showed
    Rect rect_{};
    Rect seen_{};  ///< the content rect at its last arrange
    bool resized_ = false;  ///< that changed since the last clamp
    int hoverEdges_ = 0;
    std::optional<Gesture> gesture_;
    detail::DockDropOverlay* moveOverlay_ = nullptr;  ///< a move's own drop overlay (its markers)
    ScopedConnection moveOverlayGone_;
    std::optional<DockDropSpot> movedSpot_;  ///< the marker under the moving pointer
};

namespace detail {
class DockParking;
}

/// What closing an OS float window (its close button: Window::requestClose) does to its panels.
/// ClosePanels closes each closable() panel (DockSpace::closePanel, asking its canClose), as Unity
/// does, and docks back into the main area (DockSpace::dockBack) each panel that is not closable()
/// or whose canClose refuses; DockBack docks each back. The window goes once it holds no panel.
/// Destroying the window directly (Context::destroyWindow) instead parks its panels as closed
/// without asking canClose: they stay registered (references to them stay valid), each emits
/// `closed` at the DockSpace's next afterLayout, and showPanel brings it back.
enum class FloatClose { ClosePanels, DockBack };

/// The main dock area: owns the panels and the DockLayout model and rebuilds its widgets from the
/// model after every change. typeName "DockSpace".
///
/// Every change goes through the model's operations (dock_layout.hpp), then the DockSpace
/// reconciles its widgets: a node keeps its widget (DockStack, or Splitter tagged "dock") while
/// its id lives, new nodes get new widgets, dead nodes' widgets are removed, and panels are moved
/// (Widget::moveTo) into their stack at their tab index, so untouched stacks and splitters keep
/// their state and a panel's content is never rebuilt. Ids in the model with no registered panel
/// (placeholders) build nothing; addPanel with such an id lands at its place.
///
/// Splitters: each split's children stretch 0, so a resize scales the panes by their weights;
/// the model's weights are applied with setSizes only when they differ from what the splitter last
/// reported, the sizesChanged that follows the DockSpace's own setSizes is ignored (clamped sizes
/// never overwrite saved weights), and a user drag's or key's sizesChanged writes the normalised
/// sizes back as weights (a change below 1e-4 emits nothing). A stack's layout().minSize is its
/// panels' largest minSize plus its tab bar's height, set when the widgets are reconciled.
///
/// Floating areas: each float of the layout shows in a DockFrame in the window's overlay (frames(),
/// back to front, after which come the drop overlay and every other overlay child), or, an osWindow
/// float, in its own OS window (below, "OS windows"), built with the rest of the widgets (a frame is kept while it shows the same float or most of its panels). The
/// frames and the tab menu are removed with the DockSpace and follow it to another window. A panel
/// remembers where it was last docked in the main area (dockBack) and its last floating size (a new
/// float of it, Float in the tab menu). Both are kept by panel id, also after the panel is removed:
/// a panel added later with the same id (the same panel, re-created) docks back and floats as it
/// did, like a placeholder keeping its place.
///
/// layoutChanged (at most once per update: a change made from its handler is reported at the next
/// update) and activePanelChanged fire from afterLayout() after the change. Changes that handlers
/// run by a rebuild (focus, blur) make are applied by another rebuild at afterLayout.
///
/// Closing parks a panel (hidden) and emits its `closed`; showPanel puts it back where it was (in
/// its stack at its index; if that stack is gone, into the stack of a former neighbour; else at the
/// default placement) and emits `opened`. When a rebuild parks the panel holding focus (closed, or
/// hidden by a maximise), focus moves into the current panel of the stack it left, else into the
/// maximised panel, else into the active stack's current panel (its first focusable widget, else
/// that stack's tab bar), and while any panel shows in the main area one of them is active
/// (activePanel() is not null). Docking panels anywhere but the maximised panel's stack (a drop, a
/// frame docked on a marker, dockPanel, dockPanelAtEdge, dockBack, showPanel of a closed panel, a
/// new panel's placement) ends the maximise first, so they show; a drop into that stack keeps it.
/// showPanel of an open panel hidden by the maximise only makes it its stack's current tab.
///
/// OS windows. Where a panel floats: a dock drag released over no target, floatPanel and the tab
/// menu's Float put the panels in an OS window when every one of them is detachable() and the
/// platform supportsMultipleWindows(); otherwise in a DockFrame (a release outside the window at
/// the nearest point the frame's clamp allows). The OS window is a detached Window (floatWindows())
/// titled after its first stack's current panel (it follows that panel), of the float's size
/// times Context::userScale, whose root holds a floating DockArea (DockArea::osWindow()) filling
/// it; its float in the layout is osWindow, with desktopPos. Its top-left (right to left, its top right
/// corner) is DockFrame::kGrabOffset from the release's desktop point, in the desktop units of the window
/// the drag started in (a drag of
/// all of an OS float's panels, its only tab or its tab strip, moves that window there instead,
/// with PlatformCapabilities::moveWindows; without, the window stays where it is), or for floatPanel the
/// main window's origin plus the rect's top-left in desktop units; without window positions
/// (PlatformBackend::windowOrigin) the platform places it. A dock drag's end point is mapped into
/// this space's window through the desktop point before a frame is placed (a drag from an OS
/// float ends in that float's units). A window that cannot be created (createWindow throws, or
/// it would not be an OS window) floats the panels in a frame instead; nothing propagates (a restored OS float, or
/// one kept over a platform change, keeps its os and desktop point in the layout for the next
/// save, and is not tried again until the next restoreLayout or platform change). The new
/// window is raised (PlatformCapabilities::raiseWindows), and a widget of the panels that held
/// focus is focused in it (text input follows). Each OS window has its own tab menu in its overlay
/// (the same items and builder). Closing it (Window::requestClose) does floatCloseAction();
/// destroying it directly (Context::destroyWindow) parks its panels as closed (FloatClose). The
/// reconcile destroys a window whose float is gone (deferred), and removing the DockSpace
/// destroys its OS windows. An osWindow float is built as a frame by a reconcile while the platform has no
/// multiple windows: a platform changed under live OS floats (Context::setPlatform) shows them as
/// frames from the next reconcile, which the change requests (at the next update), each where its
/// window was (read from the old platform before the change, as saveLayout reads it), and a
/// platform with multiple windows swapped in (back, or for another) shows them in OS windows
/// again the same way (moved to where they were, with PlatformCapabilities::moveWindows).
/// A float with no window yet that holds a panel that is not detachable is a frame.
///
/// Re-docking across windows. A dock drag targets the dock areas of this space in whichever window
/// of the Context the pointer is over (drag_drop.hpp, "Between windows"), each showing its own drop
/// overlay; a drop that empties an OS float destroys its window, and a widget of the moved panels
/// that held focus is focused in its new window, which is raised. A dock drag resting over one
/// window's dock area for kDockRaiseDelay raises that window (once while it stays there), so a
/// window behind another can be reached. Without window positions (Wayland: windowOrigin does not
/// answer for the float) a tab, or the tab strip, dragged out of an OS float and released outside
/// it does not tear off again: it continues as the pick mode (beginDockTo; the whole stack for the
/// strip, its order and current tab kept), so moving into another window shows its targets and a
/// click docks there; Escape or a click on no target leaves the panels where they were. "Dock
/// To..." in the tab menu starts the pick mode on every platform, and "Dock Back" works from OS
/// floats.
///
/// Layout direction (Widget::layoutDirection). In a right-to-left layout the dock is the reflection of the
/// left-to-right one: a split's first child, and a stack's first tab, are at the right. The layout itself
/// does not know the direction: in it, and in every call that takes a DockSide, Left means before and
/// Right after. So the same code gives the reflected picture, and one saved text serves both directions.
/// Frames and OS windows keep their places and their rects (window units and desktop points are real
/// places), and what is inside them follows this widget's direction.
class DockSpace : public DockArea {
public:
    DockSpace();
    ~DockSpace() override;

    /// Constructs T(id, title, args...) (T derived from DockPanel) and docks it at `where` (an
    /// id already in the layout as a placeholder keeps its place instead); `where` becomes its
    /// default placement unless setDefaultPlacement already gave the id one. Throws
    /// std::logic_error for an id already registered.
    template <class T = DockPanel, class... A>
    T& addPanel(std::string id, std::string title, DockPlacement where = {}, A&&... args) {
        static_assert(std::is_base_of_v<DockPanel, T>, "addPanel: T must derive from DockPanel");
        if (panel(id))
            throw std::logic_error("wb::DockSpace::addPanel: the id is already registered");
        T& p = parkingWidget().add<T>(std::move(id), std::move(title), std::forward<A>(args)...);
        registerPanel(p, std::move(where));
        return p;
    }
    DockPanel* panel(std::string_view id) const;
    /// In registration order.
    std::vector<DockPanel*> panels() const;
    /// Docks p beside relativeTo (side) or into its stack (Center, at the end). Left is before it: at its
    /// left, or at its right in a right-to-left layout; Right is after it. False, changing
    /// nothing, when either is not registered here, relativeTo is closed, or the model refuses.
    bool dockPanel(DockPanel& p, DockPanel& relativeTo, DockSide side, float fraction = 0.5f);
    /// Docks p across the main area's edge (Center: into the main root when it is a stack). Left is the
    /// edge where the layout starts: the right one in a right-to-left layout.
    bool dockPanelAtEdge(DockPanel& p, DockSide side, float fraction = 0.25f);
    /// Asks the panel's canClose, parks it, records its place and emits its `closed`. False when
    /// it is not registered, already closed, or canClose says no.
    bool closePanel(DockPanel& p);
    /// A closed panel goes back where it was and emits `opened`; an open one becomes its stack's
    /// current tab. False when it is not registered here.
    bool showPanel(DockPanel& p);
    /// Drops a placeholder id (one with no registered panel) from the layout. Registered ids are
    /// left alone.
    void forgetPanel(std::string_view id);
    /// Shows only that panel's stack (null: the whole tree again, with its splitter sizes).
    DockSpace& setMaximized(DockPanel* p);
    DockPanel* maximized() const;
    /// The current panel of the active stack (null when none).
    DockPanel* activePanel() const;
    const DockLayout& dockLayout() const { return layout_; }

    /// Floats p (taken out of its stack, or opened when closed) at windowRect (window layout units):
    /// in an OS window of that size placed at that rect when p is detachable and the platform has
    /// multiple windows (above, "OS windows"), else in a new frame (clamped as DockFrame keeps its
    /// rect). False, changing nothing, when p is not registered here, not floatable, or the layout
    /// refuses.
    bool floatPanel(DockPanel& p, Rect windowRect);
    /// Docks a floating panel back where it was last docked in the main area: its stack at its tab
    /// index; if that stack is gone, into the stack of a remembered neighbour; else at the default
    /// placement. False when p is not registered here or not floating.
    bool dockBack(DockPanel& p);
    /// The frames of the floating areas, back to front (the layout's floats order).
    std::vector<DockFrame*> frames() const;
    /// The OS windows of the floating areas, back to front (the layout's floats order).
    std::vector<Window*> floatWindows() const;
    /// What closing an OS float window does (default FloatClose::ClosePanels).
    DockSpace& setFloatCloseAction(FloatClose action);
    FloatClose floatCloseAction() const { return floatClose_; }
    /// Fills the tab menu (a tab's context click, the Menu key on a focused tab bar) for a panel
    /// on every opening, replacing the built-in items: "Maximize" (or "Restore" for the maximised
    /// panel; disabled for a floating one), "Float" (at its stack's rect; disabled when floating or
    /// not floatable), "Dock Back" (disabled unless floating), "Dock To..." (beginDockTo) and
    /// "Close" (disabled when not closable). Null: the built-in items again.
    DockSpace& setTabMenuBuilder(std::function<void(Menu&, DockPanel&)> fn);
    /// The pick mode ("Dock To..." in the tab menu): a sticky dock drag of p (Context::startStickyDrag)
    /// with no pointer held. Moving the mouse into any window of the Context shows that window's
    /// dock targets; the next primary click (or a tap) docks p there. A click on no target, Escape,
    /// Back, gamepad B, a secondary click or the app losing focus ends it changing nothing (it
    /// never floats p). False, starting nothing, while a drag runs, or when p is not registered
    /// here, closed or in no window.
    bool beginDockTo(DockPanel& p);
    /// Whether a dock drag released over no target floats its panels (default true). False: such a
    /// release changes nothing (floatPanel and the tab menu's Float still float).
    DockSpace& setFloatingAllowed(bool on);
    bool floatingAllowed() const { return floatingAllowed_; }

    /// The layout as text (serializeDockLayout's format): the model with its placeholders, the
    /// frames' rects, and each registered panel's saver output as its `state=` (open or closed;
    /// a placeholder's, and a panel's without a saver, as the last restore gave it). An OS float
    /// is written `float x=<x> y=<y> w=<w> h=<h> os desktop=<dx>,<dy>` as its window is now (the
    /// user moves and resizes it through the OS): w, h its Window::size() in layout units (divided
    /// by Context::userScale), desktop its windowOrigin in the desktop space, and x, y that point
    /// in the main window's layout units (the frames' space: through the main window's origin and
    /// windowScale times userScale); when only the main window's origin is unknown, desktop is
    /// written and x, y keep the layout's; without window positions (windowOrigin does not answer
    /// for it) x=0 y=0 and no desktop. Runs the savers (user code).
    std::string saveLayout() const;
    /// Parses text (parseDockLayout) and, when it parses, makes it the layout; when it does not,
    /// returns false with the diagnostics in `errors` and changes nothing. On success: node ids
    /// are carried over from the live layout (a stack takes the id of the live stack holding its
    /// first panel, once; a split that of the live split at the same tree path with the same
    /// orientation, in the main tree or in the live float whose first panel matches), so the
    /// widgets of an unchanged part are reused, its panels keep their content and focus; the
    /// panels the text names go where it says (an id with no registered panel is a placeholder);
    /// registered panels it does not name are closed; floats shown as frames are clamped into the
    /// window as DockFrame keeps its rect, never smaller than its content's minimum; the maximised
    /// panel applies. An os float shows in an OS window where the platform
    /// supportsMultipleWindows() and each of its registered panels is detachable(), else as a
    /// frame at x, y (clamped as above, keeping os and desktop for the next save). Its window is
    /// w x h times userScale, at desktop with PlatformCapabilities::moveWindows (without, the
    /// platform places it), and with PlatformCapabilities::displays it is moved onto a display
    /// when needed: when its top strip (w x kRestoreInset layout units at desktop, in desktop units
    /// through the main window's windowScale times userScale) meets no display, it goes to the
    /// display whose centre is nearest the saved rect's centre, at that display's top-left plus
    /// kRestoreInset (converted the same way; x, y follow when the main window's origin is known),
    /// its size clamped to the display less kRestoreInset on each side; without displays it is
    /// placed as saved. An OS float whose first panel matches a live one keeps that window (not
    /// re-created), which then takes the restored size (Window::setScreenRect, at the restored
    /// desktop point with moveWindows, else where it is; not without window positions) and moves
    /// to the restored desktop point (with moveWindows) when elsewhere; for a restore run during a
    /// reconcile (from a focus handler), at the next update. Closed panels keep their remembered
    /// places (showPanel) while they stay closed. Closing by a restore does not ask canClose. Then
    /// each registered panel's restorer gets its state string from the text (closed panels' too;
    /// none: not called), in registration order, and after the restorers the panels the restore
    /// opened or closed emit `opened` or `closed`. A restore (or a removal of this space) from one
    /// of those handlers ends this one. layoutChanged once, at the next update.
    bool restoreLayout(std::string_view text, std::vector<DockParseError>* errors = nullptr);
    /// Where showPanel puts the panel `id` back when no place is remembered (kept by id). An
    /// explicit placement wins: addPanel records its own only when the id has none yet.
    DockSpace& setDefaultPlacement(std::string_view id, DockPlacement where);

    /// Widget::setTooltip, returning this type for fluent chains.
    DockSpace& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    DockSpace& setTooltip(RichText text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    DockSpace& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    Signal<> layoutChanged;
    Signal<DockPanel*> activePanelChanged;
    DockSpace& onLayoutChanged(std::function<void()> fn) {
        layoutChanged.connect(std::move(fn));
        return *this;
    }
    DockSpace& onActivePanelChanged(std::function<void(DockPanel*)> fn) {
        activePanelChanged.connect(std::move(fn));
        return *this;
    }

    /// Dock drops (DockArea): the area edge's zone and the share a panel docked there takes, a
    /// stack's side zones (a share of its content's width or height) and the share a side split
    /// gives, and the markers' size (touch: kTouchMarkerSize) and gap.
    static constexpr float kEdgeZone = 16, kSideZone = 0.25f, kSplitFraction = 0.5f,
                           kEdgeFraction = 0.25f;
    static constexpr float kMarkerSize = 32, kTouchMarkerSize = 44, kMarkerGap = 8;
    /// How long (seconds) a dock drag rests over one window's dock area before that window is
    /// raised (PlatformBackend::raiseWindow), so a window behind another can be reached.
    static constexpr double kDockRaiseDelay = 0.4;
    /// restoreLayout: an OS float whose top strip (this tall, in layout units) is on no display
    /// goes this far inside the nearest display's top-left, its size kept this far from its edges.
    static constexpr float kRestoreInset = 32;

    std::string_view typeName() const override { return "DockSpace"; }

protected:
    void afterLayout() override;
    void windowChanged(Window* old) override;

private:
    friend class DockPanel;
    friend class DockStack;
    friend class DockArea;
    friend class DockFrame;
    /// @cond WB_INTERNAL
    friend class detail::DockParking;
    /// @endcond

    struct Entry {
        DockPanel* panel = nullptr;
        ScopedConnection gone;
    };
    /// Where a closed panel was: its stack, index and that stack's other panels.
    struct Place {
        DockNodeId stack = 0;
        std::size_t index = 0;
        std::vector<std::string> neighbours;
    };
    struct SplitInfo {
        Splitter* widget = nullptr;
        std::vector<std::size_t> modelChildren;  ///< the built children's indices in the model node
        std::vector<float> reported;             ///< the weights the splitter shows (built children)
        bool ignoreNext = false;                 ///< the sizesChanged of our own setSizes
        ScopedConnection gone;                   ///< the widget's destroyed (a frame's, torn down)
    };
    struct Built;
    /// An OS float's window: its area, the float's root node, its tab menu.
    struct OsFloat {
        Window* window = nullptr;
        DockArea* area = nullptr;
        DockNodeId root = 0;
        Menu* menu = nullptr;
        std::uint64_t serial = 0;  ///< what its window's close handler names it by
        ScopedConnection areaGone, menuGone, menuOpen;
    };

    Widget& parkingWidget();
    void registerPanel(DockPanel& p, DockPlacement where);
    /// Takes p out of the registry (and the model); the widgets follow at afterLayout.
    void unregister(DockPanel& p);
    /// A child left a stack or the parking: unregisters it unless the reconcile moved it.
    void panelDetached(Widget& child);
    void panelInfoChanged(DockPanel& p);
    void stackFocused(DockStack& s);
    void stackUserSwitched(DockStack& s);
    void stackCurrentChanged(DockStack& s);
    void stackReordered(DockStack& s);
    void tabCloseRequested(DockStack& s, std::size_t index);
    void tabDoubleClicked(DockStack& s, std::size_t index);
    void splitSizesChanged(DockNodeId id, Splitter& sp);
    void activatePanel(DockPanel& p);
    /// The stack a Center placement with no target goes to: the active stack, else the first.
    DockNodeId defaultStack() const;
    bool place(DockPanel& p, const DockPlacement& where);
    /// The main-tree stack of the maximised panel (0: none is maximised).
    DockNodeId maximizedStack() const;
    /// After a docking change: when one of `ids` now sits in the main tree outside `maxStack` (the
    /// maximised panel's stack before the change), the maximise ends, so the panels show.
    void unmaximizeFor(const std::vector<std::string>& ids, DockNodeId maxStack);
    /// place() at p's default placement (setDefaultPlacement), else at the default.
    bool placeDefault(DockPanel& p);
    /// restoreLayout: gives the parsed layout's nodes the ids of the live nodes they match (P26).
    void carryIds(DockLayout& parsed) const;
    /// Hands p's pending restored state (pendingState_) to its restorer, once. User code.
    void deliverPending(DockPanel& p);
    /// A model change: rebuild the widgets, then layoutChanged at afterLayout.
    void changed();
    void reconcile();
    Widget* build(const Built& b, Widget& parent, std::size_t index, std::vector<Widget*>& live);
    void placePanels(DockStack& s, const DockNode& node);
    void applyCurrent(DockStack& s, const DockNode& node);
    /// During a reconcile: the snapshot's panel for id while it is still registered here (else
    /// null); outside one: panel(id).
    DockPanel* snapPanel(const std::string& id) const;
    void refreshMinimums();
    void refreshActiveTags();
    /// A dock drag of these panels started from one of this space's stacks.
    void dockDragStarted(std::vector<std::string> ids);
    /// A dock drop (DockArea::drop): moves the panels to the spot. False when the model refuses.
    bool dropPanels(const DockDragData& data, const DockDropSpot& spot);
    /// A dock drag of these panels, started in window `origin`, ended (DragOptions::finished): a
    /// release over no target floats them at the end point mapped into this space's window, at
    /// `size` when given (a whole stack's), else floatRectAt's; a release outside the OS float it
    /// started in, without window positions, continues as the pick mode (startPick; `size` given:
    /// the whole stack).
    void dockDragFinished(const std::vector<std::string>& ids, std::string_view current,
                          const DragResult& r, std::optional<Size> size, std::optional<WindowId> origin);
    /// Floats the panels (in tab order, `current` current) at `rect` (main window layout units):
    /// with `os`, in an OS window at `desktop` (none: the platform places it); else in a frame,
    /// the rect clamped.
    bool floatPanels(const std::vector<std::string>& ids, std::string_view current, Rect rect, bool os = false,
                     std::optional<Vec2> desktop = std::nullopt);
    /// Whether these panels float in an OS window: every registered one detachable, and the
    /// platform has multiple windows.
    bool floatsInOsWindow(const std::vector<std::string>& ids) const;
    bool multipleWindows() const;
    /// The OS float whose window `area` fills, or holding p (null: none).
    OsFloat* osFloatOf(const DockArea& area) const;
    OsFloat* osFloatOfPanel(const DockPanel& p) const;
    /// Creates and raises the window of the float `fl` (null when it cannot be created). No user
    /// code.
    std::unique_ptr<OsFloat> createOsFloat(const DockFloatState& fl);
    /// Forgets o and destroys its window (deferred inside a dispatch scope). No user code.
    void dropOsFloat(OsFloat& o);
    /// Raises o's window (with PlatformCapabilities::raiseWindows; a throw reads as none).
    void raiseOsWindow(const OsFloat& o);
    /// A dock drag of `ids` from the OS float window `from` released over no target: when they are
    /// all of that float's panels and the platform has moveWindows, moves the window to `desktop`
    /// and records it (rect's top-left, desktopPos) instead of floating them again. False: not
    /// done. No user code.
    bool moveWholeFloat(Window& from, const std::vector<std::string>& ids, Rect rect, Vec2 desktop);
    /// Raises w the same way. No user code.
    void raiseWindowOf(Window& w);
    /// Remembers the widget of these panels holding focus in its window, focused again (in its
    /// new window, raised with `raise` when the window changed) by the next reconcile.
    void carryFocusOf(const std::vector<std::string>& ids, bool raise);
    /// The pick mode of these panels (beginDockTo; a float's drag out of it without window
    /// positions): a sticky dock drag from `source` that docks only on a drop.
    bool startPick(std::vector<std::string> ids, bool wholeStack, DockPanel& source);
    /// A dock drag of this space over area `a` (accepted or refused): it raises a's window once it
    /// has rested there kDockRaiseDelay. A leave of the area it was last over (accepted) forgets
    /// it; so does the drag's end. No user code.
    void dockDragOver(const DockArea& a, bool accepted);
    void dockDragLeft(const DockArea& a);
    /// An area, or something around it, turned, or its window was resized: during a drag, or while a
    /// frame is moved, the markers are due anew (dropPlacesMoved_). No user code.
    void noteAreaMoved();
    /// Works the markers and the preview out anew from where the pointer is, when that is due
    /// (dropPlacesMoved_) and the layout is done; else at the next afterLayout. User code (a drag's
    /// targets are asked again).
    void renewDropPlaces();
    void forgetRaise();
    void raiseRested(WindowId id);
    /// Each OS window's title follows its first stack's current panel.
    void refreshOsTitles();
    /// Connects platformChanged_ and windowGoing_ once the space is in a Context. No user code.
    void hookPlatform();
    /// Context::destroyWindow of one of its OS float windows (detail::WindowGoingHook): parks the
    /// window's panels as closed (no canClose; their closed at the next afterLayout) and forgets
    /// the window. Runs the moved panels' blurred and popup handlers (a cross-window moveTo).
    void osWindowGoing(Window& w);
    /// Takes p out of the model into the closed list, recording its place (closePanel's part
    /// after canClose). No user code.
    void parkClosed(const std::string& id);
    /// Whether every registered panel of the tree is detachable (an osWindow float shows in an
    /// OS window only then; else in a frame).
    bool allDetachable(const DockNode& root) const;
    /// Each OS float of l as its live window on pl is: its size (Window::size() / userScale), its
    /// desktop point (windowOrigin) and x, y in the main window's layout units (when the main
    /// window's origin is known). A window whose origin is unknown is written x = y = 0 with no
    /// desktop point when `saving`, else keeps them. True when l changed. No user code.
    bool readOsFloats(DockLayout& l, PlatformBackend& pl, bool saving) const;
    /// restoreLayout: moves each OS float of l whose top strip is on no display onto the nearest
    /// one (kRestoreInset; with PlatformCapabilities::displays), x, y following. No user code.
    void placeRestoredFloats(DockLayout& l) const;
    /// After a restore's reconcile: each OS window in keptOsFloats_ (there before the restore,
    /// kept by it) takes its float's size (Window::setScreenRect) and desktop point (moveWindow,
    /// with moveWindows) where they differ. No user code.
    void fitKeptOsFloats();
    /// The close request of the OS float window `serial` names (floatCloseAction()).
    void closeOsFloat(std::uint64_t serial);
    /// The rect a float of these panels gets when released at `at` (floatRect with its size).
    Rect floatRectAt(const std::vector<std::string>& ids, Vec2 at) const;
    /// The rect of a float of that size released at `at`: its top corner where the tabs start is
    /// kGrabOffset from the pointer, so the pointer is on its first tab.
    Rect floatRect(Size size, Vec2 at) const;
    /// Right to left: p's new frame, which its content makes wider than it was asked for, grows to the
    /// left, so that its tabs stay where they are.
    void growFromRight(const std::string& id);
    /// Float in the tab menu: at its stack's rect, with the size that it last floated at.
    void floatInPlace(std::string id);
    /// The float frame f shows (npos: none).
    std::size_t floatIndexOf(const DockFrame& f) const;
    DockFrame* frameOfPanel(const DockPanel& p) const;
    /// Raises f among the frames (and its float to the front of the layout). No user code.
    void raiseFrame(DockFrame& f);
    /// A frame's rect changed (setFrameRect, a move or resize's end, the window shrinking).
    void frameRectChanged(DockFrame& f);
    /// A frame was dropped on a marker: its float docks at the spot.
    bool dockFrameAt(DockFrame& f, const DockDropSpot& spot);
    /// Records where each panel of the main tree is (dockBack's places).
    void recordDocked();
    /// Frames for the floats (part of the reconcile).
    void buildFrames(const std::function<std::optional<Built>(const DockNode&)>& prune,
                     std::vector<Widget*>& live, std::vector<Widget*>& dead);
    /// The tab menus: one in the window's overlay for its stacks, one in each OS float window's
    /// overlay for that window's stacks; each set on its stacks' bars.
    void refreshTabMenu();
    void fillTabMenu(Menu& m, Widget& target, Vec2 point);

    DockLayout layout_;
    std::vector<std::string> order_;  ///< registration order
    std::map<std::string, Entry, std::less<>> registry_;
    std::map<std::string, Place, std::less<>> places_;  ///< closed panels' places
    std::unordered_map<DockNodeId, DockStack*> stacks_;
    std::unordered_map<DockNodeId, SplitInfo> splits_;
    Widget* parking_ = nullptr;
    DockNodeId activeStack_ = 0;
    std::string activeId_;           ///< the active panel's id when it was last seen
    DockPanel* emittedActive_ = nullptr;  ///< the panel activePanelChanged last reported
    /// During a reconcile: the layout and panels it builds from (a snapshot), see snapPanel.
    const DockLayout* snap_ = nullptr;
    const std::unordered_map<std::string, DockPanel*>* snapPanels_ = nullptr;
    std::vector<Widget*> replaced_;  ///< splitters replaced during a build: removed with the dead
    bool dropPlacesMoved_ = false;   ///< noteAreaMoved(): renewDropPlaces() is due
    bool holdEmit_ = false;          ///< layoutChanged emitted; a handler's change waits an update
    bool reconciling_ = false;
    bool dirty_ = false;          ///< layoutChanged owed
    bool needsReconcile_ = false; ///< widgets owed (a panel left)
    /// The panels of the dock drag one of this space's stacks started (cleared when that drag
    /// ends); one leaving the layout cancels that drag at afterLayout.
    std::vector<std::string> dragging_;
    ScopedConnection dragEnd_;  ///< the drag session's end (detail::DragEndHook) clears dragging_
    std::vector<DockFrame*> frames_;          ///< the floats' frames, in the layout's order
    std::map<std::string, Place, std::less<>> docked_;  ///< panels' last places in the main tree
    std::map<std::string, Size, std::less<>> floatSizes_;  ///< panels' last floating sizes
    bool framesOwed_ = false;  ///< floats exist but frames could not be built (no window)
    bool floatingAllowed_ = true;
    std::map<std::string, DockPlacement, std::less<>> defaults_;  ///< default placements by id
    std::uint64_t restores_ = 0;  ///< restoreLayout calls that changed the layout
    /// Restored states not yet delivered.
    std::map<std::string, std::string, std::less<>> pendingState_;
    Menu* tabMenu_ = nullptr;
    ScopedConnection tabMenuGone_, tabMenuOpen_;
    std::function<void(Menu&, DockPanel&)> tabMenuBuilder_;
    std::vector<std::unique_ptr<OsFloat>> osFloats_;  ///< the OS floats' windows, in the floats' order
    std::uint64_t nextOsSerial_ = 1;
    FloatClose floatClose_ = FloatClose::ClosePanels;
    /// A widget of panels being floated into an OS window that held focus: focused in its new
    /// window after the reconcile that moves it.
    Widget* carryFocus_ = nullptr;
    ScopedConnection carryFocusGone_;
    WindowId carryFrom_{};      ///< the window it held focus in
    bool carryRaise_ = false;   ///< raise its new window (a re-dock)
    /// A dock drag resting over a window (dockDragOver): that window, its raise timer, the area it
    /// was last over (compared, never dereferenced) and whether that area refused it.
    std::optional<WindowId> raiseWin_;
    TimerId raiseTimer_ = TimerId::Invalid;
    const DockArea* raiseArea_ = nullptr;
    bool raiseRefused_ = false;
    /// This space while it lives (cleared by ~DockSpace): what end-of-drag callbacks hold.
    std::shared_ptr<DockSpace*> alive_ = std::make_shared<DockSpace*>(this);
    /// Context::setPlatform (detail::PlatformChangeHook): reconciles at the next afterLayout.
    ScopedConnection platformChanged_;
    /// The OS windows a restore found (fitKeptOsFloats), by id.
    std::vector<WindowId> keptOsFloats_;
    /// Context::destroyWindow (detail::WindowGoingHook): parks an OS float's panels.
    ScopedConnection windowGoing_;
    /// Panels parked by osWindowGoing whose closed is still owed (emitted at afterLayout).
    std::vector<std::string> owedClosed_;
    /// The roots of floats made OS floats by floatPanels since the last reconcile (a fresh
    /// tear-off): a window that fails to be created makes such a float a plain frame. Another
    /// osWindow float (restored, or kept over a platform swap) whose window fails keeps osWindow
    /// and its desktop point and shows as a frame, its root in osFailed_ so it is not retried until
    /// the next restoreLayout or platform change.
    std::vector<DockNodeId> freshOs_;
    std::vector<DockNodeId> osFailed_;
};

/// @}

}  // namespace wb
