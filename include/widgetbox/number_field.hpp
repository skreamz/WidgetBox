#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "widgetbox/backend.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

/// @cond WB_INTERNAL
namespace detail {
struct NumberText;  // the text as an entry or a value (src/core/number_text.hpp)
}  // namespace detail
/// @endcond

/// @addtogroup editor
/// @{

/// A TextField showing a number (typeName "NumberField", Role::TextField), scrubbed by dragging
/// it or a DragLabel, Unity-style. Nothing depends on the C locale. The text shows the decimal
/// separator of Context::region(); typed text may use it, a '.' or a ',', each a decimal point in
/// every region. No group separators are shown. A region that changes while the field shows
/// rewrites the text and nothing else: value() stays, no signal is emitted, and a typed entry, a
/// composition and the selection are kept (an entry also reads the separator it was typed with, until
/// it is replaced as a whole; undo brings it back with its separator).
///
/// Value: a double, always finite and inside [minimum(), maximum()] (default unbounded).
/// setInteger(true) rounds every value to an integer (halves away from zero) and clamps the range
/// to +-2^53. setStep(s) (default 0: none) snaps values to minimum + k * s when the minimum is
/// finite, else to k * s. A value at or past a bound becomes that bound (so a maximum off the
/// step grid is reachable; for an integer field the nearest integer inside it); any other value
/// is rounded, then snapped, then clamped. setDecimals(n) (default 3, clamped to [0, 9]; 0 for an
/// integer field) is how many decimals the text shows, trailing zeros trimmed (values of 1e15 and
/// more show as m.mmmmme+N). setValue, setRange, setStep, setInteger and setDecimals emit nothing.
///
/// Text: the formatted value, and around it a prefix (setPrefix, e.g. "X") and a suffix (setSuffix,
/// e.g. "px"), drawn inside the field where the layout starts and where it ends, in the parts "prefix"
/// and "suffix" (built-in: textMuted, 6 between each and the text box), in room the text box leaves
/// for them (TextField::reservedInsets). They show while mixed and while typing too, and are no part
/// of text(): they can't be selected, copied or typed over. A press on them acts as anywhere on the
/// field, but a touch hold on them selects nothing. A field too narrow for them cuts them at its
/// bounds. While mixed (setMixed(true): several objects with different values, for multi-object
/// editing) the text is empty and the placeholder is an em dash (U+2014); setValue clears mixed.
/// With a finite minimum and maximum (as set: an integer field's +-2^53 does not count), the part
/// "fill" (built-in: the theme's primary at alpha 0x33) fills the value's fraction of the text box
/// under the text, from the side where the layout starts (Blender's slider look); nothing while
/// mixed. The number itself always reads left to right.
///
/// Edit sessions: every gesture is reported as editBegun, any number of valueChanged, then
/// editEnded(committed), so an inspector makes one undo entry of it. Every signal is emitted after
/// the field's state is updated; editing() is true while a session is open. An exception from a
/// handler propagates and leaves the session open (the value as set); it ends once, later:
/// - a scrub at its release (committed), Escape (restored, uncommitted) or endScrub;
/// - a typed or key session at the next Escape (the value before it restored, valueChanged,
///   editEnded(false); consumed), pointer release on the field, blur (from afterLayout()), new
///   session or scrub (each committed).
/// While a press (the field's own, or a DragLabel's) scrubs or may scrub, it owns the gesture:
/// another pointer's Down is ignored and does not replace it (during a scrub driven from elsewhere
/// that includes a press on the field itself).
///
/// Scrubbing (while the field is not focused):
/// - A mouse or pen press does not focus it (focusOnPress() is false unless read-only) and the
///   cursor is ResizeH.
///   Moving more than kDragThreshold (drag_drop.hpp) horizontally from the press starts a
///   session (editBegun); the value then follows start + dx * speed * mult, where dx is the
///   horizontal travel since the press in layout units, accumulated move by move with the
///   multiplier of each (10 with Shift, 0.1 with Alt), rounded, snapped and clamped; each change
///   emits valueChanged. The release ends it with editEnded(true). A release without scrubbing
///   focuses the field and selects all (typing), and a double click leaves all selected. In the
///   focused or read-only field a double click selects the word under it, as on a TextField.
/// - speed: dragSpeed() when set (> 0), else step * 0.25 with a step, else (max - min) / 400 for
///   a finite range (as set), else max(|start|, 1) * 0.01, per layout unit.
/// - Escape (cancelPointerGesture) restores the start value (valueChanged(start) when it
///   differs), ends with editEnded(false) and is consumed; the rest of that press does nothing.
/// - Touch: a Down is never consumed. A Move whose horizontal travel passes kDragThreshold while
///   exceeding its vertical travel scrubs, and the Moves are consumed from then on; otherwise
///   they are not, so an enclosing ScrollArea pans (and takes the pointer). A tap focuses the
///   field for typing. A touch hold selects text (TextField) only while the field is focused;
///   unfocused, a hold arms nothing, so a hold then a drag scrubs as any touch drag does.
/// - The pointer is captured, so leaving the window keeps working; it is never warped (no
///   endless scrubbing). A capture the window drops (the field hidden, disabled, moved to another
///   window) keeps the value reached and owes editEnded(true), emitted from afterLayout() (nothing
///   when the field is being destroyed). A Cancel ends the session as committed at once.
/// - beginScrub, scrubBy and endScrub are public, so a host can scrub from its own handles (a
///   DragLabel uses them). Scrubs start from value(), discard a typed entry and clear mixed.
///
/// Typing (while focused, it is a TextField):
/// - Enter, Tab-away and blur commit: the text is evaluated (an expression: + - * /, parentheses,
///   one sign per operand); a result is rounded, snapped and clamped, and when it differs from
///   the value (or the field is mixed) it is one session: editBegun, valueChanged, editEnded(true).
///   TextField::committed follows it, with the text then shown; nothing else a NumberField does emits it.
///   Text that does not evaluate (an empty entry included) reverts to the formatted value (the
///   empty mixed display while mixed) with no signal. Enter commits before `submitted` fires (with
///   the new text). Blur commits from afterLayout() in the same update (focus changes run no
///   user code).
/// - Escape, while the text differs from the formatted value, reverts it and is consumed;
///   otherwise it bubbles (a dialog closes).
/// - Up and Down step by step() (1 without a step), PageUp and PageDown by ten of those, from
///   value() (a typed entry is discarded, mixed is cleared); each press that changes the value
///   is its own session. They are consumed; during a scrub (its DragLabel's or a host's) they do
///   nothing. While an IME composition runs, every key belongs to
///   it. The wheel is not used (it scrolls the inspector).
/// - setValue while an entry differs from the formatted value updates value() and keeps the
///   entry text; the commit compares against the new value. setText evaluates its text and, on
///   success, applies it as setValue; otherwise it is ignored. That holds inside `changed` and `rejected` too: an
///   entry whose own value a handler sets there has nothing left to commit.
///
/// Input rules: typing is limited to the characters the expression reader takes (digits, '.',
/// ',', the region's decimal separator, + - * /, parentheses, spaces, and e or E for an
/// exponent). Any other typed character is
/// refused, and a paste keeps only those characters; either way `rejected` fires. The app's own
/// setInputFilter narrows this (a character must pass both), and setMaxLength and setValidator
/// apply to typed and pasted text as on any TextField. The range is still enforced when the entry
/// is committed. The step keys, scrubbing and the accessibility Increment and Decrement set the
/// value directly and do not go through the text gate (the filter, max length and validator):
/// they produce in-range values only.
///
/// Read-only (setReadOnly): no user path changes the value. Scrubbing (the field's own or a
/// DragLabel's), the step keys (which then bubble), the accessibility Increment and Decrement
/// and typing do nothing, and an entry typed before is dropped at its commit. A press focuses
/// the field as on a TextField, so selecting and copying work. setValue still applies.
///
/// Cursor: ResizeH while not focused, IBeam while focused or read-only. measure() is
/// kNumberContentWidth plus the room for the prefix and the suffix and the padding wide, one line high.
class NumberField : public TextField {
public:
    static constexpr float kNumberContentWidth = 64;

    explicit NumberField(double value = 0);

    /// NaN is ignored. Rounds, snaps and clamps; clears mixed; emits nothing and ends no session.
    NumberField& setValue(double v);
    double value() const { return value_; }
    /// NaN leaves that side unbounded; a reversed range is swapped. Re-clamps the value without
    /// emitting. An integer field's effective range is clamped to +-2^53. A focused field sends
    /// the platform its new textInputOptions() at once.
    NumberField& setRange(double min, double max);
    double minimum() const;
    double maximum() const;
    /// A step <= 0 (or not finite) means none. Re-snaps the value without emitting.
    NumberField& setStep(double s);
    double step() const { return step_; }
    /// Integer mode, and the decimals the text shows (see Value in the class description).
    ///@{
    NumberField& setInteger(bool on);
    bool integer() const { return integer_; }
    NumberField& setDecimals(int n);
    int decimals() const { return integer_ ? 0 : decimals_; }
    ///@}
    /// Value change per layout unit of a scrub (0, the default: the rule in the class comment).
    NumberField& setDragSpeed(double s);
    double dragSpeed() const { return dragSpeed_; }
    /// A short text drawn inside the field at its start: the left, or the right in a right-to-left layout
    /// (see Text in the class description).
    ///@{
    NumberField& setPrefix(std::string p);
    const std::string& prefix() const { return prefix_; }
    ///@}
    /// A short text drawn inside the field at its end, such as a unit: the right, or the left in a
    /// right-to-left layout (see Text in the class description). Screen readers hear it at the start of
    /// the description, as the value is the text that is edited.
    ///@{
    NumberField& setSuffix(std::string s);
    const std::string& suffix() const { return suffix_; }
    ///@}
    /// Whether the field stands for several different values, shown as an em dash (see Text in
    /// the class description).
    ///@{
    NumberField& setMixed(bool on);
    bool mixed() const { return mixed_; }
    ///@}
    /// Whether an edit session is open (editBegun emitted, editEnded not yet).
    bool editing() const { return scrubbing_ || keySession_ || endOwed_; }

    /// A scrub driven from elsewhere. beginScrub opens a session (editBegun) starting from
    /// value(); scrubBy moves it by dxLayout layout units with mods' multiplier (Shift 10, Alt
    /// 0.1); endScrub(true) ends it, endScrub(false) restores the start value first. Each is a
    /// no-op when it does not apply (scrubBy and endScrub with no scrub open, beginScrub with one).
    void beginScrub();
    void scrubBy(float dxLayout, Modifiers mods);
    void endScrub(bool commit);

    /// Evaluates text; on success applies it as setValue, otherwise ignores it. Emits nothing.
    /// It hides TextField::setText, which is not virtual: call it through a NumberField (a call
    /// through a TextField& sets the text unevaluated, as a typed entry).
    NumberField& setText(std::string text);
    /// Shown while the text is empty and the field is not mixed (mixed shows the dash).
    NumberField& setPlaceholder(std::string text);
    /// TextField's selection helpers, returning this type for fluent chains.
    ///@{
    NumberField& setSelection(std::size_t anchor, std::size_t caret) {
        TextField::setSelection(anchor, caret);
        return *this;
    }
    NumberField& selectAll() { TextField::selectAll(); return *this; }
    ///@}
    /// Widget::setTooltip, returning this type for fluent chains.
    NumberField& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    NumberField& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    NumberField& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    /// Connects fn to TextField::changed.
    NumberField& onChange(std::function<void(const std::string&)> fn) {
        changed.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to TextField::committed: a typed entry changed the value (after editEnded).
    NumberField& onCommit(std::function<void(const std::string&)> fn) {
        committed.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to TextField::submitted.
    NumberField& onSubmit(std::function<void(const std::string&)> fn) {
        submitted.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to editBegun.
    NumberField& onEditBegun(std::function<void()> fn) {
        editBegun.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to valueChanged.
    NumberField& onValueChanged(std::function<void(double)> fn) {
        valueChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to editEnded.
    NumberField& onEditEnded(std::function<void(bool)> fn) {
        editEnded.connect(std::move(fn));
        return *this;
    }

    Size measure(Size available) override;
    bool handleEvent(const Event& e) override;
    PlatformBackend::Cursor cursor() const override;
    std::string_view typeName() const override { return "NumberField"; }
    /// TextField's options (setCapitalization, setAutocorrect, setReturnKey and the return
    /// action's hint, password mode), with autocorrect off by default and, while setInputKind has
    /// not chosen a kind, a numeric keypad (TextInputKind::Number) when the minimum is 0 or more,
    /// ordinary text when values may be negative, as a phone's numeric keypad may have no minus
    /// sign. Typed expressions (+ - * /) need a hardware keyboard or a negative range.
    TextInputOptions textInputOptions() const override;

    /// A session starts.
    Signal<> editBegun;
    /// The value changed during a session (scrub, commit, step, or Escape's restore).
    Signal<double> valueChanged;
    /// A session ends: committed, or cancelled (Escape) with the start value restored.
    Signal<bool> editEnded;

protected:
    void paintContent(Painter& p) override;
    void focusChanged(bool gained) override;
    void arrange(Rect r) override;
    void afterLayout() override;
    /// Shows the value with the region's decimal separator. A subclass that overrides it calls
    /// NumberField::stringsChanged().
    void stringsChanged() override;
    std::span<const std::string_view> styleParts() const override;
    Insets reservedInsets() const override;
    bool focusOnPress() const override { return readOnly(); }  // read-only: a press selects, as on a TextField
    bool cancelPointerGesture() override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    bool acceptsTouchHold(Vec2 point) const override { return hasFocus() && TextField::acceptsTouchHold(point); }
    /// AccessRole SpinButton, named by label(), else the placeholder; range {minimum, maximum,
    /// value, step}, the value the shown text, mixed while mixed(). The description is suffix(), then
    /// the usual one (the app's, else the invalid reason, else the tooltip). Increment and Decrement
    /// step as Up and Down do (one session each); SetText enters the text as a paste and commits
    /// it as Enter does (valueChanged when the value changes), but does not submit: `submitted`
    /// is not emitted (an app that acts on Enter does not act on a screen reader's SetText).
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;

private:
    friend class DragLabel;
    /// @cond WB_INTERNAL
    friend struct detail::NumberText;
    /// @endcond

    /// The field's own press (not focused when it began).
    struct Press {
        PointerType type;
        std::uint64_t id;
        Vec2 start;
        float lastX;
        int clicks;  ///< the Down's PointerEvent::clicks
        bool scrubbing = false;
        bool cancelled = false;  ///< Escape: the rest of the press does nothing
    };

    /// v rounded, snapped and clamped (finite in, finite out; NaN gives the current value).
    double normalize(double v) const;
    /// The text for the current value (empty while mixed).
    std::string formatted() const;
    /// Shows the formatted value, discarding a typed entry.
    void showValue();
    /// Shows the formatted value unless a typed entry differs from what was shown.
    void updateShown();
    void applyPlaceholder();
    /// Whether the text was written with another decimal separator than the region's.
    bool regionOutdated() const;
    /// Writes the text with the region's separator, unless it is an entry or being composed.
    void followRegion();
    /// @cond WB_INTERNAL
    std::string internalTextForm() const override;
    std::string internalTextFormNow() const override;
    void internalSetTextForm(const std::string& form) override;
    void internalCommitText() override { commitEntry(); }
    void internalDescribeInvalid(std::string& out, const std::string& reason) const override;
    void internalDescribeApp(std::string& out, const std::string& app) const override;
    /// @endcond
    /// The suffix, then `theirs` (once when they are the same). `out` is not `theirs`.
    void describeWith(std::string& out, const std::string& theirs) const;
    /// The room the prefix or suffix takes with its part's padding (0 when empty).
    float affixWidth(std::size_t part, const std::string& text) const;
    /// Draws the prefix or suffix in that room, cut at bounds() where the field is too narrow.
    void paintAffix(Painter& p, std::size_t part, const std::string& text) const;
    /// Takes the region's separator for shown_; an entry keeps the one it was typed with.
    void takePoint(bool entry);
    /// Opens a session that sets the value to v (already normalized): editBegun, valueChanged,
    /// editEnded(true). Clears mixed. With `step` (stepBy), UiFeedback::Step is emitted once the
    /// value is set, before valueChanged.
    void runSession(double v, bool step = false);
    /// A key session a throwing handler left open (not one that is emitting right now).
    bool keySessionStranded() const;
    /// Ends a stranded key session: editEnded(commit), restoring the value before it first when
    /// not committed (valueChanged).
    void endKeySession(bool commit);
    /// Evaluates the typed entry and applies it (Enter, blur). User code, which may destroy the field.
    void commitEntry();
    /// Up/Down/PageUp/PageDown.
    void stepBy(double delta);
    bool handleKey(const KeyEvent& k);
    bool handlePress(const PointerEvent& p);
    /// A scrub that lost its capture: closes it without user code and owes editEnded(true).
    void deferEnd();
    /// Sends the editEnded(true) that is owed, if one is. User code: false when it removed the field.
    bool payOwedEnd();
    /// The range as set by setRange, for the drag speed and the fill (not the integer clamp).
    bool rangeFinite() const;

    double value_ = 0;
    double min_ = -std::numeric_limits<double>::infinity();
    double max_ = std::numeric_limits<double>::infinity();
    double step_ = 0;
    bool integer_ = false;
    int decimals_ = 3;
    double dragSpeed_ = 0;
    std::string prefix_;
    std::string suffix_;
    std::string placeholder_;
    bool mixed_ = false;
    /// What the field last put in its text: a different text is a typed entry.
    std::string shown_;
    /// The decimal separator in shown_.
    std::string shownPoint_ = ".";
    /// The separator of an earlier region in a typed entry, which still reads it; else empty.
    std::string entryPoint_;

    bool scrubbing_ = false;
    double scrubStart_ = 0;
    double scrubOffset_ = 0;  ///< accumulated dx * speed * mult
    double scrubSpeed_ = 0;
    bool keySession_ = false;  ///< a typed or key session is open
    bool inSession_ = false;   ///< runSession is emitting
    double keyStart_ = 0;      ///< the value before the key session
    bool endOwed_ = false;     ///< editEnded(true), from afterLayout()
    std::optional<Press> press_;
};

/// A Label that scrubs a NumberField (typeName "DragLabel"): Unity's drag on the label. The
/// cursor is ResizeH while it has a target. A press-drag (mouse, pen, or a horizontal touch drag
/// as NumberField's) drives the target through beginScrub (once the drag passes kDragThreshold:
/// a click emits nothing), scrubBy and endScrub(true) on release; a click without dragging
/// focuses the target and selects all. Escape during its scrub (cancelPointerGesture) calls
/// endScrub(false) and is consumed. A dropped capture keeps the value reached, and the target
/// emits the owed editEnded(true) from its afterLayout(). The target is cleared when it is
/// destroyed (a scrub of it then ends with no signal); setTarget during a scrub ends that scrub,
/// committed. The built-in look is the Label's, primary while pressed.
class DragLabel : public Label {
public:
    explicit DragLabel(std::string text, NumberField* target = nullptr);
    ~DragLabel() override;

    /// The field this label scrubs (null: none). Setting it during a scrub ends that scrub,
    /// committed. It also names the field for screen readers (Widget::setLabeledBy(this)), unless
    /// the field has a label at this call (one that goes later is not replaced), and takes that
    /// link back from the field it leaves.
    ///@{
    DragLabel& setTarget(NumberField* target);
    NumberField* target() const { return targetGone_.connected() ? target_ : nullptr; }
    ///@}
    /// Label's setters, returning this type for fluent chains.
    ///@{
    DragLabel& setText(std::string t) { Label::setText(std::move(t)); return *this; }
    DragLabel& setWrap(bool on) { Label::setWrap(on); return *this; }
    DragLabel& setElide(bool on) { Label::setElide(on); return *this; }
    ///@}
    /// Widget::setTooltip, returning this type for fluent chains.
    DragLabel& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    DragLabel& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    DragLabel& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    bool handleEvent(const Event& e) override;
    PlatformBackend::Cursor cursor() const override;
    std::string_view typeName() const override { return "DragLabel"; }

protected:
    bool cancelPointerGesture() override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;

private:
    struct Press {
        PointerType type;
        std::uint64_t id;
        Vec2 start;
        float lastX;
        bool scrubbing = false;
        bool cancelled = false;
    };

    /// Read through target(): alive only while targetGone_ is connected. A field deleted without
    /// a teardown (in no window) emits no `destroyed`, but its signal takes the connection along.
    NumberField* target_ = nullptr;
    ScopedConnection targetGone_;
    std::optional<Press> press_;
};

/// @}

}  // namespace wb
