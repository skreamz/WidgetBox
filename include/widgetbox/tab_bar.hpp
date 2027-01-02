#pragma once

#include <array>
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

#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup widgets
/// @{

class Menu;
class TabView;

/// One tab of a TabBar: its text, an optional icon (drawn before the text, tinted with the tab's
/// foreground when monochrome), whether it shows a close button, its tooltip, and whether the user can
/// use it (TabBar, "Disabled tabs"). A DockSpace makes the tabs of its panels itself, always enabled.
struct TabInfo {
    std::string text;
    std::optional<Icon> icon{};
    bool closable = false;
    std::string tooltip{};
    bool enabled = true;  ///< false: the user cannot select, close or drag it
};

/// A strip of tabs. typeName "TabBar", Role::TabBar, focusable (one Tab stop; a pointer press
/// does not take focus, so clicking a tab leaves focus in the content), parts "tab", "close",
/// "indicator", "overflow" and "insert".
///
/// Programmatic changes (addTab, insertTab, removeTab, setTab, moveTab, setCurrent) emit nothing;
/// user gestures emit. The first tab added becomes current; removing the current tab makes the
/// next one current (else the previous); a moved tab keeps being current.
///
/// Disabled tabs (TabInfo::enabled, changed with setTab): drawn with WidgetState::Disabled, and told to
/// screen readers. The user cannot select, close or drag one, and it emits nothing; its tooltip shows,
/// and other tabs can be moved past it. Keys and shoulder buttons pass over it, and its overflow menu
/// item is disabled. App code may still select it (setCurrent), and a current tab stays current when it
/// is disabled. The bar itself never picks one: the first enabled tab added to a bar without a current
/// one becomes current, and removing the current tab picks the next enabled one, else the previous
/// enabled one, else none. Enabling a tab picks nothing either: a bar left without a current tab stays so
/// until the user or setCurrent selects one. A context click on a disabled tab opens the bar's context
/// menu, as on any tab. Disabling a tab while it is dragged ends the drag: it returns to its place
/// with no tabMoved, and a drag-out is cancelled.
///
/// Layout: tabs in order from the side where the layout starts (the left, or the right in a
/// right-to-left layout), each at its measured width (padding, icon, text, a close button when
/// closable) clamped to [kMinTabWidth, kMaxTabWidth]. When they do not fit they shrink towards
/// kMinTabWidth (texts elide); when even that does not fit, the strip scrolls (the wheel, a touch
/// swipe; the current tab is kept in view when it changes) and an overflow chevron (part
/// "overflow") at the end opens a Menu listing every tab (no check marks) whose items select.
/// The menu is created in the window's overlay on first open, removed by ~TabBar and moved by
/// windowChanged (Dropdown's pattern).
///
/// Looks: the bar's own style fills its bounds and draws a bottom line (border, borderWidth thick),
/// as TableHeader does. Each tab is styled theme().resolve("TabBar", tag(), state, "tab"), where
/// state is the bar's Disabled bit plus Hovered (the pointer over that tab), Pressed (the tab
/// pressed) and Checked (the current tab); the current tab of a focused bar draws the tab style's
/// focus ring while focus is visible. The close button is resolved the same way with part "close"
/// (Hovered while the pointer is over it). The current tab has a 2-unit bar of the "indicator"
/// part's background at its bottom (tag the bar "active" for TabBar.active::indicator). The
/// insert indicator (setInsertIndicator) is a 2-unit caret of the "insert" part's background.
///
/// Pointer: a press on a tab selects it (mouse and pen on the Down, touch on a tap); a double click
/// emits tabDoubleClicked; a middle click on a closable tab or a click on its close button emits
/// closeRequested (the bar removes nothing). A press on the strip's empty area is not consumed (it
/// bubbles). While movable, a horizontal press-drag past kDragThreshold moves the tab along the
/// bar (the others make room), and the release emits tabMoved(from, to); Escape during it puts the
/// tab back with no tabMoved; held near either end of the strip (within
/// ScrollArea::kAutoScrollMargin, or past it), the drag scrolls an overflowing strip (a 1/60 s
/// timer, at most ScrollArea::kAutoScrollMaxSpeed) and the tab stays under the pointer. With
/// drag-out enabled, a press that moves more than kDragOutDistance across the bar (vertically
/// from the press, with the pointer off the bar) or past either end of the bar emits
/// dragStarting(index, data, options) once per press (options prefilled with the tab's text and
/// icon); when data then holds a format the bar starts a drag of it (the reorder ends, the tab
/// returns to its place). Touch: a long press (kLongPressSeconds within kLongPressSlop, judged at
/// the first Move past the slop) starts that drag-out at once (or a reorder when drag-out is off
/// or declined); a quicker swipe scrolls the strip and selects nothing; a tap selects.
///
/// Keys while focused: Left/Right (wrapping; they go the way they point, so Left selects the next
/// tab in a right-to-left layout) and, on a bar outside a TabView, LeftShoulder/RightShoulder, Home
/// and End select; Delete or Primary+W (Cmd+W with Context::appleModifiers()) emits closeRequested
/// for a closable current tab; the Menu key opens the bar's context menu (Widget::setContextMenu)
/// at the current tab (showContextMenuAt).
///
/// Tooltips: the bar answers tooltipAt per tab, so the tooltip follows the hovered tab's
/// TabInfo::tooltip (below that tab, centred) as the pointer moves along the bar, with no hover
/// change; over a tab without one, or off the tabs, the bar's own tooltip() (setTooltip) applies.
class TabBar : public Widget {
public:
    static constexpr float kMinTabWidth = 64, kMaxTabWidth = 240, kDragOutDistance = 12;

    TabBar();
    ~TabBar() override;

    /// Returns the new tab's index.
    std::size_t addTab(TabInfo info);
    /// At min(index, count()).
    void insertTab(std::size_t index, TabInfo info);
    /// An out-of-range index is ignored.
    void removeTab(std::size_t index);
    /// Replaces the TabInfo of tab `index`; an out-of-range index is ignored. The current tab stays
    /// current. Disabling the tab of a running drag-out cancels that drag (its handlers run).
    void setTab(std::size_t index, TabInfo info);
    /// index must be < count().
    const TabInfo& tab(std::size_t index) const;
    std::size_t count() const { return tabs_.size(); }
    /// An out-of-range index is ignored. Keeps the tab in view.
    TabBar& setCurrent(std::size_t index);
    std::optional<std::size_t> current() const { return current_; }
    /// Moves a tab to index `to` (clamped); the current tab follows. Emits nothing.
    void moveTab(std::size_t from, std::size_t to);
    /// Whether a tab can be dragged along the bar to reorder it (default true). Turning it off
    /// cancels a reorder in progress.
    ///@{
    TabBar& setMovable(bool on);
    bool movable() const { return movable_; }
    ///@}
    /// Whether dragging a tab off the bar offers a drag-out (dragStarting; default false).
    ///@{
    TabBar& setDragOutEnabled(bool on);
    bool dragOutEnabled() const { return dragOut_; }
    ///@}
    /// Draws the "insert" caret before tab `index` (count(): after the last; nullopt: none).
    TabBar& setInsertIndicator(std::optional<std::size_t> index);
    std::optional<std::size_t> insertIndicator() const { return insert_; }

    /// Tab `index` in window units, after the strip's scroll (empty when out of range).
    Rect tabRect(std::size_t index) const;
    /// The tab under a window point inside the strip, if any.
    std::optional<std::size_t> tabAt(Vec2 point) const;
    /// Where a tab dropped at `point` would go: the number of tabs whose midpoint lies before
    /// it (left of it, or right of it in a right-to-left layout).
    std::size_t insertionIndexAt(Vec2 point) const;
    /// The part of the bar the tabs show in (the bounds less the overflow chevron).
    Rect stripRect() const;
    /// The strip's horizontal scroll from its start (0 while the tabs fit).
    float scrollOffset() const { return scroll_; }
    /// Whether the overflow chevron shows, as of the last layout.
    bool overflowing() const { return overflowing_; }
    /// The overflow menu (null until first opened).
    Menu* overflowMenu() const { return menu_; }

    /// Widget::setTooltip, returning this type for fluent chains.
    TabBar& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    TabBar& setTooltip(RichText text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    TabBar& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    /// The hovered tab's TabInfo::tooltip, anchored at tabRect() (nullopt off the tabs and for a
    /// tab without one).
    std::optional<TooltipSpot> tooltipAt(Vec2 point) const override;

    /// The user selected a tab (pointer, keys, the overflow menu).
    Signal<std::optional<std::size_t>> currentChanged;
    /// A user reorder: the tab now at `to` was at `from`.
    Signal<std::size_t, std::size_t> tabMoved;
    Signal<std::size_t> closeRequested, tabDoubleClicked;
    /// A drag-out gesture on tab `index`: fill data (and options) to start a drag.
    Signal<std::size_t, DragData&, DragOptions&> dragStarting;

    TabBar& onCurrentChanged(std::function<void(std::optional<std::size_t>)> fn) {
        currentChanged.connect(std::move(fn));
        return *this;
    }
    TabBar& onTabMoved(std::function<void(std::size_t, std::size_t)> fn) {
        tabMoved.connect(std::move(fn));
        return *this;
    }
    TabBar& onCloseRequested(std::function<void(std::size_t)> fn) {
        closeRequested.connect(std::move(fn));
        return *this;
    }
    TabBar& onTabDoubleClicked(std::function<void(std::size_t)> fn) {
        tabDoubleClicked.connect(std::move(fn));
        return *this;
    }
    TabBar& onDragStarting(std::function<void(std::size_t, DragData&, DragOptions&)> fn) {
        dragStarting.connect(std::move(fn));
        return *this;
    }

    std::string_view typeName() const override { return "TabBar"; }
    Role role() const override { return Role::TabBar; }
    bool focusable() const override { return true; }
    Size measure(Size available) override;
    void arrange(Rect r) override;
    void paint(Painter& p) override;
    bool handleEvent(const Event& e) override;

protected:
    /// Accessibility: a TabList named by its label, else "Tabs" (it is focusable). One part per
    /// tab, a Tab named by its text (description its tooltip), rowIndex its index, selectable,
    /// selected while current. Activate on a tab selects it as a click does (currentChanged when it
    /// changed); a disabled tab offers none.
    void describeAccessibility(AccessInfo& out) const override;
    int accessibilityPartCount() const override;
    void describeAccessibilityPart(int index, AccessInfo& out) const override;
    Rect accessibilityPartRect(int index) const override;
    /// Not on the tab's close button.
    bool accessibilityPartTakesPress(int index, Vec2 p, PointerType type) const override;
    bool performAccessibilityPartAction(int index, AccessAction action, const AccessArgs& args) override;
    /// @cond WB_INTERNAL
    std::uint64_t accessibilityPartsChange() const override { return tabsChange_; }
    std::shared_ptr<detail::AccessPartTarget> accessibilityPartTarget(int index) override;
    int accessibilityPartOfTarget(const detail::AccessPartTarget& target) const override;
    /// @endcond
    std::span<const std::string_view> styleParts() const override;
    bool focusOnPress() const override { return false; }
    bool cancelPointerGesture() override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    void hoverWithinChanged(bool inside) override;
    void windowChanged(Window* old) override;
    /// Moves an open overflow menu to its button after the layout's direction changed, or after the
    /// button moved in a right-to-left layout.
    void afterLayout() override;

private:
    /// @cond WB_INTERNAL
    friend class detail::GestureArena;  // touchDragPending (the window's touch hold, Layer 4b D2)
    /// @endcond
    friend class TabView;  // stepTab
    /// Whether a touch press of this pointer on a tab may still become a long-press drag (a
    /// reorder or a drag out): not yet past the slop. No side effect.
    bool touchDragPending(PointerType type, std::uint64_t id) const;
    /// Forgets that pending press (a handler hold took the finger). No user code.
    void dropTouchDrag(PointerType type, std::uint64_t id);
    struct Tab {
        TabInfo info;
        std::uint64_t id = 0;  ///< stable identity (overflow menu items)
    };
    struct Press {
        std::uint64_t tab = 0;  ///< the pressed tab's id
        PointerType type = PointerType::Mouse;
        std::uint64_t id = 0;
        int button = 0;
        int clicks = 0;
        Vec2 start;
        double time = 0;
        bool onClose = false;      ///< pressed on the tab's close button
        bool dragging = false;     ///< a reorder runs
        bool swiped = false;       ///< a touch swipe scrolling the strip
        bool decided = false;      ///< touch: past the slop (long press, swipe) already judged
        bool outAsked = false;     ///< dragStarting already emitted for this press
        float scroll0 = 0;         ///< the strip's scroll at the press (or the swipe's start)
        float dx = 0;              ///< the reorder's travel towards the strip's end (the pointer's
                                   /// plus the scroll since the press)
        float grabX = 0;           ///< the pointer x that is no travel: the press's, until the
                                   /// strip's start moves
        float fromStart = 0;       ///< how far from the tab's start it was pressed
        std::size_t slot = 0;      ///< where the dragged tab would land
        float lastX = 0;           ///< the pointer's last x
    };

    std::size_t indexOfId(std::uint64_t id) const;
    /// Whether that tab is there and enabled.
    bool tabEnabled(std::uint64_t id) const;
    /// The next enabled tab after the current one (`on` false: before it), round the end; itself when
    /// it is the only one, none when all are disabled. With none current: the first enabled one.
    std::optional<std::size_t> stepTab(bool on) const;
    /// A tab part's style ("tab" 0, "close" 1) for a state, cached per theme and generation.
    const Style& tabPartStyle(std::size_t part, WidgetStates state) const;
    /// A tab's measured width, clamped to [kMinTabWidth, kMaxTabWidth].
    float naturalWidth(const Tab& t) const;
    float tabHeight() const;
    /// Measures the tabs and places them in bounds() (runs no user code).
    void layoutTabs();
    /// Recomputes xs_ from ws_ and the reorder's slot.
    void placeTabs();
    /// Scrolls so that tab `index` shows (no user code).
    void revealTab(std::size_t index);
    void clampScroll();
    float contentWidth() const;
    /// Where tab `index` starts, from the strip's start, while no tab is dragged.
    float restX(std::size_t index) const;
    /// Whether the last layout (the coming one before the first) starts at the right.
    bool fromRight() const;
    /// A box of the bar, worked out left to right in bounds(), where it is on the screen.
    Rect placed(Rect r) const;
    /// A movement to the right, as one towards the strip's end.
    float towardsEnd(float dx) const;
    /// tabRect (for a valid index) and stripRect before placed().
    Rect tabPlace(std::size_t index) const;
    Rect stripPlace() const;
    /// The close button in a tab's box on the screen.
    Rect closeIn(Rect tab, const Insets& padding) const;
    /// After a layout that starts at another side or at another x: hover, press, swipe and reorder.
    void followStart();
    Rect overflowRect() const;
    /// The window point that the overflow menu opens at.
    Vec2 overflowMenuPoint() const;
    Rect closeRect(std::size_t index) const;
    /// The landing index of the dragged tab for its current travel.
    std::size_t slotFor(std::size_t from, float dx) const;
    void setHover(std::optional<std::size_t> tab, bool close, bool overflow);
    /// Ends a reorder or press without signals.
    void cancelPress();
    /// Ends a running reorder (the tab back in place); a plain press stays.
    void cancelReorder();
    /// Whether this bar left `win` or awaits removal (after user code).
    bool gone(const Window* win) const;
    /// Selects `index` as a user gesture: currentChanged when it changed (user code). With
    /// `byKey` (a key or gamepad move), a change first emits UiFeedback::FocusMove.
    void userSelect(std::size_t index, bool byKey = false);
    void openOverflowMenu();
    /// A reorder's travel (the pointer's plus the strip's scroll since the press) and slot.
    void updateReorder();
    void armAutoScroll();
    void stopAutoScroll();
    void autoScrollStep();
    void fillOverflowMenu();
    bool handleKey(const KeyEvent& k);
    bool handlePointer(const PointerEvent& p);
    /// dragStarting, then startDrag when the data holds a format. True when a drag started or the
    /// bar went away.
    bool tryDragOut(const PointerEvent& p);

    std::vector<Tab> tabs_;
    std::vector<float> ws_, xs_;  ///< per tab: width and offset from the strip's start (before scroll)
    std::optional<std::size_t> current_;
    std::optional<std::size_t> insert_;
    std::optional<Press> press_;
    std::uint64_t outTab_ = 0;  ///< the tab of a running drag-out (0: none)
    std::uint64_t nextId_ = 1;
    std::uint64_t tabsChange_ = 1;  ///< bumped when an index may name another tab
    float scroll_ = 0;
    float laidOutWidth_ = -1;
    std::optional<bool> fromRight_;  ///< the last layout started at the right (none yet: empty)
    bool overflowing_ = false;
    bool revealPending_ = false;  ///< keep the current tab in view at the next layout
    bool movable_ = true;
    bool dragOut_ = false;
    std::optional<std::size_t> hoverTab_;
    bool hoverClose_ = false, hoverOverflow_ = false;
    Menu* menu_ = nullptr;
    ScopedConnection menuGone_, menuFill_;
    Vec2 menuAt_;  ///< the window point the menu was last opened at
    Context* timerCtx_ = nullptr;
    TimerId timer_{};
    double lastStep_ = 0;
    std::shared_ptr<int> life_ = std::make_shared<int>(0);  ///< the menu's actions check it
    struct StyleCache {
        const Theme* theme = nullptr;
        std::uint64_t generation = 0;
        std::uint64_t skins = 0;  ///< codeSkinVersion()
        std::string tag;
        std::array<std::array<std::optional<Style>, 32>, 2> styles;
    };
    mutable StyleCache cache_;
};

/// Pages under a TabBar. typeName "TabView", Role::TabView.
///
/// The bar is child 0, the pages follow in tab order; only the current page is visible (the
/// others are hidden with setVisible). Children added other than through addPage or adoptPage are
/// neither pages nor laid out. The view measures as the bar above the largest page and lays the
/// current page out below the bar.
///
/// Programmatic changes emit nothing. currentChanged fires for the bar's user gestures, for
/// Ctrl+Tab, Ctrl+Shift+Tab, Ctrl+PageDown and Ctrl+PageUp bubbled from inside (physical Ctrl on
/// every platform, Apple included: they cycle the pages, wrapping, and move focus into the new
/// page through Widget::enterFocus, else to the bar), and for LeftShoulder and RightShoulder
/// bubbled from inside (the same, see setShoulderSwitching; the bar passes them up to the view), and when the current page leaves (moveTo elsewhere or removal): its tab
/// goes, the next tab (else the previous) becomes current, and currentChanged follows from
/// afterLayout(); a page moved out is made visible again. A user reorder on the bar reorders the
/// pages.
///
/// Disabled tabs (setPageInfo with TabInfo::enabled false, see TabBar): these keys and buttons pass over
/// them. Without an enabled tab to go to, a view whose current page leaves shows no page (current() is
/// nullopt); so does one whose pages were all added disabled. It stays so when a page is enabled again:
/// call setCurrent then.
///
/// Focus: when the current page changes while focus is inside the outgoing page, focus moves
/// before that page hides: to the bar after a bar gesture (a click, its keys, its overflow menu),
/// otherwise (Ctrl+Tab, setCurrent) into the new page's first focusable widget, else to the bar.
///
/// The view owns its bar's tabs: change pages through addPage, adoptPage, movePage, setPageInfo,
/// setCurrent and Widget::remove or moveTo of a page, never by adding, removing or moving the
/// bar's tabs directly (bar().moveTab, addTab, removeTab), which would put the tabs and the pages
/// out of step. Removing or moving the bar itself leaves the view without tabs: bar() then returns
/// a hidden, empty TabBar outside the tree (it shows nothing and gets no events), current() is
/// nullopt, the page calls change no tabs, and the old bar's gestures no longer reach the view.
/// A page that becomes current plays its (and its visible descendants') on-appear animation (a
/// page switch is a real appearance); the page it replaces is hidden without an exit.
class TabView : public Widget {
public:
    TabView();

    /// A new page of type T, appended with its tab.
    template <class T, class... A>
    T& addPage(TabInfo info, A&&... args) {
        T& page = insert<T>(1 + pages_.size(), std::forward<A>(args)...);
        pageAdded(page, pages_.size(), std::move(info));
        return page;
    }
    /// Moves an existing widget in as a page at min(index, pageCount()) (Widget::moveTo, so it
    /// keeps its address, children and state). False, changing nothing, when moveTo refuses, when
    /// `page` is the bar or already a page of this view; moveTo's exceptions propagate.
    bool adoptPage(Widget& page, TabInfo info, std::size_t index = npos);
    Widget* page(std::size_t index) const {
        return index < pages_.size() ? pages_[index] : nullptr;
    }
    std::size_t pageCount() const { return pages_.size(); }
    /// npos when `w` is not a page of this view.
    std::size_t indexOfPage(const Widget& w) const;
    /// The page shown and its tab; an out-of-range index is ignored.
    ///@{
    TabView& setCurrent(std::size_t index);
    std::optional<std::size_t> current() const;
    Widget* currentPage() const;
    ///@}
    /// Replaces the TabInfo of page `index`'s tab; an out-of-range index is ignored.
    TabView& setPageInfo(std::size_t index, TabInfo info);
    /// Moves page `from` (and its tab) to index `to` (clamped); the current page stays current.
    /// Emits nothing (TabBar::moveTab's counterpart).
    void movePage(std::size_t from, std::size_t to);
    /// Whether LeftShoulder and RightShoulder bubbled from inside (the bar included) select the
    /// previous or next page, wrapping (default true). They go the way they point along the tabs: in a
    /// right-to-left layout LeftShoulder selects the next page. Off, they bubble on. A nested TabView's
    /// innermost view takes them.
    TabView& setShoulderSwitching(bool on) {
        shoulders_ = on;
        return *this;
    }
    bool shoulderSwitching() const { return shoulders_; }
    /// The bar (see above for a view whose bar was removed or moved).
    ///@{
    TabBar& bar() { return bar_ ? *bar_ : spareBar(); }
    const TabBar& bar() const { return bar_ ? *bar_ : spareBar(); }
    ///@}

    /// Widget::setTooltip, returning this type for fluent chains.
    TabView& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    TabView& setTooltip(RichText text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    TabView& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    Signal<std::optional<std::size_t>> currentChanged;
    TabView& onCurrentChanged(std::function<void(std::optional<std::size_t>)> fn) {
        currentChanged.connect(std::move(fn));
        return *this;
    }

    std::string_view typeName() const override { return "TabView"; }
    Role role() const override { return Role::TabView; }
    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;

protected:
    /// Accessibility: named by the current tab's text (unless it has a label).
    void describeAccessibility(AccessInfo& out) const override;
    void childDetached(Widget& child) override;
    void afterLayout() override;
    /// adoptPage, making the page current before the others hide, so focus inside it stays
    /// (DockStack).
    bool adoptPageImpl(Widget& page, TabInfo info, std::size_t index, bool makeCurrent);

private:
    void pageAdded(Widget& page, std::size_t index, TabInfo info, bool makeCurrent = false);
    /// Shows the current page and hides the others (may run user code: focus handlers). Focus inside
    /// an outgoing page moves first: to the bar when focusBar, else into the current page's first
    /// focusable widget, else to the bar.
    void syncPages(bool focusBar);
    /// Reorders pages_ and the children (not the bar).
    void reorderPage(std::size_t from, std::size_t to);
    /// A user switch to page `index`: shows it, emits currentChanged. fromBar: a bar gesture.
    void userSwitch(std::size_t index, bool fromBar);
    /// A user switch to the next enabled page (`on` false: the previous), round the end.
    void step(bool on);

    /// The hidden, empty bar bar() returns once bar_ is gone (created then).
    TabBar& spareBar() const;

    TabBar* bar_ = nullptr;
    ScopedConnection barSwitched_, barMoved_;  ///< the bar's slots, dropped when it leaves
    mutable std::unique_ptr<TabBar> spare_;
    std::vector<Widget*> pages_;
    bool emitPending_ = false;
    bool shoulders_ = true;
};

/// @}

}  // namespace wb
