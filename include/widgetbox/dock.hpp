#pragma once

#include <cstddef>
#include <functional>
#include <map>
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

class DockSpace;
class DockStack;
class Splitter;

// The format a dock drag carries its panels in (a DockDragData value).
inline constexpr std::string_view kDockPanelFormat = "widgetbox/dock-panels";

// The panels a dock drag carries: the DockSpace they belong to (an identity only, never
// dereferenced: compare it with an area's space()), their ids in tab order, and whether the drag
// is a whole stack's (its empty tab-strip area dragged: every panel of the stack, its current
// kept) rather than one tab's.
struct DockDragData {
    const DockSpace* space = nullptr;
    std::vector<std::string> panels;
    bool wholeStack = false;
};

// Where a dock drag would land (DockArea::dropSpotAt): the layout node `target` and the side (Center:
// into that stack before tab `tabIndex`, counted among the stack's tabs before the move as
// dockPanelsAt counts them; npos: at the end), the share `fraction` the panels take on a side,
// whether it is the area's edge (the whole area's root as target) and whether a marker gave it,
// and the preview rectangle in window units (the target's rect cut to the fraction on that side;
// the stack's content for Center).
struct DockDropSpot {
    DockNodeId target = 0;
    DockSide side = DockSide::Center;
    std::size_t tabIndex = static_cast<std::size_t>(-1);
    float fraction = 0.5f;
    bool areaEdge = false;
    bool marker = false;
    Rect preview;
};

// Where DockSpace::addPanel puts a new panel: beside (or, Center, into the stack of) the panel
// `relativeTo`, the new panel taking `fraction` of the target's room. An empty (or unknown)
// relativeTo means: Center into the active stack, else the first; a side at the main area's edge.
struct DockPlacement {
    std::string relativeTo{};
    DockSide side = DockSide::Center;
    float fraction = 0.25f;
};

// A dockable panel: a vertical box whose children are its content, with a stable id (unique in
// its DockSpace), a title and an optional icon (shown on its tab), and flags. typeName
// "DockPanel", Role::DockPanel, not hit-test visible (a press on its empty area reaches the
// stack below).
//
// Panels are created by DockSpace::addPanel and live under the DockSpace: in a DockStack while
// docked, in the DockSpace's hidden parking child while closed (or hidden by a maximised
// panel). Docking moves them with Widget::moveTo, so their children, state and focus survive.
// Removing a panel (remove()) takes it out of the dock layout; moving it (moveTo) to a parent
// that is not a dock widget unregisters it from its DockSpace.
//
// Its stack's minimum size is its panels' largest layout().minSize plus the tab bar's height,
// taken when the DockSpace rebuilds its widgets: a minSize change applies at the next docking
// change or relayout of the DockSpace (its next afterLayout), not at once.
class DockPanel : public BoxLayout {
public:
    DockPanel(std::string id, std::string title);
    ~DockPanel() override;

    const std::string& id() const { return id_; }
    // A title or icon change updates the panel's tab.
    DockPanel& setTitle(std::string title);
    const std::string& title() const { return title_; }
    DockPanel& setIcon(std::optional<Icon> icon);
    const std::optional<Icon>& icon() const { return icon_; }
    // Whether its tab shows a close button and the user may close it (default true).
    DockPanel& setClosable(bool on);
    bool closable() const { return closable_; }
    // Whether it may be floated (default true).
    DockPanel& setFloatable(bool on);
    bool floatable() const { return floatable_; }
    // Whether it may go to an OS window (default false; acted on by Layer 2c-2).
    DockPanel& setDetachable(bool on);
    bool detachable() const { return detachable_; }
    // Asked before every close (close(), DockSpace::closePanel, the tab's close button, a middle
    // click); false keeps the panel open. Null: always closable.
    DockPanel& setCanClose(std::function<bool()> fn);
    // The host's state for this panel, saved with the layout and restored with it.
    DockPanel& setStateSaver(std::function<std::string()> save, std::function<void(std::string_view)> restore);
    const std::function<std::string()>& stateSaver() const { return save_; }
    const std::function<void(std::string_view)>& stateRestorer() const { return restore_; }

    // The DockSpace it is registered with (null once unregistered).
    DockSpace* dockSpace() const { return space_; }
    // Registered and in a dock tree (not closed).
    bool isOpen() const;
    // In a floating area of the layout.
    bool isFloating() const;
    // Makes it the current tab of its stack and its stack the active one, focuses its first
    // focusable descendant unless focus is already inside it, and raises its frame. Nothing for
    // a closed panel.
    void activate() override;
    // DockSpace::closePanel(*this); false when unregistered.
    bool close();

    // Widget::setTooltip, returning this type (the tab shows it too).
    DockPanel& setTooltip(std::string text);

    // Emitted when the panel is closed and when it is shown again.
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

    // The tab this panel shows (title, icon, closable, tooltip).
    TabInfo tabInfo() const;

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

// A tab stack of DockPanels: a TabView whose pages are the panels. typeName "DockStack",
// Role::DockStack, part "empty" (the "Drop panels here" text of an empty main area). Its bar is
// tagged "active" while it is its DockSpace's active stack (the one holding focus, or the last
// one that did). Built and removed by its DockSpace; hosts never add pages to it directly.
// A double click on a tab toggles maximise; a tab's close request closes that panel. Its bar's
// drag-out is on: a tab dragged off the bar starts a dock drag (kDockPanelFormat, Move only, the
// panel's title and icon on the drag) of its panel, and a press-drag on the empty tab-strip area
// (past kDragThreshold; touch: a long press) drags the whole stack, its order and current kept.
class DockStack : public TabView {
public:
    DockStack();

    // The current page as a panel (null when empty).
    DockPanel* currentPanel() const;
    // The layout node this stack shows.
    DockNodeId node() const { return node_; }
    DockPanel* panelAt(std::size_t index) const;

    // TabView's helpers and setters, returning this type.
    DockStack& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    // The DockSpace's layout follows (layoutChanged at the next update).
    DockStack& setCurrent(std::size_t index);
    DockStack& setPageInfo(std::size_t index, TabInfo info) {
        TabView::setPageInfo(index, std::move(info));
        return *this;
    }
    DockStack& onCurrentChanged(std::function<void(std::optional<std::size_t>)> fn) {
        currentChanged.connect(std::move(fn));
        return *this;
    }

    static constexpr std::string_view kEmptyText = "Drop panels here";

    std::string_view typeName() const override { return "DockStack"; }
    Role role() const override { return Role::DockStack; }

    // TabView's, noting whether a primary press is on the empty tab-strip area.
    bool handleEvent(const Event& e) override;

protected:
    std::span<const std::string_view> styleParts() const override;
    void paintContent(Painter& p) override;
    void childDetached(Widget& child) override;
    void focusWithinChanged(bool inside) override;

private:
    friend class DockSpace;
    // Fills a dock drag of tab `index` (TabBar::dragStarting).
    void tabDragStarting(std::size_t index, DragData& data, DragOptions& options);
    // The whole-stack drag of a press on the empty tab-strip area (the drag source's prepare).
    bool prepareStackDrag(DragData& data, DragOptions& options);
    DockSpace* space_ = nullptr;
    DockNodeId node_ = 0;
    bool stripPress_ = false;  // the last primary press was on the empty tab-strip area
};

// A widget tree of dock stacks and splitters. typeName "DockArea", Role::DockArea. Its child is
// the top node's widget (a DockStack or a Splitter tagged "dock"); a DockSpace also has its
// hidden parking child. The visible children fill its bounds.
//
// Every area is a drop target for dock drags (kDockPanelFormat) of its own DockSpace, as Move.
// Hit order at a drag position (DockSpace's constants): a marker under the pointer; else a
// stack's tab bar tabs the panels in at TabBar::insertionIndexAt (bars win over the edge zone);
// else the area edge (within kEdgeZone of its bounds) docks across the whole area at
// kEdgeFraction; else a stack's content: the
// nearest edge whose distance, as a share of the content's width or height, is below kSideZone
// (ties: Left, Right, Top, Bottom) splits it at kSplitFraction, otherwise Center. The markers
// (kMarkerSize, kTouchMarkerSize for touch, kMarkerGap apart) are five around the hovered stack's
// content centre (Center and the four sides) and four at the area's edge midpoints, inset by the
// gap; a marker or zone whose result the layout refuses is skipped (a refused marker is not
// shown). Refused: the dragged panel's own single-panel stack, Center on the content of its own
// multi-panel stack (its tab bar still reorders), a whole stack onto itself, a drag of another
// DockSpace. A drop overlay in the window's overlay (one per window per drag, from the drag's
// first dock dragOver there to its end, after the floating frames and before every other overlay
// child) shows the preview rectangle and the markers (the one in use "markerHot") while an area
// accepts, and the tab bar under the pointer shows its insert caret; refused, the overlay is
// empty and the drag shows NotAllowed. A drop that would change nothing (a tab on its own slot)
// is taken but changes nothing and emits no layoutChanged.
class DockArea : public Widget {
public:
    // The DockSpace this area belongs to (set by the DockSpace, not an ancestor walk).
    DockSpace* space() const { return space_; }
    bool isFloating() const { return floating_; }
    // Its stacks, in tree order (depth first).
    std::vector<DockStack*> stacks() const;
    // The visible stack whose bounds hold the window point, if any.
    DockStack* stackAt(Vec2 windowPoint) const;
    // The stack showing layout node `id`, if any.
    DockStack* stackOf(DockNodeId id) const;

    // Where a dock drag of `data` at windowPoint would land in this area; nullopt when nothing
    // there accepts it (another DockSpace's drag, a refused target, outside the area). Runs no
    // user code. `type` sizes the markers.
    std::optional<DockDropSpot> dropSpotAt(Vec2 windowPoint, const DockDragData& data,
                                           PointerType type = PointerType::Mouse) const;

    std::string_view typeName() const override { return "DockArea"; }
    Role role() const override { return Role::DockArea; }
    Size measure(Size available) override;
    void arrange(Rect r) override;

protected:
    DropAction dragOver(const DragEvent& e) override;
    void dragLeave() override;
    bool drop(const DragEvent& e, DropAction action) override;
    void windowChanged(Window* old) override;

    DockSpace* space_ = nullptr;
    bool floating_ = false;

private:
    struct DropScan;
    // The spot at p and the markers to show (no user code).
    DropScan scanDrop(Vec2 p, const DockDragData& data, PointerType type) const;
    // The layout node this area shows at its top (the main root, or its float's root).
    DockNodeId rootNode() const;
    // Empties this area's feedback in its window's drop overlay.
    void hideDrop();
    bool handlerTarget_ = false;  // the last over of a non-dock drag went to the DropHandler
};

namespace detail {
class DockParking;
}

// The main dock area: owns the panels and the DockLayout model and rebuilds its widgets from the
// model after every change. typeName "DockSpace".
//
// Every change goes through the model's operations (dock_layout.hpp), then the DockSpace
// reconciles its widgets: a node keeps its widget (DockStack, or Splitter tagged "dock") while
// its id lives, new nodes get new widgets, dead nodes' widgets are removed, and panels are moved
// (Widget::moveTo) into their stack at their tab index, so untouched stacks and splitters keep
// their state and a panel's content is never rebuilt. Ids in the model with no registered panel
// (placeholders) build nothing; addPanel with such an id lands at its place. Floating areas are
// kept in the model; their panels stay parked until floating frames show them.
//
// Splitters: each split's children stretch 0, so a resize scales the panes by their weights;
// the model's weights are applied with setSizes only when they differ from what the splitter last
// reported, the sizesChanged that follows the DockSpace's own setSizes is ignored (clamped sizes
// never overwrite saved weights), and a user drag's or key's sizesChanged writes the normalised
// sizes back as weights (a change below 1e-4 emits nothing). A stack's layout().minSize is its
// panels' largest minSize plus its tab bar's height, set when the widgets are reconciled.
//
// layoutChanged (at most once per update: a change made from its handler is reported at the next
// update) and activePanelChanged fire from afterLayout() after the change. Changes that handlers
// run by a rebuild (focus, blur) make are applied by another rebuild at afterLayout. Closing parks a panel (hidden) and emits its `closed`; showPanel puts it back
// where it was (in its stack at its index; if that stack is gone, into the stack of a former
// neighbour; else at the default placement) and emits `opened`.
class DockSpace : public DockArea {
public:
    DockSpace();
    ~DockSpace() override;

    // Constructs T(id, title, args...) (T derived from DockPanel) and docks it at `where` (an
    // id already in the layout as a placeholder keeps its place instead). Throws
    // std::logic_error for an id already registered.
    template <class T = DockPanel, class... A>
    T& addPanel(std::string id, std::string title, DockPlacement where = {}, A&&... args) {
        static_assert(std::is_base_of_v<DockPanel, T>, "addPanel: T must derive from DockPanel");
        if (panel(id)) throw std::logic_error("wb::DockSpace::addPanel: the id is already registered");
        T& p = parkingWidget().add<T>(std::move(id), std::move(title), std::forward<A>(args)...);
        registerPanel(p, std::move(where));
        return p;
    }
    DockPanel* panel(std::string_view id) const;
    // In registration order.
    std::vector<DockPanel*> panels() const;
    // Docks p beside relativeTo (side) or into its stack (Center, at the end). False, changing
    // nothing, when either is not registered here, relativeTo is closed, or the model refuses.
    bool dockPanel(DockPanel& p, DockPanel& relativeTo, DockSide side, float fraction = 0.5f);
    // Docks p across the main area's edge (Center: into the main root when it is a stack).
    bool dockPanelAtEdge(DockPanel& p, DockSide side, float fraction = 0.25f);
    // Asks the panel's canClose, parks it, records its place and emits its `closed`. False when
    // it is not registered, already closed, or canClose says no.
    bool closePanel(DockPanel& p);
    // A closed panel goes back where it was and emits `opened`; an open one becomes its stack's
    // current tab. False when it is not registered here.
    bool showPanel(DockPanel& p);
    // Drops a placeholder id (one with no registered panel) from the layout. Registered ids are
    // left alone.
    void forgetPanel(std::string_view id);
    // Shows only that panel's stack (null: the whole tree again, with its splitter sizes).
    DockSpace& setMaximized(DockPanel* p);
    DockPanel* maximized() const;
    // The current panel of the active stack (null when none).
    DockPanel* activePanel() const;
    const DockLayout& dockLayout() const { return layout_; }

    DockSpace& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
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

    // Dock drops (DockArea): the area edge's zone and the share a panel docked there takes, a
    // stack's side zones (a share of its content's width or height) and the share a side split
    // gives, and the markers' size (touch: kTouchMarkerSize) and gap.
    static constexpr float kEdgeZone = 16, kSideZone = 0.25f, kSplitFraction = 0.5f, kEdgeFraction = 0.25f;
    static constexpr float kMarkerSize = 32, kTouchMarkerSize = 44, kMarkerGap = 8;

    std::string_view typeName() const override { return "DockSpace"; }

protected:
    void afterLayout() override;

private:
    friend class DockPanel;
    friend class DockStack;
    friend class DockArea;
    friend class detail::DockParking;

    struct Entry {
        DockPanel* panel = nullptr;
        ScopedConnection gone;
    };
    // Where a closed panel was: its stack, index and that stack's other panels.
    struct Place {
        DockNodeId stack = 0;
        std::size_t index = 0;
        std::vector<std::string> neighbours;
    };
    struct SplitInfo {
        Splitter* widget = nullptr;
        std::vector<std::size_t> modelChildren;  // the built children's indices in the model node
        std::vector<float> reported;             // the weights the splitter shows (built children)
        bool ignoreNext = false;                 // the sizesChanged of our own setSizes
    };
    struct Built;

    Widget& parkingWidget();
    void registerPanel(DockPanel& p, DockPlacement where);
    // Takes p out of the registry (and the model); the widgets follow at afterLayout.
    void unregister(DockPanel& p);
    // A child left a stack or the parking: unregisters it unless the reconcile moved it.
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
    // The stack a Center placement with no target goes to: the active stack, else the first.
    DockNodeId defaultStack() const;
    bool place(DockPanel& p, const DockPlacement& where);
    // A model change: rebuild the widgets, then layoutChanged at afterLayout.
    void changed();
    void reconcile();
    Widget* build(const Built& b, Widget& parent, std::size_t index, std::vector<Widget*>& live);
    void placePanels(DockStack& s, const DockNode& node);
    // During a reconcile: the snapshot's panel for id while it is still registered here (else
    // null); outside one: panel(id).
    DockPanel* snapPanel(const std::string& id) const;
    void refreshMinimums();
    void refreshActiveTags();
    // A dock drag of these panels started from one of this space's stacks.
    void dockDragStarted(std::vector<std::string> ids);
    // A dock drop (DockArea::drop): moves the panels to the spot. False when the model refuses.
    bool dropPanels(const DockDragData& data, const DockDropSpot& spot);

    DockLayout layout_;
    std::vector<std::string> order_;  // registration order
    std::map<std::string, Entry, std::less<>> registry_;
    std::map<std::string, Place, std::less<>> places_;  // closed panels' places
    std::unordered_map<DockNodeId, DockStack*> stacks_;
    std::unordered_map<DockNodeId, SplitInfo> splits_;
    Widget* parking_ = nullptr;
    DockNodeId activeStack_ = 0;
    std::string activeId_;           // the active panel's id when it was last seen
    DockPanel* emittedActive_ = nullptr;  // the panel activePanelChanged last reported
    // During a reconcile: the layout and panels it builds from (a snapshot), see snapPanel.
    const DockLayout* snap_ = nullptr;
    const std::unordered_map<std::string, DockPanel*>* snapPanels_ = nullptr;
    std::vector<Widget*> replaced_;  // splitters replaced during a build: removed with the dead
    bool holdEmit_ = false;          // layoutChanged emitted; a handler's change waits an update
    bool reconciling_ = false;
    bool dirty_ = false;          // layoutChanged owed
    bool needsReconcile_ = false; // widgets owed (a panel left)
    // The panels of the dock drag one of this space's stacks started (cleared when that drag
    // ends); one leaving the layout cancels that drag at afterLayout.
    std::vector<std::string> dragging_;
    ScopedConnection dragEnd_;  // the drag session's end (detail::DragEndHook) clears dragging_
};

}  // namespace wb
