#pragma once
// Touch selection (internal, not installed): the controller that owns one text widget's
// selection handles and edit bar, the host interface the text widgets implement, and the two
// overlay widgets (declared here for white-box tests).
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "widgetbox/context.hpp"
#include "widgetbox/gesture_settings.hpp"
#include "widgetbox/popup.hpp"
#include "press_hook.hpp"
#include "scroll_motion_hook.hpp"
#include "widgetbox/signal.hpp"

namespace wb::detail {

using wb::EditAction;  // the edit bar runs Cut, Copy, Paste and SelectAll

// The context menu a text widget's edit bar reaches through More, resolved as the touch hold
// resolves it (D2: contextMenuFor from `target` up, within the modal region).
struct ContextMenuHook {
    // Whether a context menu would open for target at windowPoint. Runs no user code.
    static bool applies(Widget& target, Vec2 windowPoint);
    // Opens it with its top-left at windowPoint, as a context click does (user code runs).
    // Returns whether one opened.
    static bool open(Widget& target, Vec2 windowPoint);
};

// What the controller asks of its text widget. Rects and points are in window layout units.
struct TouchSelectionHost {
    virtual ~TouchSelectionHost() = default;
    virtual Widget& hostWidget() = 0;
    // The primary selection's caret (caretEnd) or anchor end: its caret line, window layout
    // units. With no selection both are the caret.
    virtual Rect endRect(bool caretEnd) const = 0;
    virtual Rect visibleTextBox() const = 0;  // window layout units
    // What the selection covers on its one row, where its two ends do not say it: text in both
    // directions. nullopt: between the ends.
    virtual std::optional<Rect> selectionBounds() const { return std::nullopt; }
    virtual bool hasSelection() const = 0;
    virtual bool selectionIsAll() const = 0;
    virtual bool editable() const = 0;
    virtual bool password() const = 0;
    // Moves one end to the stop nearest `windowPoint`, never crossing the other end (one stop
    // apart at least); caretOnly: there is no selection, move the caret. Returns whether that end
    // (the caret) moved to another caret stop: the controller ticks a Selection haptic for each.
    virtual bool dragEndTo(bool caretEnd, Vec2 windowPoint, bool caretOnly) = 0;
    // Scrolls toward windowPoint when it is near or past the text box's edge.
    virtual void autoScrollToward(Vec2 windowPoint) = 0;
    virtual bool canRun(EditAction) const { return true; }  // the widget's canPerformEditAction
    virtual void runAction(EditAction a) = 0;  // its performEditAction, as input: signals follow
    virtual bool openMoreMenu(Vec2 windowPoint) = 0;  // false: no context menu applies
    virtual bool moreApplies() = 0;
    // A handle drag ended: by its Up or Cancel, by the handle losing its finger (hidden, a modal,
    // a window move; told after the next layout), or by hideAll() or the controller's destruction
    // while it was held. Once per drag. Stop any auto-scroll the drag started.
    virtual void handleDragEnded() = 0;
};

class TouchSelection;

// One selection end's handle (or the caret handle): a knob drawn in the "SelectionHandle"
// style's background (radius = the knob radius). Its bounds, the hit area, are the square of
// half-side TouchSelection::kHandleHitRadius (or the radius, when larger) around the knob's
// centre, not a circle; the Lollipop stem is painted (inkBounds) but never hit. A
// non-dismissible popup that never takes focus. Dragged by one touch finger at a time; a mouse
// or pen press on it hides the whole touch selection. Hidden from screen readers
// (setAccessibilityHidden): a reader selects through SetSelection.
class SelectionHandle final : public Popup {
public:
    enum class Kind : std::uint8_t { Start, End, Caret };
    SelectionHandle(TouchSelection& owner, bool caretEnd);

    std::string_view typeName() const override { return "SelectionHandle"; }
    bool caretEnd() const { return caretEnd_; }
    Kind kind() const { return kind_; }
    // The drawn knob, window layout units (valid once placed).
    Rect knobRect() const;
    // Whether a pointer is dragging this handle.
    bool dragging() const { return dragging_; }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    void paint(Painter& p) override;
    Rect inkBounds() const override;

private:
    friend class TouchSelection;
    bool handleEvent(const Event& e) override;
    bool focusOnPress() const override { return false; }
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    void afterLayout() override;  // a drop's owed end (dropOwed_)
    // The controller's placement: the hit box's size, the knob's centre and the stem (Lollipop)
    // relative to the bounds' top-left.
    void setShape(Kind k, SelectionHandles look, Size size, Vec2 centre, Rect stem);

    TouchSelection* owner_;
    bool caretEnd_;
    Kind kind_ = Kind::End;
    SelectionHandles look_ = SelectionHandles::Teardrop;
    Size size_{};
    Vec2 centre_{};
    Rect stem_{};
    // The drag: the finger, its offset from the end's point at the Down, where it went down,
    // and whether it has moved past the touch slop.
    bool dragging_ = false;
    bool moved_ = false;
    bool dropOwed_ = false;  // the finger was dropped: the drag's end is told after layout
    PointerType dragType_ = PointerType::Touch;
    std::uint64_t dragId_ = 0;
    Vec2 grab_{};
    Vec2 downPos_{};
};

// The edit bar: a row of actions (Cut, Copy, Paste, Select All, More: those that apply), each a
// "item" part, divided by "separator" parts. A non-dismissible popup that never takes focus: a
// tap on an item runs it with focus left on the text widget. A mouse or pen press on it hides
// the whole touch selection. Hidden from screen readers (setAccessibilityHidden), as the handles.
class EditBar final : public Popup {
public:
    enum class Item : std::uint8_t { Cut, Copy, Paste, SelectAll, More };
    static constexpr std::size_t kMaxItems = 5;
    explicit EditBar(TouchSelection& owner);

    std::string_view typeName() const override { return "EditBar"; }
    // The labels as they show now (Context::strings), good until the strings change.
    std::span<const std::string_view> itemLabels() const;
    std::span<const Item> items() const { return {items_.data(), count_}; }
    // Item i's box, window layout units (valid once placed).
    Rect itemRect(std::size_t i) const { return i < count_ ? rects_[i] : Rect{}; }

    Size measure(Size available) override;
    void arrange(Rect r) override;

protected:
    std::span<const std::string_view> styleParts() const override;
    void paintContent(Painter& p) override;

private:
    friend class TouchSelection;
    bool handleEvent(const Event& e) override;
    bool focusOnPress() const override { return false; }
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    bool removalPending(const Widget& w) const { return removalPendingFor(w); }
    // Replaces the items (no-op when unchanged).
    void setItems(std::span<const Item> items);
    std::size_t itemAt(Vec2 p) const;
    std::string_view itemLabel(std::size_t i) const;  // read at each use: the table goes with setStrings

    TouchSelection* owner_;
    std::array<Item, kMaxItems> items_{};
    mutable std::array<std::string_view, kMaxItems> labels_{};  // itemLabels()'s answer
    std::array<Rect, kMaxItems> rects_{};
    std::size_t count_ = 0;
    static constexpr std::size_t npos = kMaxItems;
    std::size_t hot_ = npos;      // under a hovering mouse or pen
    std::size_t pressed_ = npos;  // pressed, while the press is over it
    std::size_t pressItem_ = npos;  // where the press went down
    bool pressing_ = false;
    std::uint64_t pressId_ = 0;
    PointerType pressType_ = PointerType::Touch;
};

// The touch selection of one text widget: two end handles (or a caret handle) and the edit bar,
// all overlay widgets of the host's window created at the first show and kept (shown and hidden,
// never recreated). Placed from the host's afterLayout (relayout()). A press observer of the
// host's Context from the first show: a mouse or pen Down anywhere in the host's window, or a
// touch Down outside the host and the overlay widgets, hides everything (hideAll). A scroll-motion
// observer too (D3): the bar hides while a ScrollArea holding the host (the host itself included)
// pans or flings, and shows again when it comes to rest. A touch Down outside the host but inside
// such a ScrollArea hides everything as any outside Down does, but when that finger's pan then
// scrolls the area, what was shown comes back (the bar once the area rests); a tap stays hidden.
// The handles and the bar follow such an area's scroll (placed again after its layout pass).
class TouchSelection final : private PressObserver, private ScrollMotionObserver {
public:
    explicit TouchSelection(TouchSelectionHost& host);
    ~TouchSelection();  // removes its overlay widgets (deferred while dispatching)
    TouchSelection(const TouchSelection&) = delete;
    TouchSelection& operator=(const TouchSelection&) = delete;

    void showSelection();    // handles + bar (bar omitted while dragging)
    void showCaretHandle();  // Teardrop only; arms the kCaretHandleSeconds timer
    void showBarOnly();      // the whitespace/empty case: Paste/Select All, no handles
    void hideAll();          // no signal
    void hideBar();
    void setDragging(bool on);  // hides the bar while true, shows it after when a selection is shown
    void relayout();            // from the host's afterLayout: re-place or hide (out of the text box)
    void windowChanged();       // the host moved to another window: recreate the overlay widgets there
    // barShown(): the bar's popup is open now. handlesShown() and caretHandleShown() report the
    // mode asked for (showSelection, showCaretHandle until its timer), even while a handle is
    // hidden because its end is outside the text box.
    bool barShown() const;
    // Whether anything is asked for (a show not yet hidden), the bar-only mode included.
    bool active() const { return mode_ != Mode::Off; }
    bool handlesShown() const;
    bool caretHandleShown() const;
    static constexpr float kHandleHitRadius = 22, kBarGap = 8;
    static constexpr double kCaretHandleSeconds = 4.0;

    // White-box access (tests): null until the first show.
    SelectionHandle* handle(bool caretEnd) const { return handles_[caretEnd ? 1 : 0]; }
    EditBar* bar() const { return bar_; }

private:
    friend class SelectionHandle;
    friend class EditBar;
    enum class Mode : std::uint8_t { Off, Selection, Caret, BarOnly };

    // Builds the overlay widgets in the host's window when they are missing. False when the host
    // is in no window.
    bool ensureWidgets();
    void forget(int slot);  // a widget was destroyed: drop it
    void place();
    void placeHandle(SelectionHandle& h, SelectionHandle::Kind k, Rect end, bool show);
    void placeBar();
    void openOrMove(Popup& p, Rect r);
    void fillBar();
    bool dragging() const { return hostDragging_ || handleDrags_ > 0; }
    float knobRadius() const;
    bool inTextBox(Rect end) const;
    void armCaretTimer();
    void cancelCaretTimer();

    // From the widgets.
    void handlePressed(SelectionHandle& h);
    void handleDragged(SelectionHandle& h, Vec2 windowPoint);
    void handleReleased(SelectionHandle& h, bool tap);
    // A held handle lost its finger (hidden): no user code; the rest waits for dropFinished.
    void handleDropped(SelectionHandle& h);
    void dropFinished(SelectionHandle& h);  // from the handle's afterLayout
    // Ends h's drag at once (hideAll, a forced close, destruction): the host is told.
    void cancelDrag(SelectionHandle& h);
    // The release tail shared by an Up and a drop: the host is told, the caret timer re-armed.
    void dragEnded(SelectionHandle& h, bool tap);
    void mousePressed();  // a mouse or pen Down on a handle or the bar
    bool wantsPresses() const override;
    void pointerPressed(Window& window, const PointerEvent& e, Widget* target) override;
    bool owns(const Widget* w) const;  // w is one of the overlay widgets or inside one
    void scrollMotionChanged(ScrollArea& area, bool moving) override;
    // An enclosing ScrollArea scrolled: re-placed (the host's own scroll re-places from its
    // afterLayout).
    void scrollMoved(ScrollArea& area) override;
    // Whether a ScrollArea holding the host (or the host itself) pans or flings now.
    bool scrollMoving() const;
    // Whether `area` is the host or one of its ancestors.
    bool holdsHost(const Widget& area) const;
    void barItemTapped(EditBar::Item item);

    TouchSelectionHost& host_;
    std::array<SelectionHandle*, 2> handles_{};  // [0] the anchor end, [1] the caret end (and caret handle)
    EditBar* bar_ = nullptr;
    std::array<ScopedConnection, 3> gone_;
    Mode mode_ = Mode::Off;
    bool barWanted_ = false;
    bool caretHandleOn_ = false;
    bool barBeforeGrab_ = false;
    bool hostDragging_ = false;
    int handleDrags_ = 0;
    Context* timerCtx_ = nullptr;
    TimerId caretTimer_ = TimerId::Invalid;
    Context* pressCtx_ = nullptr;  // registered as a press and scroll-motion observer there
    // What an outside touch Down in a ScrollArea holding the host hid, until the next Down or
    // any hide or show: shown again when that finger's pan scrolls the area.
    struct Resume {
        Mode mode = Mode::Off;
        bool barWanted = false;
        bool caretHandleOn = false;
        std::uint64_t pointerId = 0;
    };
    std::optional<Resume> resume_;
};

}  // namespace wb::detail
