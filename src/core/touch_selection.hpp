#pragma once
// Touch selection (internal, not installed): the controller that owns one text widget's
// selection handles and edit bar, the host interface the text widgets implement, and the two
// overlay widgets (declared here for white-box tests).
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "widgetbox/context.hpp"
#include "widgetbox/gesture_settings.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/signal.hpp"

namespace wb::detail {

enum class EditAction : std::uint8_t { Cut, Copy, Paste, SelectAll };

// What the controller asks of its text widget. Rects and points are in window layout units.
struct TouchSelectionHost {
    virtual ~TouchSelectionHost() = default;
    virtual Widget& hostWidget() = 0;
    // The primary selection's caret (caretEnd) or anchor end: its caret line, window layout
    // units. With no selection both are the caret.
    virtual Rect endRect(bool caretEnd) const = 0;
    virtual Rect visibleTextBox() const = 0;  // window layout units
    virtual bool hasSelection() const = 0;
    virtual bool selectionIsAll() const = 0;
    virtual bool editable() const = 0;
    virtual bool password() const = 0;
    // Moves one end to the stop nearest `windowPoint`, never crossing the other end (one stop
    // apart at least); caretOnly: there is no selection, move the caret.
    virtual void dragEndTo(bool caretEnd, Vec2 windowPoint, bool caretOnly) = 0;
    // Scrolls toward windowPoint when it is near or past the text box's edge.
    virtual void autoScrollToward(Vec2 windowPoint) = 0;
    virtual void runAction(EditAction a) = 0;  // as input: signals follow
    virtual bool openMoreMenu(Vec2 windowPoint) = 0;  // false: no context menu applies
    virtual bool moreApplies() = 0;
};

class TouchSelection;

// One selection end's handle (or the caret handle): a knob drawn in the "SelectionHandle"
// style's background (radius = the knob radius), over a hit area of
// TouchSelection::kHandleHitRadius around the knob's centre (its bounds). A non-dismissible
// popup that never takes focus. Dragged by one finger at a time.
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
    PointerType dragType_ = PointerType::Touch;
    std::uint64_t dragId_ = 0;
    Vec2 grab_{};
    Vec2 downPos_{};
};

// The edit bar: a row of actions (Cut, Copy, Paste, Select All, More: those that apply), each a
// "item" part, divided by "separator" parts. A non-dismissible popup that never takes focus: a
// tap on an item runs it with focus left on the text widget.
class EditBar final : public Popup {
public:
    enum class Item : std::uint8_t { Cut, Copy, Paste, SelectAll, More };
    static constexpr std::size_t kMaxItems = 5;
    explicit EditBar(TouchSelection& owner);

    std::string_view typeName() const override { return "EditBar"; }
    std::span<const std::string_view> itemLabels() const { return {labels_.data(), count_}; }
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

    TouchSelection* owner_;
    std::array<Item, kMaxItems> items_{};
    std::array<std::string_view, kMaxItems> labels_{};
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
// never recreated). Placed from the host's afterLayout (relayout()).
class TouchSelection {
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
    bool barShown() const;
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

    // Builds the overlay widgets in the host's window when they are missing. False outside a
    // window (or while the host is being removed).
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
    void handleDropped();  // a held handle lost its finger (hidden): no user code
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
};

}  // namespace wb::detail
