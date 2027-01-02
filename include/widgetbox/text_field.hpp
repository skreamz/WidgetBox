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

#include "widgetbox/backend.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/input_filter.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup widgets
/// @{

namespace detail {
class TouchSelection;
enum class GateResult;  // the edit gate's answer (src/core/input_gate.hpp)
struct GateEdit;        // one replacement the gate checks (src/core/input_gate.hpp)
struct TextDragState;   // text drag and drop (src/core/text_drag.hpp)
struct CaretPlace;      // a caret stop and the side it is on (src/core/caret_moves.hpp)
}  // namespace detail

/// What Enter does on a TextField (TextField::setReturnAction), after `submitted` fires.
enum class ReturnAction : std::uint8_t {
    Submit,  ///< nothing more (the default)
    Next,    ///< focus moves to the next widget in Tab order, wrapping as Tab does
    Done,    ///< the field gives up focus (a phone keyboard hides)
};

/// A single-line text field (typeName "TextField"). It measures a content box kMinContentWidth
/// wide and one line high, plus the padding. The text is UTF-8. The caret and the selection anchor
/// are byte offsets, always on a caret stop from FontProvider::caretStops (a code-point boundary
/// between clusters). Text that fits the content box stands at the side setTextAlign says. Text that does
/// not scrolls horizontally to keep the caret inside the box, also while the field has no focus. When the
/// text or the box changes, what is shown keeps its distance from the paragraph's start (its right end
/// when it reads right to left) as far as the caret allows. A placeholder that does not fit shows the start
/// of its paragraph.
///
/// Right-to-left text: the line is in reading order (setTextDirection), and stands where setTextAlign says.
/// Offsets, Home, End, Backspace, Delete, undo and what a selection holds go by the order of the
/// text; Left and Right go the way they point. Where the direction changes, one offset has two places
/// on screen: the caret stands beside the character it crossed, was clicked beside or was typed after,
/// so typing goes on there. A selection over such a change shows as several boxes.
///
/// Text: setText and pasted text have CR, LF and tab turned into spaces, the other control
/// characters (U+0000..U+001F, U+007F..U+009F) dropped and invalid UTF-8 replaced by U+FFFD;
/// typed text (TextInputEvent) is cleaned the same way.
///
/// Keys (while focused; the shortcut modifier is Modifiers::primary, ctrl or Cmd by
/// Context::appleModifiers(), without alt: ctrl+alt is AltGr, which types text):
/// - Left/Right move over one character on their side of the caret (the shortcut: over one word), and
///   stay where there is none. Characters that take no room, such as direction marks, are passed over
///   with the next one. Home/End go to the text's ends; Shift extends the selection. Without Shift,
///   Left/Right on a selection go to its edge on their side.
/// - Backspace/Delete remove the selection, else one stop (the shortcut: one word).
/// - Shortcut+A selects all; +C copies, +X cuts and +V pastes through the context's
///   PlatformBackend clipboard (without a platform none of the three does anything); +Z undoes,
///   +Shift+Z redoes. Pasting empty text, or exactly the selected text, is no edit (the latter
///   moves the caret to the selection's end).
/// - Enter commits the edit (see "Committing" below), then emits `submitted`, and inserts nothing; a
///   repeat (Enter held) does not submit again. Then the return action applies (setReturnAction: Next
///   moves focus on, Done clears it).
/// - Escape, Tab, Up, Down, PageUp and PageDown are never consumed (they bubble, and the window
///   navigates). Gamepad input is not consumed either.
/// - A, C, V, X, Z and Space with Alt and neither Ctrl nor Super are not consumed either (a menu
///   bar mnemonic or an Alt binding may use them); the text they type, if any, still arrives as
///   a TextInputEvent. Plain, Shift and shortcut presses of them are consumed.
///
/// Committing: `committed` reports a finished edit, once. Enter emits it, before `submitted`, and so does a
/// lost focus (from afterLayout() in the same update: focus changes run no user code), when the text
/// differs from what it was at the last `committed` or setText. So an edit taken back commits nothing, nor
/// does a read-only field, nor a focused field that is removed. A setText while the field's own `changed` is
/// emitted is part of the user's edit: text that a handler tidies commits, as tidied, unless that is the
/// last commit's. So is one while its `rejected` is emitted, when the field holds an edit that is not
/// committed yet; without one, the text set there is the app's and commits nothing. An edit made without
/// the focus (the edit commands, a selection dragged out) commits as a lost focus does, and the
/// accessibility SetText at once.
/// Handlers may remove the field: `submitted` then doesn't follow. A ComboBox and a NumberField have rules
/// of their own for what they commit.
///
/// Undo keeps kUndoLimit steps; a run of consecutive typed insertions is one step. Any other edit,
/// a caret move or a click ends the run.
///
/// Pointer:
/// - Mouse and pen: a press puts the caret at the nearest stop and a drag selects. A double click
///   (PointerEvent::clicks: the platform's count, or the window's by Context::doubleClickInterval)
///   selects the word under it. A third press places the caret, a fourth selects the word again.
///   Only presses in this field count, each within Window::kDoubleClickSlop of the one before it.
/// - Touch: a touch Down is never consumed, so an enclosing ScrollArea always sees it. When this
///   Down gave the field its focus, the Moves are not consumed either (an enclosing ScrollArea
///   pans) and the caret goes where the finger lifts, unless the gesture became a pan. When the
///   field already had focus, the drag moves the caret and the Moves are consumed. Focus given
///   while focus is not visible (a pointer Down, or Widget::focus() then) counts as given by the
///   next Down. A tap that places the caret in the focused, enabled field shows a caret handle
///   below it (Teardrop handles only, GestureSettings::selectionHandles): dragging it moves the
///   caret, tapping it toggles the edit bar, and it hides a few seconds later.
/// - Touch hold (a finger held still for GestureSettings::longPressSeconds while enabled): the
///   field takes focus and selects the word under the finger (the double-click word; all of a
///   password field), then shows two selection handles and the edit bar (Cut, Copy, Paste,
///   Select All and More, those that apply; a password field offers no Cut or Copy, More opens
///   the edit menu, or the context menu that applies instead of it: see "Context menu"). On
///   whitespace, past the text or in empty text the caret goes to the nearest stop and the bar
///   alone shows (Paste; Select All when there is text; More). The same finger's drag then
///   extends the selection by words; the handles drag the ends. In Lollipop mode a hold on the
///   caret (no selection) drags the caret instead.
///   The bar's items run as the shortcut keys do (changed follows Cut and Paste). Escape and
///   Back while the bar shows are consumed and hide it. Typing, any key, a mouse or pen press on
///   the field, blur, hiding, disabling, removal, setText, setSelection and the edit commands hide
///   the handles, the caret handle and the bar at once, with no signal.
/// - Focus by keyboard or gamepad (focus visible) selects all; a click does not. Focus that comes back
///   from a menu, the menu bar, another popup or a Dialog keeps the selection, when the field had the
///   focus before that opened.
///
/// Context menu: a right-click (a mouse or pen press of the secondary button) focuses the field and
/// opens its edit menu: Undo, Redo, a separator, Cut, Copy, Paste, a separator and Select All, each
/// enabled when it would do something. Read-only leaves out Undo, Redo, Cut and Paste, and a password
/// field's Cut and Copy are off. A press outside the selection puts the caret there first; one inside
/// keeps the selection. The Menu key and Shift+F10 open the menu at the caret. Each time it opens it
/// is filled again, and contextMenuOpening lets the app add items. The field makes its Menu at the
/// first of these. The edit menu stands aside for a menu the app sets on the field with setContextMenu,
/// while the field is disabled or cannot take focus, and after setEditMenu(false): the field's own, or
/// else its ancestors' menus then open, as over any widget (a right-click still focuses the field and
/// places the caret). While a menu, or another popup anchored at the field, has the focus, the field
/// counts as still being edited: it commits nothing, a NumberField, a DateField and the editors of the item
/// views and the PropertyGrid keep the typed entry open, and a ComboBox its list. They commit it once
/// the focus is anywhere else, whether the popup closed or stays open; back in the field, the entry
/// goes on. `blurred` still fires when the focus goes to the popup.
///
/// IME composition (TextEditingEvent, while focused): the preedit is drawn inline in place of the
/// selection (at the caret when there is none), underlined, with the caret at the composition's
/// cursor (its end when unset). It is never part of text(), and `changed` never fires for it.
/// textInputArea() reports the caret inside the preedit. An empty composition and a TextInputEvent
/// (the commit, which then replaces the selection as an undo step of its own: typing before and
/// after it are separate steps, also when the commit arrives in the event right after an empty
/// composition) clear it. Blur and a press in the field abandon it: the preedit is cleared and the
/// platform is told to drop the composition (PlatformBackend::clearComposition). While composing,
/// keys belong to the input method: every key-down is consumed without effect except Tab, Escape,
/// Back, PageUp and PageDown, which bubble as usual. Escape and Back reach the field only when no
/// dismissible popup is open: otherwise the window closes the topmost one first (so Escape while
/// composing in a field inside a dismissible popup closes the popup, and blur then drops the
/// composition). Context::setPlatform ends a composition (an empty TextEditingEvent).
///
/// While focused, the caret (1 unit wide, at least 1 px, snapped to physical pixels like the
/// glyphs) blinks every kCaretBlinkSeconds on a Context timer, and any edit or caret move shows it
/// again. The timer is cancelled on blur (including hide, disable and removal) and in the
/// destructor. Idle: the blink is one of the exceptions to the rest rule (a still window has
/// needsRedraw() false and Context::timeUntilNextTimer() nullopt): while focused, the field wakes
/// the host every kCaretBlinkSeconds. The selection is filled with the background of the part "selection" (built-in:
/// the theme's primary at alpha 0x66), and the placeholder, while the text is empty, is drawn in
/// the foreground of the part "placeholder" (built-in: textMuted). It accepts text input while
/// enabled and shows the IBeam cursor.
///
/// Password mode (setPassword(true)): the field shows one U+2022 (a bullet) per caret stop of the
/// text, the preedit included, and the caret stops, scrolling and hit-testing use that masked
/// string. Shortcut+C and Shortcut+X are consumed and copy (and cut) nothing; the double-click
/// word selection selects all, and the shortcut's word movement and word deletion go to the
/// ends, so nothing reveals where the words are. Undo is kept. text() and selectedText() still
/// return the real text. textInputOptions() asks the platform for a password keyboard
/// (TextInputKind::Password: no input method, autocorrect or suggestions).
///
/// Drag and drop (drag_drop.hpp). A mouse or pen press inside the selection (primary button, a
/// single click, no Shift or Alt) that travels past kDragThreshold drags the selected text
/// (kTextFormat; labelled with its first line); released without travelling, it places the caret
/// at the press. Touch never starts a text drag: a finger keeps its taps, holds and selection
/// handles. A password field never drags; a read-only one allows Copy only, else Copy and Move.
/// The field takes plain-text drops while enabled, editable and dropEnabled(): an OS drag with
/// text (another application's, through the OS drag session), or an in-app drag whose data holds
/// kTextFormat and no other format (a text field's or editor's drag, an app's plain-text drag); a
/// drag with formats of its own (an item view's rows, an app's assets) is left to the ancestors.
/// A DropHandler set on the field (setDropHandler) is authoritative: it alone answers, and the
/// text drop never runs. Over it a caret shows at the stop under the
/// pointer (dropCaret(); the selection stays until the drop), and the drop inserts the text, cleaned
/// as a paste is, through the edit gate as one undo step, then focuses the field with the caret
/// after it. A drop the gate refuses changes nothing and fires `rejected` (a trimmed one fires it
/// after `changed`), as typing does. Its own drag drops as a Move (Copy with Ctrl, or Option with
/// Apple keys: the session's proposal); a drop on the dragged selection or at its edges does
/// nothing, and a move is one undo step that the gate must pass untrimmed (a trim refuses it, so
/// a move never loses text). Another widget's drag drops as a Copy, or a Move when its source
/// allows only that. When this field's drag ends in a Move to another widget, the field deletes
/// the dragged range as one undo step of its own (unless its text changed during the drag).
///
/// Subclasses: reservedInsets() keeps room inside the padding (a prefix, an arrow) that the
/// field leaves alone: the text box (caret, selection, scrolling, the text-input area and
/// hit-testing) is the content box inset by it, and measure() adds its left and right. A subclass
/// that handles keys before the field asks composing() first, so it leaves them to the input method.
class TextField : public Widget {
public:
    static constexpr float kMinContentWidth = 160;
    static constexpr double kCaretBlinkSeconds = 0.53;
    static constexpr std::size_t kUndoLimit = 64;

    /// Starts with `text`, as setText(text) leaves it.
    explicit TextField(std::string text = {});
    ~TextField() override;

    /// Cleans the text, puts the caret at the end with no selection, and clears the undo history.
    /// Emits nothing, and a later commit compares with it, unless a handler of this field's `changed` or
    /// `rejected` sets it as part of the user's edit (see "Committing" above).
    TextField& setText(std::string text);
    const std::string& text() const { return text_; }
    /// Shown while the text is empty (default empty).
    TextField& setPlaceholder(std::string text);
    const std::string& placeholder() const { return placeholder_; }

    /// The direction the text reads in. Auto, the default, takes it from the text's first letter that has
    /// one. LeftToRight suits a file path or a code, whatever letters it holds (a NumberField and a
    /// DateField's text start with it). It orders the words of the line, but does not move a line that fits
    /// in the box: that is setTextAlign's. The placeholder always follows its own letters. A password field
    /// reads left to right whatever is set, so that its dots tell nothing of the text; the direction set is
    /// kept and applies when password mode is off. Emits nothing.
    TextField& setTextDirection(TextDirection d);
    /// The direction set by setTextDirection.
    TextDirection textDirection() const { return direction_; }

    /// Aligns the text in the text box while it is narrower than that: Start (the default: the side where
    /// the layout starts, whichever way the text reads), Center or End; Fill counts as Start. It moves the
    /// placeholder, a password's dots and an input method's text too, and the caret of an empty field.
    /// Text that ends at the box's right edge has the caret after its last letter drawn just inside that
    /// edge. Emits nothing.
    TextField& setTextAlign(Align a);
    /// The alignment as set by setTextAlign (Fill is kept as Fill).
    Align textAlign() const { return textAlign_; }

    std::size_t caret() const { return caret_; }
    std::size_t anchor() const { return anchor_; }
    /// Each end is clamped to the text and snapped to the nearest stop at or before it. Emits
    /// nothing.
    TextField& setSelection(std::size_t anchor, std::size_t caret);
    TextField& selectAll();
    /// The text between the anchor and the caret.
    std::string_view selectedText() const;

    /// The edit commands, for an app's own buttons and menus. Each does what its shortcut key does in
    /// the focused field, also without the focus: it goes through the max length, the filter and the
    /// validator, and `changed` (or `rejected`) fires. None does anything while the field is disabled or
    /// an input method composes. A field without the focus commits the new text as a lost focus does.
    /// Their handlers may remove the field.
    ///@{
    /// Puts the selected text on the platform clipboard. Nothing without a selection or a platform,
    /// or in password mode.
    void copy();
    /// Copies like copy() and removes the selected text. Nothing when copy() would do nothing, or in
    /// read-only mode.
    void cut();
    /// Replaces the selection with the clipboard's text, cleaned as the class comment says. Nothing
    /// without a platform, with an empty clipboard or in read-only mode.
    void paste();
    /// Undoes or redoes the newest step and restores its selection. Nothing without one or in
    /// read-only mode.
    void undo();
    void redo();
    /// Whether undo() or redo() would do something now.
    bool canUndo() const;
    bool canRedo() const;
    ///@}
    /// Whether the field has its own edit menu (see "Context menu" above; default on). Off, its Menu
    /// is removed, and context clicks and keys go to the menu set on the field with setContextMenu or
    /// to the ancestors' menus. An open menu closes. Unlike TextEdit's, the menu is never installed as
    /// contextMenu(), which stays what the app set.
    TextField& setEditMenu(bool on);
    /// What setEditMenu set.
    bool editMenu() const { return editMenuOn_; }

    /// Connects fn to contextMenuOpening.
    TextField& onContextMenuOpening(std::function<void(Menu&)> fn) {
        contextMenuOpening.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to changed.
    TextField& onChange(std::function<void(const std::string&)> fn) {
        changed.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to committed.
    TextField& onCommit(std::function<void(const std::string&)> fn) {
        committed.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to submitted.
    TextField& onSubmit(std::function<void(const std::string&)> fn) {
        submitted.connect(std::move(fn));
        return *this;
    }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override { return true; }
    /// While enabled and not read-only.
    bool acceptsTextInput() const override { return enabled() && !readOnly_; }
    PlatformBackend::Cursor cursor() const override { return PlatformBackend::Cursor::IBeam; }
    /// The content box and the caret's x in it (after the horizontal scroll; inside the preedit
    /// while composing).
    std::optional<TextInputArea> textInputArea() const override;
    /// Built from the keyboard hints: inputKind(), autocorrect(), capitalization() and the return
    /// key (setReturnKey). Password wins: in password mode the kind is TextInputKind::Password,
    /// with no autocorrect and the Default capitalisation (the return key stays).
    TextInputOptions textInputOptions() const override;
    /// Turns password mode on or off (default off). Emits nothing; the text is kept. A focused
    /// field sends the platform its new textInputOptions() at once.
    TextField& setPassword(bool on);
    bool password() const { return password_; }
    /// The kind of text, which picks the phone keyboard (default TextInputKind::Text). The
    /// Password kind is setPassword(true): it turns password mode on and keeps the kind set
    /// before. Any other kind is kept, and applies while password mode is off (password wins).
    /// A focused field sends the platform its new textInputOptions() at once. Emits nothing.
    TextField& setInputKind(TextInputKind kind);
    /// TextInputKind::Password in password mode, else the kind set.
    TextInputKind inputKind() const { return password_ ? TextInputKind::Password : kind_.value_or(TextInputKind::Text); }
    /// How the keyboard capitalises (default Capitalization::Default: as the kind does). A
    /// focused field sends the new options at once.
    TextField& setCapitalization(Capitalization c);
    /// The capitalisation set.
    Capitalization capitalization() const { return capitalization_; }
    /// Whether the keyboard may autocorrect and suggest words (default true; never in password
    /// mode). A focused field sends the new options at once.
    TextField& setAutocorrect(bool on);
    /// The autocorrect setting (as set; password mode turns it off in textInputOptions()).
    bool autocorrect() const { return autocorrect_; }
    /// The Return key's label hint (std::nullopt, the default: it follows the return action).
    /// The SDL3 backend ignores it. A focused field sends the new options at once.
    TextField& setReturnKey(std::optional<ReturnKey> key);
    /// The return key hint textInputOptions() carries: the one set, else the return action's
    /// (Next: ReturnKey::Next, Done: ReturnKey::Done, Submit: ReturnKey::Default).
    ReturnKey returnKey() const;
    /// What Enter does after `submitted` (default ReturnAction::Submit: nothing more). Next moves
    /// focus to the next widget in Tab order (wrapping as Tab does; on phones the keyboard stays
    /// up for a next text field), Done clears focus (the keyboard hides). Either applies only
    /// when the field still has focus after the submitted handlers: a handler that moved focus,
    /// or hid, removed or destroyed the field, wins. A focused field sends its new
    /// textInputOptions() (the return key hint follows) at once. Emits nothing.
    TextField& setReturnAction(ReturnAction action);
    /// The return action.
    ReturnAction returnAction() const { return returnAction_; }

    /// Read-only mode (default off), as TextEdit's: focus, moving, selecting, copying and
    /// scrolling work; typing, IME composition, Backspace, Delete, cut, paste, undo, redo and the
    /// accessibility SetText do nothing, and their keys bubble (so do Space and the letter keys
    /// without the shortcut modifier). Enter still emits `submitted` (it edits nothing). The
    /// touch edit bar offers no Cut or Paste. acceptsTextInput() is false, so phones show no
    /// keyboard (a focused field starts or stops the platform's text input at once). setText
    /// still applies. The widget gets WidgetState::ReadOnly, which the built-in themes tint.
    /// Turning it on ends a composition. Emits nothing.
    TextField& setReadOnly(bool on);
    /// Whether the field is read-only.
    bool readOnly() const { return readOnly_; }

    /// The most user-perceived characters (grapheme clusters: the caret's stops) a user edit may
    /// leave in the field (0, the default: no limit). Typing at the limit does nothing; a paste,
    /// an IME commit or the accessibility SetText that would pass it is cut at the last cluster
    /// that fits. Either way `rejected` fires. A composition's preedit is not counted until its
    /// commit. setText is never limited (the app stays in control), and neither are undo and
    /// redo; a field already past the limit refuses every insertion until it is short enough.
    /// Screen readers are told the limit (AccessInfo::maxLength) while the field is not read-only.
    /// Emits nothing; the text is kept.
    TextField& setMaxLength(std::size_t clusters);
    /// The max length (0: none).
    std::size_t maxLength() const { return maxLength_; }
    /// A per-character filter (InputFilter has ready-made ones; null, the default: none). Each
    /// code point a user edit inserts is kept when it returns true. A typed character that fails
    /// is not inserted; a paste keeps the characters that pass. Either way `rejected` fires
    /// (once per edit). An edit left with nothing to insert changes nothing (the selection stays).
    /// setText, undo and redo are never filtered. A subclass's own filter (NumberField's
    /// expression characters) still applies: this one can only narrow it.
    TextField& setInputFilter(std::function<bool(char32_t)> filter);
    /// A whole-text check (null, the default: none): it sees the text a user edit that inserts
    /// would leave (after the filter and the max length) and refuses the edit by returning false,
    /// which then changes nothing (the text, caret, selection and undo history stay) and fires
    /// `rejected`. Deletions (Backspace, Delete, cut) are never refused. setText, undo and redo
    /// are never checked. Example: InputFilter::decimalValidator().
    TextField& setValidator(std::function<bool(std::string_view)> validator);

    /// Whether the field takes text drops (default true; see "Drag and drop" above). Off, it is
    /// no drop target of its own (a DropHandler set on it still answers). Dragging text out is not
    /// affected. Emits nothing.
    TextField& setDropEnabled(bool on);
    /// Whether the field takes text drops.
    bool dropEnabled() const { return dropEnabled_; }
    /// The stop (a byte offset) a text drag over the field would drop at, drawn as a caret while
    /// the drag is over it; nullopt otherwise.
    std::optional<std::size_t> dropCaret() const { return dropAt_; }

    /// Widget::setTooltip, returning this type for fluent chains.
    TextField& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    TextField& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    TextField& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    /// Widget::setInvalidReason (the text is not acceptable), returning this type for fluent
    /// chains. Edits are not refused (that is setValidator's job). Emits nothing.
    TextField& setInvalidReason(std::string reason) {
        Widget::setInvalidReason(std::move(reason));
        return *this;
    }
    std::string_view typeName() const override { return "TextField"; }
    Role role() const override { return Role::TextField; }

    /// Fires with the new text after each user edit (typing, deletion, cut, paste, undo, redo),
    /// never from setText.
    Signal<const std::string&> changed;
    /// The edit is finished: fires with the text on Enter, before `submitted`, or once the focus has left,
    /// when it differs from the last commit or setText (see "Committing" above, also for a setText inside
    /// `changed` or `rejected`).
    Signal<const std::string&> committed;
    /// Fires with the text when Enter is pressed.
    Signal<const std::string&> submitted;
    /// Fires once for each user edit the max length, the input filter or the validator refused
    /// or cut down (after `changed` when part of it was applied), so the app can give feedback.
    Signal<> rejected;
    /// The edit menu is about to open, filled again: the app may add items, or clear it. caret() and
    /// selectedText() are where the press left them. It may remove the field (no menu opens then).
    Signal<Menu&> contextMenuOpening;

protected:
    void paintContent(Painter& p) override;
    void focusChanged(bool gained) override;
    std::span<const std::string_view> styleParts() const override;
    /// Room kept inside the padding for a subclass's own drawing (default none): the text box is
    /// bounds() inset by the padding, then by this. `left` is, as the padding's, at the side where the
    /// layout starts. It must be cheap, run no user code and not
    /// throw (measure, arrange, paint and hit-testing ask it).
    virtual Insets reservedInsets() const { return {}; }
    /// The text box: bounds() inset by the padding and reservedInsets(), reflected in a right-to-left
    /// layout.
    Rect contentBox() const;
    /// For a subclass: a filter of its own (null, the default: none) that every code point a
    /// user edit inserts must pass as well as the app's setInputFilter, so the app's filter can
    /// only narrow it. NumberField keeps typing to its expression characters this way.
    void setBaseInputFilter(std::function<bool(char32_t)> filter);
    /// Whether setInputKind chose a kind other than Password (a subclass's own default applies
    /// while it has not).
    bool inputKindSet() const { return kind_.has_value(); }
    /// Whether an IME composition is in progress (the keys then belong to the input method).
    bool composing() const { return !preedit_.empty(); }
    /// The touch hold (Widget): accepted while enabled and focusable() anywhere on the field but
    /// the room reservedInsets() keeps (a field that cannot take focus does not select by touch).
    bool acceptsTouchHold(Vec2 point) const override;
    /// Hides the touch selection (handles, caret handle, edit bar) at once, with no signal. A
    /// subclass that handles a press before the field calls it first.
    void dismissTouchSelection();
    /// The same for a key-down a subclass handles before the field: returns true when the key
    /// is Escape or Back and the edit bar was shown (the key is then consumed: return true).
    bool dismissTouchSelection(const KeyEvent& k);
    void touchHeld(const PointerEvent& e) override;
    /// Touch selection and the edit menu follow the field: windowChanged hides the selection and moves
    /// the overlay widgets of both along, and afterLayout re-places the handles and the edit bar, and
    /// commits what a lost focus left. A subclass that overrides either calls
    /// TextField::windowChanged(old) or TextField::afterLayout() (not Widget's), or loses them.
    void windowChanged(Window* old) override;
    void afterLayout() override;
    /// The edit menu for the field itself, while it applies (see "Context menu" above), and nothing of
    /// its own for a touch hold, which selects. Otherwise Widget's answer.
    std::optional<Menu*> contextMenuFor(Widget& target, std::optional<Vec2> point) override;
    /// AccessRole TextField, named by label(), else the placeholder; the value text() with the
    /// selection (anchor, caret). A password field gives no value and no selection, only
    /// states.password. Focus focuses it; SetText replaces the whole text as Shortcut+A then a
    /// paste of it would (one undo step, changed; empty text clears the field) and commits it (no
    /// `submitted`); SetSelection calls setSelection(start, end), clamped to the text. ShowMenu,
    /// while the edit menu applies, focuses the field, keeping its selection, and opens the menu at
    /// the caret. No Activate.
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    /// Text drops (see "Drag and drop" above). With a DropHandler set on the field, they are
    /// Widget's: the handler alone answers. A subclass that overrides these calls
    /// the TextField versions, or loses text drops.
    ///@{
    DropAction dragOver(const DragEvent& e) override;
    void dragLeave() override;
    bool drop(const DragEvent& e, DropAction action) override;
    ///@}
    /// The app's Edit menu (Window::performEdit): what the edit menu has enabled, and what its items do.
    ///@{
    bool performEditAction(EditAction action) override;
    bool canPerformEditAction(EditAction action) const override;
    ///@}
    /// @cond WB_INTERNAL
    /// An edit command that came from no key (the edit menu, the touch bar, the app) changed the text:
    /// a subclass does what it does after a key that edits.
    virtual void internalCommandEdited() {}
    /// Whether the focus is in a popup anchored at the field, such as its edit menu: the user is still
    /// at the field, and what its lost focus owes waits. Then afterLayout() runs again when the focus
    /// moves or the popup closes.
    bool internalFocusHeld();
    /// @endcond

private:
    /// @cond WB_INTERNAL
    /// How the text is read (a DateField's format, a NumberField's decimal separator), for a
    /// subclass whose text is read as the region writes it. Text keeps the form it was typed in, and
    /// so does each undo step; text that replaces all of it is read in the form of now.
    virtual std::string internalTextForm() const { return {}; }
    virtual std::string internalTextFormNow() const { return {}; }
    /// Reads the text, and filters what is typed, in `form` from now on. No user code; the text stays.
    virtual void internalSetTextForm(const std::string& form) { (void)form; }
    /// Ends the user's edit, for Enter, a lost focus and the accessibility SetText: emits `committed` when
    /// the text is an edit. User code, which may destroy the field. A subclass with rules of its own for
    /// what it commits overrides it, and emits through emitCommitted().
    virtual void internalCommitText();
    /// @endcond
    struct FormChange;  ///< the form of an edit not accepted yet, text_field.cpp
    struct TouchHost;  ///< the touch selection's host (detail::TouchSelectionHost), text_field.cpp
    struct Snapshot {
        std::string text;
        std::size_t anchor, caret;
        bool caretAfter;
        std::string form;  ///< internalTextForm() of the text
    };
    enum class EditKind { Idle, Typing, Other };

    /// Caret stops for the current text, cached per (provider, text, family, size, scale).
    const std::vector<CaretStop>& stops() const;
    /// The text as shown: text_, with the selection replaced by the preedit while composing.
    std::string displayText() const;
    /// Caret stops for displayText() (stops() while not composing). In password mode they are where
    /// those of the masked string are (one bullet per stop).
    const std::vector<CaretStop>& displayStops() const;
    /// Fills stops for `shown` (the real string) from the provider, falling back to code points
    /// when the provider breaks the contract; in password mode, puts them where the
    /// masked string's are.
    void computeStops(std::vector<CaretStop>& out, std::string_view shown) const;
    /// The string painted for displayText(): itself, or one bullet per stop in password mode.
    std::string paintedText() const;
    /// The caret's x in displayText() (inside the preedit while composing).
    float caretDisplayX() const;
    /// Clears the preedit (a no-op without one).
    void clearPreedit();
    /// With a preedit: tells the platform to drop the composition (PlatformBackend::
    /// clearComposition, a throw swallowed), then clears the preedit.
    void abandonComposition();
    /// The index of the stop at byte b (b must be a stop), or of the last stop before it.
    std::size_t stopIndex(std::size_t byte) const;
    /// The options the field's one line is measured, shaped and hit-tested with.
    TextOptions lineOptions() const;
    /// Whether the text as it is without a preedit is mixed (detail::isMixed), kept with stops().
    bool mixed() const;
    /// Where the caret stands: caret_ and the side of it.
    detail::CaretPlace caretPlace() const;
    /// Where the caret's or the anchor's end of the selection stands, beside the selected text; the
    /// caret's place without a selection.
    detail::CaretPlace endPlace(bool caretEnd) const;
    /// Whether two places are one offset at one x.
    bool samePlace(detail::CaretPlace a, detail::CaretPlace b) const;
    /// The selection's boxes, as [left, right) from the text's left edge (kept in boxes_).
    const std::vector<std::pair<float, float>>& selectedBoxes() const;
    std::size_t snapBack(std::size_t byte) const;
    std::size_t snapForward(std::size_t byte) const;
    /// The side of the box a text that fits stands at, on screen: Start is the left.
    Align sideOfText() const;
    /// How far from the left of a box `boxWidth` wide a line `width` wide stands (0 when it does not fit).
    float alignShift(float boxWidth, float width) const;
    /// Where the 0 of the line shown is, from the left of `content` (contentBox()): the alignment and
    /// the scroll.
    float textShift(const Rect& content) const;
    /// The room kept free for the caret after the line's right end. Text at the left has it; elsewhere the
    /// line may end at the box's right edge, and a caret there is drawn over its last unit (insideRight).
    float caretRoom() const;
    /// `x` for a caret `width` wide in a box that ends at `right`, moved left where the line has no
    /// caretRoom(). In any unit.
    float insideRight(float x, float right, float width) const;
    /// Whether the paragraph shown, the preedit included, starts at the line's right end.
    bool paragraphFromRight() const;
    /// The same as a window x. All that goes between a place on screen and one in the line goes by it.
    float textX() const;
    /// The place nearest to window x.
    detail::CaretPlace placeAtX(float x) const;
    std::size_t wordLeft(std::size_t byte) const;
    std::size_t wordRight(std::size_t byte) const;
    void selectWordAt(detail::CaretPlace p);
    /// The run of one class around the cluster `p` is at an edge of (at the end, the last one), as
    /// stops [lo, hi] (selectWordAt's word).
    std::pair<std::size_t, std::size_t> wordAt(detail::CaretPlace p) const;
    /// Sets the selection without hiding the touch selection (setSelection's body). `after`: the
    /// caret's side (detail::CaretPlace), without it with the selected text.
    void select(std::size_t anchor, std::size_t caret, std::optional<bool> after = std::nullopt);
    float scale() const;
    float lineHeight() const;

    /// Moves the caret (keeping the anchor when extending), ends the typing run and restarts the
    /// blink.
    void moveCaret(detail::CaretPlace to, bool extend);
    /// Replaces the selection with `insert` (already clean), recording undo as `kind`, then emits
    /// changed. Returns false when nothing changed. A user edit: the gate runs first. `composed`: an
    /// input method's result, whose form is that of the composition's start.
    bool replaceSelection(std::string_view insert, EditKind kind, bool composed = false);
    /// The edit gate (filter, max length, validator) for replacing [a, b) with `insert`, which a
    /// trim cuts down.
    detail::GateResult gate(std::size_t a, std::size_t b, std::string& insert) const;
    /// The same for several replacements of text_ (sorted, not overlapping).
    detail::GateResult gateEdits(std::vector<detail::GateEdit>& edits) const;
    /// Rebuilds gateFilter_ from baseFilter_ and filter_.
    void combineFilters();
    /// `form`: the text's, when it has changed for the edit already.
    void pushUndo(EditKind kind, std::string form);
    void pushUndo(EditKind kind) { pushUndo(kind, internalTextForm()); }
    void restore(const Snapshot& s);
    /// What the shortcut keys do: Z and Shift+Z, C, X and V.
    void undoText();
    void redoText();
    void copyText();
    void cutText();
    void pasteText();
    /// One of them, or Select All, for the edit menu, the touch bar and the public commands. User code
    /// runs; the field outlives the call. Whether it did anything.
    bool runCommand(EditAction action);
    bool barActs_ = false;  ///< the touch edit bar runs the action: its handles stay
    /// Whether the keys would reach the field's edit commands.
    bool takesCommands() const;
    struct MenuState;  ///< the edit menu, and what waits for a popup, text_field.cpp
    MenuState& menuState();
    /// Whether the edit menu opens for the field (in place of the ancestors' menus).
    bool editMenuApplies() const;
    /// The edit menu's aboutToOpen: fills it.
    void fillEditMenu(Widget& target);
    /// Opens the edit menu below the caret, as the keyboard does. False when it does not apply.
    bool openEditMenuAtCaret();
    /// A secondary press at window x: the focus, and the caret unless it is on the selection.
    void contextPress(float x);
    /// The accessibility SetText: selects all and replaces it with `text` (cleaned) as a paste.
    void replaceAllAsPaste(std::string_view text);
    /// Scrolls to keep display x visible (ensureCaretVisible for the caret's x).
    void ensureVisible(float x);
    /// ensureCaretVisible after typing. Letters that read against the paragraph push the line away from its
    /// start, so the ones just typed are brought into view too.
    void ensureTypedVisible();
    /// The touch selection, created at its first use.
    detail::TouchSelection& touchSelection();
    /// Hides the handles, the caret handle and the bar (no signal; a no-op before the first use).
    void hideTouchSelection();
    /// Whether the touch selection shows anything (a handle, the caret handle or the bar).
    bool touchSelectionShown() const;
    /// A tap placed the caret: the caret handle shows (Teardrop mode, focused and enabled).
    void showCaretHandle();
    /// The drag after a hold: extends by words from the held word (or moves the caret).
    void holdDragTo(float x);
    /// The hold's finger lifted or left: what the drag left shows, then stopHoldDrag().
    void endHoldDrag();
    /// Ends the hold's drag where it is (no show); the one place holdDrag_ is cleared.
    void stopHoldDrag();
    void emitChanged();
    /// Sets inEdit_ for the time a signal is emitted. A handler may throw, or destroy the field.
    class EmitScope {
    public:
        EmitScope(TextField& field, bool inEdit)
            : field_(field), alive_(field.alive_), before_(std::exchange(field.inEdit_, inEdit)) {}
        ~EmitScope() {
            if (!alive_.expired()) field_.inEdit_ = before_;
        }
        EmitScope(const EmitScope&) = delete;
        EmitScope& operator=(const EmitScope&) = delete;

    private:
        TextField& field_;
        std::weak_ptr<int> alive_;
        bool before_;
    };
    /// Makes the text the baseline, then emits `committed`. The field may be gone after it.
    void emitCommitted();
    /// afterLayout() commits the text, unless the field has the focus by then.
    void oweCommit();
    /// UiFeedback::Error, then `rejected` (the caller's dispatch scope keeps this alive).
    void emitRejected();
    void ensureCaretVisible();
    void restartBlink();
    void stopBlink();
    bool handleKey(const KeyEvent& k);
    bool handlePointer(const PointerEvent& p);
    /// The drag and drop state, created at its first use.
    detail::TextDragState& dragState();
    /// Whether window x is over the selection (a press there may drag it).
    bool overSelection(float x) const;
    /// A Move of this field's drag to another widget: deletes the dragged range as one undo step
    /// (nothing when the text changed meanwhile).
    void dragMovedOut();
    /// Drops: `in` (clean) inserted at stop `at`, or this field's own dragged range moved there.
    bool dropInsert(std::size_t at, std::string in);
    bool dropMove(std::size_t at);
    /// Clears the drop caret.
    void clearDropCaret();

    std::string text_;
    std::string placeholder_;
    std::string baseline_;     ///< the text at the last `committed`, or setText outside the user's edit
    bool inEdit_ = false;      ///< setText is part of the user's edit (in `changed`, and `rejected` with one)
    bool commitOwed_ = false;  ///< oweCommit()
    bool password_ = false;
    bool readOnly_ = false;
    TextDirection direction_ = TextDirection::Auto;
    std::optional<TextInputKind> kind_;  ///< unset: Text (a subclass picks its own)
    Capitalization capitalization_ = Capitalization::Default;
    bool autocorrect_ = true;
    std::optional<ReturnKey> returnKey_;
    ReturnAction returnAction_ = ReturnAction::Submit;
    /// Expires with the field: Enter checks it after the committed and the submitted handlers.
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
    std::size_t maxLength_ = 0;
    std::function<bool(char32_t)> filter_;
    std::function<bool(char32_t)> baseFilter_;
    std::function<bool(char32_t)> gateFilter_;  // baseFilter_ and filter_ together, for the gate
    std::function<bool(std::string_view)> validator_;
    std::size_t caret_ = 0, anchor_ = 0;
    bool caretAfter_ = true;  ///< the caret's side where the direction changes (detail::CaretPlace)
    mutable std::vector<std::pair<float, float>> boxes_;  ///< scratch, so that painting allocates nothing
    float scroll_ = 0;              ///< how far the paragraph's start is out of the box
    bool scrollFromRight_ = false;  ///< scroll_ is for a paragraph that starts at the right
    float caretInBox_ = 0;          ///< the caret's x in the box after the last scroll
    Align textAlign_ = Align::Start;

    std::vector<Snapshot> undo_, redo_;
    EditKind lastEdit_ = EditKind::Idle;
    /// An empty TextEditingEvent ended a composition (imeEnded_, set by that event), so a
    /// TextInputEvent in the next event is its commit (imeJustEnded_, set for that event).
    bool imeEnded_ = false, imeJustEnded_ = false;

    struct StopCache {
        const FontProvider* provider = nullptr;
        std::uint64_t textRevision = 0;
        std::string family;
        int weight = 400;
        bool italic = false;
        float letterSpacing = 0;
        float size = 0, scale = 0;
        bool password = false;
        bool valid = false;
        bool mixed = false;  ///< the caret goes by places on screen (detail::isMixed)
        bool fromRight = false;  ///< the paragraph starts at the line's right end
        std::vector<CaretStop> stops;
    };
    mutable StopCache cache_;
    std::uint64_t textRevision_ = 1;

    /// The IME composition in progress (empty: none), and the caret in it as a byte offset.
    std::string preedit_;
    std::size_t preeditCursor_ = 0;
    /// The form its result has when it replaces the whole text: the one of the composition's start.
    std::string preeditForm_;
    /// internalTextFormNow() when it ended. Another one now: what comes next is new text, not its result.
    std::string preeditEndForm_;
    /// displayStops()' cache while composing, keyed on the display string itself.
    struct DisplayCache {
        const FontProvider* provider = nullptr;
        std::string text, family;
        int weight = 400;
        bool italic = false;
        float letterSpacing = 0;
        float size = 0, scale = 0;
        bool password = false;
        bool valid = false;
        bool mixed = false;  ///< the caret goes by places on screen (detail::isMixed)
        bool fromRight = false;  ///< the paragraph starts at the line's right end
        std::vector<CaretStop> stops;
    };
    mutable DisplayCache displayCache_;

    TimerId blinkTimer_ = TimerId::Invalid;
    bool caretOn_ = true;

    /// The drag in progress (mouse or pen: selects; touch: moves the caret).
    bool dragging_ = false;
    PointerType dragType_ = PointerType::Mouse;
    std::uint64_t dragId_ = 0;
    /// Ruling N4: set by focusChanged(true) only while focus is not visible (focus given by a
    /// pointer Down, or programmatically then), read and cleared by the next pointer Down, and
    /// cleared by any other event and by blur.
    bool focusedByThisDown_ = false;
    /// The last primary mouse or pen press here (unset by blur), for a double click in this field.
    struct LastPress {
        Vec2 pos;
        int clicks;  ///< PointerEvent::clicks: the next press goes on from it when it has one more
        int run;     ///< counted in this field, near each other
        bool all = false;  ///< it selected all (a NumberField's focusing click), and so does the next
    };
    std::optional<LastPress> lastPress_;
    /// Counts the press in lastPress_ and gives its record.
    const LastPress& countPress(const PointerEvent& p);
    /// The press at `pos` with this count was a click that focused the field and selected all: a
    /// double click that goes on from it selects all again.
    void pressSelectedAll(Vec2 pos, int clicks) { lastPress_ = LastPress{pos, clicks, 1, true}; }
    friend class NumberField;
    friend class ComboBox;
    /// A touch whose Down focused the field: the caret goes where it lifts (cleared by Cancel).
    bool tapPending_ = false;
    PointerType tapType_ = PointerType::Touch;
    std::uint64_t tapId_ = 0;
    /// The caret, and whether there was a selection, before the last touch Down on the already
    /// focused field moved the caret (a Lollipop hold on the caret drags it); unset (-1) after a
    /// Down that focused the field, a hold and a blur.
    std::size_t touchDownCaret_ = static_cast<std::size_t>(-1);
    bool touchDownSelection_ = false, touchDownAfter_ = false;
    /// The finger a touch hold gave the field (touchHeld) until its Up or Cancel: its drag extends
    /// the selection by words from the held word [holdLo_, holdHi_], or moves the caret
    /// (holdCaret_). holdMoved_: it has moved past the touch slop from holdPos_.
    bool holdDrag_ = false, holdMoved_ = false, holdCaret_ = false;
    std::uint64_t holdId_ = 0;
    Vec2 holdPos_{};
    std::size_t holdLo_ = 0, holdHi_ = 0;
    /// The touch selection's host and controller, created at the first use. The controller is
    /// declared last, so it is destroyed first, while the host and the state it reads are alive.
    std::unique_ptr<TouchHost> touchHost_;
    std::unique_ptr<detail::TouchSelection> touchSel_;
    /// Text drag and drop: the state (created at the first press or drag over the field), the
    /// dragged range [dragLo_, dragHi_) while this field's drag runs, the drop caret, the switch.
    std::unique_ptr<detail::TextDragState> drag_;
    std::size_t dragLo_ = 0, dragHi_ = 0;
    std::optional<std::size_t> dropAt_;
    bool dropAfter_ = false;  ///< the drop caret's side (detail::CaretPlace)
    bool dropEnabled_ = true;
    bool editMenuOn_ = true;
    /// Created at the first menu, or the first time a popup at the field takes the focus.
    std::unique_ptr<MenuState> menuState_;
};

/// @}

}  // namespace wb
