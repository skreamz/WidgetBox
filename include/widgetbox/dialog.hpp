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

#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class Strings;
class Window;
namespace detail {
struct DialogTexts;
class OwnTextList;
}

/// A modal dialog: an overlay child that fills its window (layout anchors 0 to 1) with a scrim
/// (its own background) and draws a centred card (part "card") with a title (part "title") at
/// its top. Create it in the overlay: `win.overlay().add<Dialog>("Title")`. typeName "Dialog",
/// Role::Dialog, focusable (the dialog itself skips Tab), styleParts {"card", "title", "grip"};
/// its inkBounds() are its bounds and its scrim bleed (backgroundRect()).
///
/// Exit animation (opt-in): close() (and accept(), reject()) is immediate unless the dialog has
/// an on-disappear of its own (a theme rule naming "Dialog" or a tag it carries, or its code
/// style; a rule for every widget does not count, and the built-in themes have none). Then the
/// close still takes effect at once (off the modal stack, no input or hit tests, focus returned,
/// `finished` emitted) and the dialog is painted as a ghost (exiting()) until the exit ends, at
/// most Animator::kMaxExitSeconds later, its scrim fading out over the exit's time whatever the
/// exit animates. open() meanwhile drops the ghost and opens it fresh.
///
/// Layout: the user's children are laid out as a Column (spacing 8, through measureCached and
/// arrangeCached) inside the card's padding, below the title. addButton() adds to a trailing Row
/// tagged "dialog-buttons" (at the end side, spacing 8), creating it when the last child is not
/// one; no pointer to it is kept. The card is as wide as its content, at least 320 when that
/// fits and at most 90 % of the dialog's bounds on each axis (the cap wins: below about 356 wide
/// the card is 90 % of the window); it is as tall as its content up to that cap, and centred.
/// An explicit size (setCardSize, or a resize by the user) replaces the content size: it is
/// kept at least kMinCardSize and the title's size (the card's padding included) and at most
/// 90 % of the bounds on each axis (the cap wins), and the children are laid out in it. A card
/// the user moved or resized keeps its top-left corner (relative to the dialog's bounds) in
/// place of the centring, across close() and open(), until resetPlacement(). When the dialog's
/// bounds shrink on an axis (the window is made smaller), a placed card is moved fully inside
/// them on that axis from afterLayout() (laid out again in the same update), never from
/// arrange; growth leaves it where it is. Children are clipped to the card.
///
/// Moving and resizing (both off by default).
/// - setMovable(true): a mouse, pen or touch press (button 0) on the title band (the card from
///   its top edge to the top of the content below the title) that moves more than
///   kDragThreshold (drag_drop.hpp) moves the card with the pointer; the cursor over the band
///   and during the move is Cursor::Move. The card is kept so that kKeepVisible of its title
///   band stays inside the dialog's bounds on each axis.
/// - setResizable(true): a press within kResizeZone (kTouchResizeZone for touch) of the card's
///   edges resizes it from that edge or corner (the dialog claims those points over its
///   children). Outside the card the zone is full; inside it reaches no further than that
///   side's padding (of the part "card"), so it never covers the children. The cursors are
///   ResizeH, ResizeV, ResizeNWSE and ResizeNESW. A dragged edge stays inside the bounds (a
///   right or bottom edge at least kKeepVisible from the left or top), and the size follows the
///   explicit size's limits above. A grip (part "grip": three diagonal lines in its foreground)
///   marks the bottom corner at the end side, whose zone covers it (up to 10 units in from each
///   edge, at most that side's padding).
/// - Escape (a key-down, not a repeat) during a move or resize restores the placement and size
///   from before the press, is consumed (the dialog stays open) and ignores the rest of the
///   gesture. A dropped capture (the dialog hidden, removed or a modal pushed above it) or a
///   Cancel keeps the rect reached. Moving and resizing run no user code and emit no signal.
///
/// Right to left (Widget::layoutDirection) the card's content, its paddings' left and right, the
/// title, the buttons and the grip are reflected in the card. The card itself is not: where the user
/// put it, and which edge is dragged, are places in the window.
///
/// Modality: a new Dialog is hidden (as a Popup is), so it neither covers the window nor takes
/// input. open() makes the window modal on it (Window::pushModal): pointer input outside the
/// dialog and the overlay children above it reaches nothing, focus and Tab stay inside, and
/// window and application key bindings (with them a MenuBar's F10 and Alt mnemonics) do not
/// fire; widget-scoped bindings fire for scopes inside the dialog (from the dialog outward when
/// nothing is focused). Popups anchored inside the dialog (a Dropdown's list) open above it and
/// work; a popup opened from code next to a widget outside it is blocked like the rest. A click on
/// the scrim or the card's background focuses the dialog itself, unless focus is already inside
/// it (then it stays). The dialog draws no focus ring of its own, and is never a Tab or arrow-key
/// target: it takes focus only as open()'s fallback or from such a click.
///
/// There is no blocking exec(): the result arrives through `finished`.
///
/// Keys (bubbling from the focused widget, or sent to the dialog while nothing is focused):
/// - Escape or Back (a key-down, not a repeat), and gamepad B, reject, unless
///   setEscapeRejects(false). A popup open above the dialog takes them first (it closes).
/// - Enter clicks the first enabled, visible Button tagged "primary" (the default button) only
///   when focus is the dialog itself or a descendant whose role is not Button, Checkbox, Radio,
///   Dropdown or ToolButton; otherwise the focused control activates as usual. A TextField
///   consumes Enter (it emits its own `submitted`), so Enter there submits the field only.
///
/// Focus on close: when focus was inside the dialog (or nowhere), it goes to the widget focused
/// before open() if that is still inside the next modal down (or there is no modal left) and can
/// take focus. Otherwise, with a modal left, focus goes to that modal's first Tab stop (else the
/// modal itself). When dialogs close out of order, a dialog above inherits the closing one's
/// saved target in place of a target inside it, so the outermost dialog's target is used last.
///
/// Lifetime: hiding an open dialog (setVisible(false), or hiding an ancestor), removing it, or
/// moving it to another window (it arrives hidden) takes it off the modal stack, returns focus as
/// close() does and emits `finished(Rejected)` once; on removal that runs inside the teardown, so
/// handlers must not throw. On a move to another window this all happens in the old window,
/// before the move: a `finished` handler may re-open the dialog (it stays open in the old window)
/// or move it itself, and the outer moveTo then returns false. A focus handler that re-opens it
/// while focus returns cancels the rejection (no `finished` for that round). Destroying its
/// window, or the Context, emits nothing. Show a dialog with open() only: setVisible(true) shows
/// it without making it modal.
class Dialog : public Widget {
public:
    static constexpr int Rejected = 0, Accepted = 1;

    explicit Dialog(std::string title = {});
    ~Dialog() override;

    /// Shows the dialog, raises it above the other overlay children, closes every open popup not
    /// anchored inside it (their `closed` handlers run, and focus returns from them), records the
    /// focused widget, pushes it on the window's modal stack, then focuses the default (primary)
    /// button, else the first focusable descendant, else the dialog itself. A no-op while open,
    /// and while the dialog is being removed or its window torn down. Throws std::logic_error
    /// unless the dialog is a direct child of its window's overlay()
    /// ("wb::Dialog: the dialog must be a child of its window's overlay").
    Dialog& open();
    /// A no-op unless open. Closes the popups anchored inside the dialog, pops it from the modal
    /// stack, hides it, returns focus (when focus was inside the dialog or nowhere) to the widget
    /// focused before open() if it can still take it (else focus goes nowhere), then emits
    /// `finished(result)`. Runs in a dispatch scope, so a handler may remove the dialog or open
    /// it (or another) again. With an on-disappear of its own the hide plays it as a ghost (see
    /// Exit animation); every state above changes at once all the same.
    void close(int result);
    void accept() { close(Accepted); }
    void reject() { close(Rejected); }
    /// Whether the dialog is on its window's modal stack.
    bool isOpen() const;

    /// The text in the title band; it is also the dialog's label() (its accessible name).
    ///@{
    Dialog& setTitle(std::string t);
    const std::string& title() const { return title_; }
    ///@}
    /// Adds a Button to the trailing "dialog-buttons" row; clicking it closes the dialog with
    /// `result` (a no-op once the dialog is destroyed, should the button outlive it). A default button is tagged "primary" (open() focuses it, Enter clicks it).
    Button& addButton(std::string text, int result, bool isDefault = false);
    /// Whether Escape, Back and gamepad B reject the dialog (default true).
    ///@{
    Dialog& setEscapeRejects(bool on) { escapeRejects_ = on; return *this; }
    bool escapeRejects() const { return escapeRejects_; }
    ///@}
    /// The card's rect (window layout units), as last arranged.
    Rect cardRect() const;

    /// How far the pointer may be from the card's edge, on either side, to resize it (layout
    /// units): a mouse or pen, and touch.
    static constexpr float kResizeZone = 6, kTouchResizeZone = 12;
    /// How much of the title band stays inside the dialog's bounds on each axis while moving.
    static constexpr float kKeepVisible = 32;
    /// The smallest explicit card size (the 90 % cap wins in a smaller window).
    static constexpr Size kMinCardSize{240, 160};

    /// Whether a drag on the title band moves the card (default false). See "Moving and resizing".
    Dialog& setMovable(bool on);
    bool movable() const { return movable_; }
    /// Whether dragging the card's edges and corners resizes it (default false); shows the grip.
    Dialog& setResizable(bool on);
    bool resizable() const { return resizable_; }
    /// Sets the card's explicit size (nullopt: sized by its content, the default), clamped when
    /// laid out as Layout describes. A resize by the user sets it too.
    Dialog& setCardSize(std::optional<Size> size);
    /// The explicit size, before that clamp. A FileDialog starts with a default one, which follows
    /// its texts until setCardSize or the user gives another.
    std::optional<Size> cardSize() const { return size_; }
    /// Centres the card again (forgets where the user moved it); keeps the explicit size
    /// (setCardSize(std::nullopt) returns to sizing by content).
    void resetPlacement();

    /// Connects fn to finished.
    Dialog& onFinished(std::function<void(int)> fn) {
        finished.connect(std::move(fn));
        return *this;
    }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    void paint(Painter& p) override;
    bool handleEvent(const Event& e) override;
    PlatformBackend::Cursor cursor() const override;
    bool focusable() const override { return true; }
    Rect inkBounds() const override;
    std::string_view typeName() const override { return "Dialog"; }
    Role role() const override { return Role::Dialog; }

    /// Emitted by close() with its result, after the dialog is hidden and focus has returned, and
    /// with Rejected when an open dialog is hidden, removed or moved away (see Lifetime).
    Signal<int> finished;

protected:
    /// Accessibility: named by title() (unless it has a label), modal while open. Dismiss, while
    /// open, enabled and escapeRejects(), is Escape: reject().
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    /// The title is a part, a Heading of level 1 named title(), where the title is drawn. There is
    /// none without a title.
    ///@{
    int accessibilityPartCount() const override { return title_.empty() ? 0 : 1; }
    void describeAccessibilityPart(int index, AccessInfo& out) const override;
    Rect accessibilityPartRect(int index) const override;
    ///@}
    std::span<const std::string_view> styleParts() const override;
    bool clipsChildren() const override { return true; }
    Rect childClipRect() const override { return cardRect(); }
    bool skipsTab() const override { return true; }
    void windowChanged(Window* old) override;
    /// The built-in texts of the dialogs below and of a FileDialog follow Context::strings.
    void stringsChanged() override;
    bool claimsPointerAt(Vec2 p, PointerType type) const override;
    bool cancelPointerGesture() override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    void afterLayout() override;

private:
    friend class Window;  // modalLost
    friend class Widget;  // modalLost (a cross-window moveTo)
    /// @cond WB_INTERNAL
    friend struct detail::DialogTexts;
    /// @endcond
    /// Words the library's own texts again; textsOutdated() is whether they were made before the
    /// dialog was in a window.
    void refreshOwnTexts();
    bool textsOutdated() const;
    /// The title's size (its part padding included), or {0, 0} without a title.
    Size titleSize() const;
    /// The box the title is drawn in, without its part's padding, as last arranged.
    Rect titleRect() const;
    void setReturnFocus(Widget* w);
    /// After leaving win's modal stack: hands the saved target to dialogs above whose target was
    /// inside this one, then (when focusInside) returns focus as close() documents.
    void returnFocus(Window& win, bool focusInside);
    /// The window purged this open dialog from its modal stack (hidden or being removed).
    void modalLost();
    /// Emits UiFeedback::Close unless the dialog of generation gen was re-opened; false when it
    /// was (before or by the handler), and then `finished` is not emitted.
    bool closeFeedback(std::uint64_t gen);
    /// Escape, Back or B: UiFeedback::Back, then reject().
    void backReject();

    /// Edges of the card a resize moves (bit set); 0 is a move.
    enum Edge : unsigned { kLeft = 1, kTop = 2, kRight = 4, kBottom = 8 };
    /// The edges under p (window layout units) for a pointer of this type, 0 for none.
    unsigned edgesAt(Vec2 p, PointerType type) const;
    /// Whether p lies on the title band.
    bool onTitleBand(Vec2 p) const;
    /// The cursor a press at p would show (Arrow when it would neither move nor resize).
    PlatformBackend::Cursor cursorAt(Vec2 p, PointerType type) const;
    /// The card's padding, its left and right as they are on the screen.
    Insets cardPadding() const;
    /// The title band's height: the card's top padding plus the title's.
    float titleBandHeight() const;
    /// The smallest and largest card size in the current bounds.
    Size minCardSize() const;
    Size maxCardSize() const;
    /// Applies the pointer's offset from the press to the move or resize.
    void dragTo(Vec2 pos);

    struct Gesture {
        PointerType type;
        std::uint64_t id;
        Vec2 start;            ///< the press (window layout units)
        Rect startCard;        ///< card_ at the press
        unsigned edges;        ///< 0: a move
        std::optional<Vec2> savedPos;   ///< the placement and size before the press (Escape)
        std::optional<Size> savedSize;
        bool savedOwnSize;
        bool active = false;   ///< a move passed kDragThreshold (a resize is active at once)
        bool cancelled = false;  ///< Escape: the rest of the gesture is ignored
    };

    bool movable_ = false, resizable_ = false;
    std::optional<Size> size_;   ///< the explicit card size
    bool ownSize_ = false;       ///< size_ is the library's: neither the app nor the user gave one
    std::optional<Vec2> pos_;    ///< the placed card's top-left, relative to bounds()' origin
    Size placedIn_{};            ///< the bounds' size pos_ was last clamped in
    std::optional<Gesture> gesture_;
    PlatformBackend::Cursor hoverCursor_ = PlatformBackend::Cursor::Arrow;

    std::string title_;
    bool escapeRejects_ = true;
    Rect card_{};   ///< relative to bounds()' origin
    bool fromRight_ = false;  ///< as last arranged: laid out right to left
    float titleH_ = 0;
    Widget* returnFocus_ = nullptr;
    ScopedConnection returnGone_;
    std::uint64_t generation_ = 0;  ///< counts open() calls (close() detects a nested re-open)
    bool open_ = false;  ///< opened and not yet closed or lost (finished is owed)
    /// Expires with the dialog: the buttons' click handlers hold it weakly.
    std::shared_ptr<Dialog*> alive_ = std::make_shared<Dialog*>(this);
    std::unique_ptr<detail::OwnTextList> ownTexts_;  ///< null when every text is the app's
    std::shared_ptr<const Strings> textsFrom_;       ///< what ownTexts_ was worded with last
};

/// Builds a dialog in w's overlay with `title`, a wrapping Label holding `text` and one button
/// per entry of `buttons` (text, result; the last is the default), opens it, and returns it.
/// `done`, when set, gets the result; the dialog then removes itself (deferred). When open() is a
/// no-op (a hidden overlay, a window being torn down), the dialog is removed on the next update()
/// instead: the returned reference stays valid until then.
Dialog& showMessage(Window& w, std::string title, std::string text,
                    std::vector<std::pair<std::string, int>> buttons, std::function<void(int)> done = {});
/// The same with one button, the built-in "OK" (StringId::DialogOk), which answers
/// Dialog::Accepted and follows Context::strings.
Dialog& showMessage(Window& w, std::string title, std::string text);

/// Options for askText and askNumber. Every member has a default, so designated initialisers may
/// name any subset (`{.maxLength = 64, .okText = "Rename"}`).
struct InputOptions {
    /// The most user-perceived characters typing or a paste may leave in the field (0, the
    /// default: no limit), as TextField::setMaxLength. The initial text is never cut.
    std::size_t maxLength = 0;
    /// A per-character filter for typed and pasted text (null: none), as
    /// TextField::setInputFilter. askNumber ignores it (NumberField has its own).
    std::function<bool(char32_t)> filter{};
    /// Checks the whole text (null: none): a message says why it is not acceptable, std::nullopt
    /// accepts it. It runs on the initial text and after every change; while it refuses, OK is
    /// disabled and the message shows under the field. askNumber calls it only for text that is
    /// a number inside the range, and passes the field's text (a typed expression such as "4*5",
    /// or the shown value as displayed, e.g. "0.123"), not the parsed value: its decimals stand
    /// after a '.', a ',', Context::region()'s separator or, when that changed since, the separator
    /// the text was typed with. A change of the region's separator runs it again.
    /// While its message shows, a change of Context::strings or Context::region runs it again
    /// for the message in the new language (in Widget::stringsChanged, before the signal
    /// Context::stringsChanged): change your own texts before you call setStrings. It must not throw.
    std::function<std::optional<std::string>(std::string_view)> validate{};
    /// The accept button's text. Empty (the default): the built-in "OK" (StringId::DialogOk), which
    /// follows Context::strings.
    std::string okText{};
    /// The cancel button's text. Empty (the default): the built-in "Cancel" (StringId::DialogCancel).
    std::string cancelText{};
};

/// Input dialogs, in showMessage's style: each builds a Dialog in w's overlay, opens it and
/// returns it, with no blocking exec. Below the title: a wrapping Label holding `label` (none when
/// it is empty; it also names the field for accessibility), the field, for askText and askNumber
/// an error Label tagged "dialog-error" (empty while the value is valid, but always one line tall
/// so the field does not move; `$danger` in the built-in themes), then the cancel and OK buttons
/// (OK is the default button).
///
/// - The field takes focus on open. While the value is invalid, OK is disabled; for askText and
///   askNumber the reason shows in the error Label and the field is marked with
///   TextField::setInvalidReason (an empty reason disables OK and shows nothing).
/// - Enter accepts while OK is enabled (and does nothing while it is not); Escape, Back, gamepad
///   B and the cancel button cancel.
/// - `done` (may be empty) runs at most once: with the value on accept, std::nullopt on cancel.
///   An accept from code (Dialog::accept) while the value is invalid answers std::nullopt.
/// - Lifetime as showMessage: after answering, the dialog removes itself (deferred), so `done`
///   may open another dialog or destroy the window. Hiding or removing the open dialog answers
///   std::nullopt (it runs inside the teardown on removal, so `done` must not throw). Destroying
///   its window or the Context answers nothing. When open() is a no-op (a hidden overlay, a
///   window being torn down), the dialog is removed on the next update() and `done` never runs;
///   the returned reference stays valid until then.
///@{
/// A TextField starting with `initial` (all selected). options.maxLength, options.filter and
/// options.validate apply to it.
Dialog& askText(Window& w, std::string title, std::string label, std::string initial,
                std::function<void(std::optional<std::string>)> done, InputOptions options = {});
/// A NumberField starting at `initial`, with the range [min, max] (a reversed range is swapped;
/// NaN leaves that side unbounded, as NumberField::setRange). The text is invalid when it does not
/// evaluate (NumberField's expressions: "4*5" is 20) or evaluates outside the range; Enter on such
/// text does nothing, with any modifiers (the field keeps it, unclamped). Escape cancels at once,
/// even with a typed entry. What is wrong with the number is said in the language of
/// Context::strings (StringId::DialogNotANumber and the DialogNumber ids), with the decimal
/// separator of Context::region(). The answer is the
/// evaluated text, or `initial` (clamped) exactly when the text is still the shown value. options.maxLength and options.validate apply; options.filter does not.
Dialog& askNumber(Window& w, std::string title, std::string label, double initial, double min, double max,
                  std::function<void(std::optional<double>)> done, InputOptions options = {});
/// A single-selection ListView of `items` with the row `initial` selected and current (none when
/// it is past the end). The answer is the selected row's index; OK is disabled while no row is
/// selected (always, for an empty list). Enter, a double click or a double tap on a row accepts
/// that row. The list is min(items, 8) rows tall (at least 2), from its row height. Of `options`
/// only okText and cancelText apply (maxLength, filter and validate do not).
Dialog& askChoice(Window& w, std::string title, std::string label, std::vector<std::string> items,
                  std::size_t initial, std::function<void(std::optional<std::size_t>)> done,
                  InputOptions options = {});
///@}

/// Which of confirm's two buttons is the default (tagged "primary": it takes focus on open, and
/// Enter clicks it while focus is on the dialog or a non-button control).
enum class ConfirmDefault : std::uint8_t { Yes, No };

/// A question with two answers: showMessage's look with the buttons {noText, yesText} in that
/// order, the yes button the default (it takes focus, Enter clicks it), or the no button with
/// ConfirmDefault::No (for a destructive question: "Discard unsaved changes?" with Cancel as the
/// default). An empty yesText or noText (the default) shows the built-in "OK" or "Cancel", in the
/// language of Context::strings. `done` (may be empty) runs at most once, with true for the yes
/// button and false for the no button, Escape, Back, gamepad B, or the dialog hidden or removed
/// while open. Lifetime as showMessage (and askText).
Dialog& confirm(Window& w, std::string title, std::string text, std::function<void(bool)> done,
                std::string yesText = {}, std::string noText = {}, ConfirmDefault def = ConfirmDefault::Yes);

/// @}

}  // namespace wb
