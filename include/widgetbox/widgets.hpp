#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <string>
#include <utility>
#include <vector>

#include "widgetbox/draw.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup widgets
/// @{

class ImageAsset;
class Popup;
struct RichText;
enum class TimerId : std::uint64_t;
namespace detail {
struct TextFit;
class DropdownItem;
}

/// A styled container: lays its children out as a Column inside its style's padding and
/// clips them to its bounds. Unlike the layout containers it is hit-test visible, so a card
/// blocks what is underneath it.
class Panel : public BoxLayout {
public:
    Panel() : BoxLayout(true) { setHitTestVisible(true); }
    /// The gap between children, in layout units. The padding is the style's.
    Panel& setSpacing(float s) { spacing_ = s; invalidateLayout(); return *this; }
    /// Where the children go when they do not fill the height (MainAlign). Default Start.
    ///@{
    Panel& setMainAlign(MainAlign a) { mainAlign_ = a; invalidateLayout(); return *this; }
    MainAlign mainAlign() const { return mainAlign_; }
    ///@}
    Size measure(Size available) override;
    void arrange(Rect r) override;
    /// Widget::setTooltip, returning this type for fluent chains.
    Panel& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    Panel& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    Panel& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    std::string_view typeName() const override { return "Panel"; }
    Role role() const override { return Role::Panel; }

protected:
    bool clipsChildren() const override { return true; }
};

/// Static text in the style's font and foreground colour (textColor()). Not focusable.
///
/// Rich text (setRichText) mixes styles and inline items in one label: each RichSpan takes from
/// the style whatever it does not set (font, weight, italic, size; its colour replaces only the
/// fill, so the style's text outline and shadow still apply), and wrapping, maxLines, elide and
/// alignment work across spans (FontProvider::shapeRunsFor). An InlinePrompt draws what a
/// ButtonPrompt for its button or key would show, as tall as its text's ascent (the font and
/// size of the span before it, else after it, else the style's), and relayouts the label when
/// the input family changes. An InlineImage draws its named texture in its box. Both sit on the
/// baseline. Underlines are drawn after the glyphs in the span's colour.
class Label : public Widget {
public:
    explicit Label(std::string text);
    ~Label() override;
    /// Relayouts and repaints when the text changes; does nothing when it equals text() (unless
    /// rich text is set, which it clears).
    Label& setText(std::string t);
    /// The text: with rich text set, its RichText::plainText() (what screen readers read), with the
    /// prompts' names from Context::strings.
    const std::string& text() const;
    /// Shows `text` instead of plain text (see the class doc); text() becomes its plainText().
    /// setText clears it. Relayouts and repaints; does nothing when it equals richText().
    Label& setRichText(RichText text);
    /// The rich text set by setRichText, or null when the label shows plain text.
    const RichText* richText() const;
    /// Wrap breaks lines at the content width; elide ends one overflowing line with an ellipsis.
    /// Wrap wins when both are set. Both default to off. With no room across (an available
    /// width no larger than its padding: LayoutParams::minContent measures so), wrapped text, plain
    /// or rich, puts one unbreakable piece per line and is as wide as its widest one
    /// (TextOptions::maxWidth).
    ///@{
    Label& setWrap(bool on);
    bool wrap() const { return wrap_; }
    Label& setElide(bool on);
    bool elide() const { return elide_; }
    ///@}
    /// At most `lines` lines (TextOptions::maxLines); 0, the default, is unlimited and a negative
    /// count is 0. With wrap on, the text stops after that many lines and the last ends in an
    /// ellipsis when text was cut. Without wrap, lines come from line breaks, and 1 behaves as
    /// setElide(true). Relayouts when it changes.
    Label& setMaxLines(int lines);
    /// The line limit set by setMaxLines (0: unlimited).
    int maxLines() const { return maxLines_; }
    /// Aligns the text within the content box: Start (the default), Center or End; Fill counts
    /// as Start. With wrap on, each line is aligned on its own by its glyphs' extent, so spaces
    /// at a line's ends do not count. Without wrap, the single line is aligned, elided or not.
    /// Alignment never changes the measured size; setting it repaints without a re-layout.
    /// Start is the side where the layout starts (Widget::layoutDirection), whatever the text's own
    /// direction is: the right side in a right-to-left layout. With Start, a line that does not fit
    /// shows the start of its paragraph: a left-to-right text is cut at the right, a Hebrew or Arabic one at
    /// the left. With Center it is cut at both sides, and with End at the side where the layout starts.
    Label& setTextAlign(Align a);
    /// The alignment as set by setTextAlign (Fill is kept as Fill); defaults to Align::Start.
    Align textAlign() const { return textAlign_; }
    /// The direction the text reads in. Auto, the default, takes each paragraph's from its first
    /// letter that has one. LeftToRight suits a file path or a code, whatever letters it holds. It
    /// orders the words of a line and puts an ellipsis at its end (the left one of a right-to-left
    /// line), but moves no line in the box: that is setTextAlign's. Relayouts when it changes.
    Label& setTextDirection(TextDirection d);
    /// The direction set by setTextDirection.
    TextDirection textDirection() const { return direction_; }
    /// Draws the text smaller when its content box is too small for it, down to a font size of `leastSize`
    /// (layout units, multiplied by Widget::fontFactor as the style's size is). 0, the default, a negative
    /// value or NaN turns it off, and a size that is not below the style's does nothing. measure() still
    /// asks for the full size, so a label shrinks only when it gets less room, or when the line limit or
    /// the width would cut its text; it has the full size again when there is room. The size goes down in
    /// steps of 0.5 to the largest one that fits: without wrap, every line within the width; with wrap, all
    /// lines within the height and maxLines(), and no word cut in two. Widths count in whole screen pixels,
    /// rounded up, as measure() gives them. What doesn't fit at the least size is cut, elided or wrapped as
    /// set. Rich text shrinks as a whole: every span, prompt and image by the same factor. Letter spacing
    /// and the text's outline and shadow keep their sizes.
    Label& setShrinkToFit(float leastSize);
    /// The least size set by setShrinkToFit (0: off).
    float shrinkToFit() const;
    /// Reserves width for a sample text (gap 41), as Counter::setReserveDigits does for digits:
    /// measure() is as wide as the wider of the text and `sample`, measured with the same style,
    /// font and options; the height stays the text's. A changing value ("1:05" then "12:40")
    /// keeps its width when the sample is its widest form ("00:00"). On a wrapped, elided or
    /// line-limited Label the sample is measured under the same width bound as the text (so it
    /// never asks for more than the available width). An empty sample clears it. Relayouts when
    /// it changes. Returns *this.
    Label& setReserveText(std::string sample);
    /// The sample set by setReserveText (empty: none).
    const std::string& reserveText() const { return reserve_; }
    /// Returns the border-box size: text size (widened to reserveText()) plus padding.
    Size measure(Size available) override;
    /// Widget::setTooltip, returning this type for fluent chains.
    Label& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    Label& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    Label& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    std::string_view typeName() const override { return "Label"; }
    Role role() const override { return Role::Label; }

protected:
    void paintContent(Painter& p) override;
    /// AccessRole Text, named by text().
    void describeAccessibility(AccessInfo& out) const override;
    /// The glyph color; defaults to style().foreground.
    virtual Color textColor() const;
    /// Follows the new Context's input family while the rich text holds prompts.
    void windowChanged(Window* old) override;

private:
    struct Rich;
    TextOptions textOptions(float width, bool bounded) const;
    mutable std::string text_;  ///< with rich text, what text() made last
    bool wrap_ = false;
    bool elide_ = false;
    Align textAlign_ = Align::Start;
    int maxLines_ = 0;
    TextDirection direction_ = TextDirection::Auto;
    std::unique_ptr<Rich> rich_;  ///< null while the label shows plain text
    std::string reserve_;         ///< setReserveText
    std::unique_ptr<detail::TextFit> fit_;  ///< setShrinkToFit; null while off
};

class ButtonGroup;

/// A clickable text button. It draws its own text in style().foreground. Children the user adds
/// (icons) are laid out from the start side before the text, 6 apart and vertically centred, each at its
/// preferred size; one child marked by setTrailing goes after the text. Laying a child out makes
/// it not hit-test visible, so a click on an icon lands on the Button. Only the direct children:
/// an icon's own hit-test visible descendants still take the click (make them not hit-test
/// visible, or use a leaf widget as the icon). Clicking, Enter, Space or gamepad A emits clicked.
///
/// Checkable (setCheckable(true)): the button holds a checked state (WidgetState::Checked, which
/// the `:checked` theme rules style) that a user activation flips, emitting toggled and then
/// clicked. In an exclusive ButtonGroup (button_group.hpp) activating the checked button leaves it
/// checked and emits only clicked.
class Button : public Widget {
public:
    explicit Button(std::string text);
    /// Leaves its ButtonGroup, if any (the group forgets it; no signal).
    ~Button() override;
    /// Connects fn to clicked.
    Button& onClick(std::function<void()> fn);
    /// Connects fn to toggled.
    Button& onToggle(std::function<void(bool)> fn) { toggled.connect(std::move(fn)); return *this; }
    /// Relayouts and repaints when the text changes; does nothing when it equals text().
    Button& setText(std::string t);
    const std::string& text() const { return text_; }
    /// The children's widths, 6 between items, the text width and the padding; the height is the
    /// tallest of the children and the text, plus the padding.
    Size measure(Size available) override;
    /// Lays the children out in child order (trailing() last, after the text), 6 apart and
    /// centred vertically, as one group placed in the content box by contentAlign(). A group
    /// wider than the content box starts at its starting edge and the text elides, or shrinks first
    /// (setShrinkToFit). In a right-to-left layout all of it is reflected.
    void arrange(Rect r) override;
    /// Where the icon-and-text group sits in the content box: Start (the default, flush with
    /// the side where the layout starts), Center or End; Fill counts as Start. A shifted group starts on
    /// a whole layout unit, rounded towards the start. The measured size does not change.
    /// Relayouts when it changes.
    Button& setContentAlign(Align a);
    /// The alignment set by setContentAlign; Align::Start by default.
    Align contentAlign() const { return contentAlign_; }
    /// Draws the text smaller when the room that the children leave is too narrow for it, down to a font size
    /// of `leastSize` (layout units, multiplied by Widget::fontFactor as the style's size is). 0, the default,
    /// a negative value or NaN turns it off, and a size that is not below the style's does nothing. measure()
    /// still asks for the full size. The size goes down in steps of 0.5 to the largest one that fits the width
    /// (in whole screen pixels, rounded up, as measure() gives it); at the least size the text elides.
    /// The children keep their sizes, and the group of them and the smaller text is placed by contentAlign().
    /// Relayouts when it changes.
    Button& setShrinkToFit(float leastSize);
    /// The least size set by setShrinkToFit (0: off).
    float shrinkToFit() const;
    /// Marks one child to be laid out after the text (a chevron, a shortcut badge); the other
    /// children stay before it. Null clears the mark; a widget that is not a child of this
    /// button is ignored. The mark clears itself when the child leaves the button (removed or
    /// moved). The accessible name is unchanged. Relayouts when it changes.
    Button& setTrailing(Widget* child);
    /// The child marked by setTrailing, or null.
    Widget* trailing() const { return trailing_; }
    /// Makes the button hold a checked state that activations flip. setCheckable(false) unchecks
    /// it and takes it out of its ButtonGroup, both silently. False by default.
    Button& setCheckable(bool on);
    /// Whether setCheckable(true) is in effect (ButtonGroup::add sets it too).
    bool checkable() const { return checkable_; }
    /// Sets the checked state of a checkable button (ignored on one that is not); emits no
    /// toggled. In a ButtonGroup a change goes through the group: checking a button of an
    /// exclusive group unchecks the others, and the group emits checkedChanged.
    Button& setChecked(bool on);
    /// Whether the Checked state is set (only a checkable button sets it).
    bool checked() const { return state().has(WidgetState::Checked); }
    /// Widget::setTooltip, returning this type for fluent chains.
    Button& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    Button& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    Button& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    std::string_view typeName() const override { return "Button"; }
    Role role() const override { return Role::Button; }
    bool focusable() const override { return true; }

    Signal<> clicked;
    /// Fires with the new value when the user flips a checkable button (a click, Enter, Space,
    /// gamepad A or the accessibility Activate), before clicked, and with false on the buttons
    /// an exclusive group unchecks for that activation (before the activated button's); never
    /// from setChecked.
    Signal<bool> toggled;

protected:
    /// A checkable button flips its state first, unless it is the checked button of an exclusive
    /// group: toggled(false) on the buttons its group unchecked, its own toggled, then the
    /// group's checkedChanged; then clicked. Once this button awaits removal it emits nothing
    /// more; a destroyed group ends the group's part.
    void activate() override;
    void paintContent(Painter& p) override;
    /// Named by label(), else text(); a checkable button is checkable (and checked when it is);
    /// Activate runs activate(), as a click does (Widget's default).
    void describeAccessibility(AccessInfo& out) const override;
    /// Clears trailing() when that child leaves.
    void childDetached(Widget& child) override;

private:
    friend class ButtonGroup;
    std::string text_;
    Rect textBox_{};  ///< where the text is drawn, relative to bounds()' origin; set by arrange
    Widget* trailing_ = nullptr;
    ButtonGroup* group_ = nullptr;  ///< set and cleared by ButtonGroup
    Align contentAlign_ = Align::Start;
    bool checkable_ = false;
    std::unique_ptr<detail::TextFit> fit_;  ///< setShrinkToFit; null while off
};

namespace detail {
// Shared by Checkbox, Radio and Switch: a box (a 16x16 indicator, the part "indicator"; a Switch's
// track), an 8 gap, then the text drawn by the widget in style().foreground.
class Toggle : public Widget {
public:
    bool checked() const { return state().has(WidgetState::Checked); }
    const std::string& text() const { return text_; }
    // See the subclasses' setWrap.
    bool wrap() const { return wrap_; }
    // {16 + 8 + text width, max(16, text height)} plus the padding.
    Size measure(Size available) override;
    bool focusable() const override { return true; }

    // Fires with the new value when the user toggles it (not from setChecked).
    Signal<bool> toggled;

protected:
    explicit Toggle(std::string text) : text_(std::move(text)) {}
    void setTextImpl(std::string t);
    void setWrapImpl(bool on);
    // What measure() returns for a box of this size.
    Size measureWith(Size box, Size available) const;
    // Where a box of this size is drawn, in the coordinates of bounds(): beside the first line.
    Rect boxRect(Size box) const;
    // Draws the text beside a box of this size.
    void paintTextBeside(Painter& p, Size box);
    void paintContent(Painter& p) override;
    // Named by text() (label() wins), checkable; Activate toggles as Space does.
    void describeAccessibility(AccessInfo& out) const override;

    std::span<const std::string_view> styleParts() const override;
    // Draws the indicator's mark in `box` from the part style, after the box itself, while
    // checked() or while indicatorPart() is not 0 (and, with a mark image, while a transition
    // out of the checked state fades it out).
    virtual void paintIndicator(Painter& p, Rect box, const Style& part) = 0;
    // The index in styleParts() of the part that draws the box (default 0, "indicator").
    virtual std::size_t indicatorPart() const { return 0; }

private:
    // The text's top below the content box's, its height and that of its first line.
    struct TextPlace {
        float top = 0, height = 0, line = 0;
    };
    // The place of a wrapped text of several lines; none for one line, which is placed as without wrap.
    std::optional<TextPlace> severalLines(Size box) const;
    TextOptions wrapOptions(float width) const;

    std::string text_;
    bool wrap_ = false;
};
}  // namespace detail

/// A labelled two-state box. Clicking, Space, Enter or gamepad A flips it and emits toggled.
///
/// Indeterminate (setIndeterminate(true), for a value that is mixed, such as a boolean shared by
/// several selected objects): the box draws the part "mixed" (styleParts() {"indicator",
/// "mixed"}; its background fills the 16 x 16 box, its border strokes it, and an 8 x 2 dash in its
/// foreground is centred in it) instead of the indicator and its mark, whatever checked() is.
/// Activating an indeterminate box checks it, clears the flag and emits toggled(true);
/// setChecked clears it.
class Checkbox : public detail::Toggle {
public:
    explicit Checkbox(std::string text, bool checked = false);
    /// Sets the Checked state and clears indeterminate(); emits nothing.
    Checkbox& setChecked(bool on) { setIndeterminate(false); setCheckedState(on); return *this; }
    /// Emits nothing; checked() is kept.
    Checkbox& setIndeterminate(bool on);
    bool indeterminate() const { return indeterminate_; }
    Checkbox& setText(std::string t) { setTextImpl(std::move(t)); return *this; }
    /// On: the text breaks into lines at the width left beside the box, as Label::setWrap breaks it
    /// (LayoutParams::minContent keeps the widest word whole), and the widget grows with them. The
    /// box stands beside the first line. In a taller widget the text is centred down, as without wrap;
    /// several lines that do not fit its height are cut at the end. A wrapped text follows Style::lineHeight.
    /// Off, the default: the text ends in an ellipsis where it does not fit. Relayouts when it changes.
    Checkbox& setWrap(bool on) { setWrapImpl(on); return *this; }
    /// Connects fn to toggled.
    Checkbox& onToggle(std::function<void(bool)> fn) { toggled.connect(std::move(fn)); return *this; }
    /// Widget::setTooltip, returning this type for fluent chains.
    Checkbox& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    Checkbox& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    Checkbox& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    std::string_view typeName() const override { return "Checkbox"; }
    Role role() const override { return Role::Checkbox; }

protected:
    void activate() override;
    void paintIndicator(Painter& p, Rect box, const Style& part) override;
    std::span<const std::string_view> styleParts() const override;
    std::size_t indicatorPart() const override { return indeterminate_ ? 1 : 0; }
    /// The Toggle's description, mixed while indeterminate().
    void describeAccessibility(AccessInfo& out) const override;

private:
    bool indeterminate_ = false;
};

/// As Checkbox, in a group of the Radio siblings under the same parent: at most one is checked.
/// Checking one unchecks the others. Activating a checked Radio does nothing.
///
/// Keys: Left/Up and Right/Down (no modifiers; Left and Right exchanged when the parent is laid out right to
/// left) move focus to the previous or next enabled, visible Radio sibling, wrapping, and check it (as a
/// click would, emitting toggled); with no other such sibling, or when focus does not land there (a focus
/// handler moved it on), they check nothing and are not used, so spatial navigation moves on. Tab enters a
/// group at its checked radio and then leaves the group: an unchecked Radio skips Tab while an enabled,
/// visible sibling is checked (with none checked, Tab visits every radio).
class Radio : public detail::Toggle {
public:
    /// `checked` is applied before the radio has siblings, so it unchecks nothing: adding a
    /// second constructor-checked radio leaves two checked until one is activated or
    /// setChecked(true), which uncheck every other checked sibling.
    explicit Radio(std::string text, bool checked = false);
    /// Sets the Checked state, unchecking every checked sibling when turning on; emits nothing.
    Radio& setChecked(bool on);
    Radio& setText(std::string t) { setTextImpl(std::move(t)); return *this; }
    /// On: the text breaks into lines at the width left beside the box, as Label::setWrap breaks it
    /// (LayoutParams::minContent keeps the widest word whole), and the widget grows with them. The
    /// box stands beside the first line. In a taller widget the text is centred down, as without wrap;
    /// several lines that do not fit its height are cut at the end. A wrapped text follows Style::lineHeight.
    /// Off, the default: the text ends in an ellipsis where it does not fit. Relayouts when it changes.
    Radio& setWrap(bool on) { setWrapImpl(on); return *this; }
    Radio& onToggle(std::function<void(bool)> fn) { toggled.connect(std::move(fn)); return *this; }
    /// Widget::setTooltip, returning this type for fluent chains.
    Radio& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    Radio& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    Radio& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    bool handleEvent(const Event& e) override;
    std::string_view typeName() const override { return "Radio"; }
    Role role() const override { return Role::Radio; }

protected:
    bool skipsTab() const override;
    /// Checks this radio and unchecks every checked sibling, then emits toggled(false) on each
    /// sibling still unchecked and toggled(true) if this one is still checked (a handler may
    /// have changed them).
    void activate() override;
    void paintIndicator(Painter& p, Rect box, const Style& part) override;

private:
    /// The checked Radio siblings other than this one.
    std::vector<Radio*> checkedSiblings() const;
    /// The enabled, visible Radio sibling `step` (+1 or -1) places from this one among the
    /// Radio siblings, wrapping, or null when there is no other.
    Radio* stepSibling(int step) const;
};

/// An on/off switch: a 36 x 20 track (the part "track") with a 16 x 16 thumb (the part "thumb")
/// inset 2 from its left end while off and from its right end while on, then an 8 gap and the
/// text (all of it reflected in a right-to-left layout, so the thumb is at the right while off), drawn in
/// style().foreground. Clicking, Space, Enter, gamepad A or the accessibility Activate action flips it and
/// emits toggled; setChecked emits nothing. It measures {36 + 8 + text width, max(20, text height)} plus the
/// padding, the track centred down (beside the first line of a wrapped text: setWrap).
///
/// The thumb slides on its own clock each time Checked flips (setChecked or a user toggle), over
/// the thumb part's transitionSeconds and transitionEase in Context::time(), from wherever it
/// was: a flip mid-slide reverses from the current place, and other state changes (hover,
/// press, a theme change) do not disturb it. It moves at once under Context::reducedMotion(),
/// with no transition, and for a flip outside a Context. typeName "Switch", Role::Switch,
/// AccessRole::Switch (checkable, checked while on).
///
/// While it is not drawn (hidden, or an ancestor is, or scaled to nothing) a slide asks for no frame
/// and does not wake the app, unless an onTick handler is set on it (Widget::ticksWhenHidden); nor
/// does a flip, except where the checked style changes a size that still counts or plays an animation.
/// The time still passes: shown again, the thumb is where it would have been. A subclass inherits
/// this: one whose tick() does more than move what is seen overrides ticksWhenHidden() to return true.
class Switch : public detail::Toggle {
public:
    /// An off switch labelled `text`.
    explicit Switch(std::string text);
    /// Sets the Checked state, sliding the thumb when it changes; emits nothing.
    Switch& setChecked(bool on) { flip(on); return *this; }
    /// Replaces the text (relayouts and repaints).
    Switch& setText(std::string t) { setTextImpl(std::move(t)); return *this; }
    /// Checkbox::setWrap, with the track in the box's place.
    Switch& setWrap(bool on) { setWrapImpl(on); return *this; }
    /// Connects fn to toggled.
    Switch& onToggle(std::function<void(bool)> fn) { toggled.connect(std::move(fn)); return *this; }
    /// Widget::setTooltip, returning this type for fluent chains.
    Switch& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    Switch& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    Switch& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    /// {36 + 8 + text width, max(20, text height)} plus the padding.
    Size measure(Size available) override;
    /// Where the thumb is drawn now, in the coordinates of bounds(): 16 x 16, 2 below the
    /// track's top, and 2 + 16 * p from its left (its right in a right-to-left layout), p running from 0
    /// (off) to 1 (on) as the thumb slides.
    Rect thumbRect() const;
    /// Widget::inkBounds grown by the thumb's shadow at either end of its travel.
    Rect inkBounds() const override;
    std::string_view typeName() const override { return "Switch"; }
    Role role() const override { return Role::Switch; }

protected:
    /// Flips checked() and emits toggled with the new value.
    void activate() override;
    /// The track, the thumb, then the text.
    void paintContent(Painter& p) override;
    /// Draws the thumb (the part "thumb") in `box`.
    void paintIndicator(Painter& p, Rect box, const Style& part) override;
    /// {"track", "thumb"}.
    std::span<const std::string_view> styleParts() const override;
    /// Keeps redrawing while the thumb slides (and runs Widget::tick's onTick handler).
    bool tick(float dt) override;
    /// Whether an onTick handler is set (see the class comment).
    bool ticksWhenHidden() const override;

private:
    /// The track's rect in the coordinates of bounds().
    Rect trackRect() const;
    /// Sets Checked to `on`; when that changes it, starts a slide from the thumb's current place.
    void flip(bool on);
    /// The slide's eased progress, 0 to 1 (1 when none runs).
    float slideProgress() const;
    /// The thumb's place, 0 (off end) to 1 (on end).
    float thumbAt() const;

    float slideFrom_ = 0;     ///< the thumb's place when the slide began
    double slideStart_ = 0;   ///< Context::time() when the slide began
    bool sliding_ = false;    ///< a slide began in a Context and has not been seen to finish
};

/// Empty space. Spacer() takes the free space in a Row or Column (layout().stretch = 1) and
/// measures {0, 0}; Spacer(size) measures {size, size}. It is not hit-test visible.
class Spacer : public Widget {
public:
    explicit Spacer(float size = 0);
    Size measure(Size available) override;
    std::string_view typeName() const override { return "Spacer"; }

private:
    float size_;
};

enum class Orientation { Horizontal, Vertical };

/// A line style().borderWidth thick, filled with style().border. Horizontal measures
/// {0, thickness} (a Column stretches it across), vertical {thickness, 0}. It is not hit-test
/// visible. It draws only that line: the style's background, shadow, skin and radius are ignored.
class Separator : public Widget {
public:
    explicit Separator(Orientation o = Orientation::Horizontal) : orientation_(o) { setHitTestVisible(false); }
    Orientation orientation() const { return orientation_; }
    Size measure(Size available) override;
    void paint(Painter& p) override;
    std::string_view typeName() const override { return "Separator"; }
    Role role() const override { return Role::Separator; }

private:
    Orientation orientation_;
};

/// How an Image fits its content box. Contain scales it to fit, letterboxed and centred. Cover
/// scales it to fill, cropping the uv (never clipping) and centred. Fill stretches it. Natural
/// keeps the natural size, centred, cropping the uv where it is larger than the box (CSS
/// object-fit: none; not named `None` because X11 defines a `None` macro).
enum class ImageFit { Contain, Cover, Fill, Natural };

/// A textured quad. `natural` is the size in layout units the image measures at (plus the
/// padding); `uv` is the sub-rect of the texture to show (normalised, {x, y, w, h}). It samples
/// with style().imageFilter (a theme's image-rendering).
///
/// An image can show a texture by name instead (Context, "Texture names"): it shows what the
/// name is bound to, at the region's size over the density (the whole texture's when the region
/// is empty), and follows the binding, relayouting when that size changes. While the name is
/// unresolved, and outside a Context, it measures as its padding and draws nothing.
class Image : public Widget {
public:
    Image(TextureId tex, Size natural, Rect uv = {0, 0, 1, 1});
    /// Image(a.texture(), a.size()). It does not own the texture: keep the asset alive while the
    /// Image is drawn.
    explicit Image(const ImageAsset& a);
    /// Shows the named texture, as setTextureName.
    explicit Image(std::string textureName);
    /// Shows another texture; the arguments are as the constructor's. Relayouts when the natural
    /// size changes, repaints when only the texture or the uv does, and does nothing when all
    /// three are unchanged. It ends the following of a name.
    Image& setTexture(TextureId tex, Size natural, Rect uv = {0, 0, 1, 1});
    /// Shows the named texture in the Context the image is in; "" shows nothing. A name not asked
    /// for before resolves in the next Context::update(). Does nothing when the name is unchanged.
    Image& setTextureName(std::string name);
    /// The name followed, or "" for an image set by id.
    const std::string& textureName() const { return textureName_; }
    Image& setFit(ImageFit f);
    /// Multiplies the image's colours (default opaque white: unchanged). A tint with alpha 0
    /// draws nothing. Does nothing when the colour is unchanged.
    Image& setTint(Color c);
    /// Turns the picture round left to right while the layout is right to left (layoutDirection): for one
    /// that points, such as a "back" arrow. Off by default: a picture looks the same in both.
    Image& setMirrored(bool on);
    /// Whether setMirrored(true) is in effect.
    bool mirrorsPicture() const { return mirrored_; }
    /// The texture shown. For a named image, the one its name is bound to (Invalid while unresolved).
    TextureId texture() const;
    ImageFit fit() const { return fit_; }
    Color tint() const { return tint_; }
    Size measure(Size available) override;
    /// Widget::setTooltip, returning this type for fluent chains.
    Image& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    Image& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    Image& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    std::string_view typeName() const override { return "Image"; }
    Role role() const override { return Role::Image; }

protected:
    void paintContent(Painter& p) override;
    /// AccessRole Image, named by label(). Unnamed (no label, no setAccessibleName) and with no
    /// action it is decoration: it describes itself as Generic, so the tree leaves it out.
    void describeAccessibility(AccessInfo& out) const override;

private:
    /// What is drawn: the members set by id, or the followed name's binding.
    struct Picture {
        TextureId tex;
        Size natural;
        Rect uv;
    };
    Picture picture() const;
    /// Interns the name in the Context the image is in and watches it for a change of size.
    void followName();
    void joinedWindow() override {
        sizeChanged_ = {};  // the window may be another Context's
        followName();
    }

    TextureId tex_ = TextureId::Invalid;  ///< unused with a name, as natural_ and uv_
    Size natural_{};
    Rect uv_{0, 0, 1, 1};
    std::string textureName_;
    TextureName nameId_ = TextureName::Invalid;  ///< textureName_ in the Context it is in
    ScopedConnection sizeChanged_;
    ImageFit fit_ = ImageFit::Contain;
    Color tint_{255, 255, 255, 255};
    bool mirrored_ = false;
};

/// A value slider (parts "track", "fill", "thumb"), horizontal by default. Horizontal, it
/// measures {160, 20} plus the padding, the minimum is at the left, and the thumb is a 16 circle
/// whose centre spans the content box inset by 8 on each side. A primary-button press sets the
/// value from x and captures the pointer, so a drag keeps tracking outside the widget and an
/// ancestor ScrollArea never takes it. Left/Right and D-pad left/right step by step (or 1/100 of
/// the range when the step is 0), PageUp/PageDown by 10 steps, Home/End go to the ends; Up/Down
/// are not consumed. Vertical (setOrientation), it measures {20, 160} plus the padding, the
/// minimum is at the bottom (the fill runs up from it), the thumb's centre spans the content box
/// inset by 8 at the top and bottom, a press sets the value from y, Up/Down and the D-pad's
/// up/down step (Up increases), and Left/Right are not consumed. In a right-to-left layout a horizontal
/// slider is reflected: the minimum is at the right, and Left and the D-pad's left raise the value. Values
/// are always finite and inside [minimum(), maximum()].
///
/// Edits: what the user does is reported as editBegun, any number of changed, then
/// editEnded(committed), so an editor makes one undo entry of it. editing() is true in between.
/// - A press is one edit until its release or its pointer's Cancel (committed), also when the value
///   never changed. Another pointer's press is ignored meanwhile, and a key's step is part of it.
///   A press that a parent forwards to handleEvent can't be followed: it is a whole edit at once.
/// - Escape during a drag restores the value before the press (changed when it differs), ends with
///   editEnded(false) and is consumed; the rest of that press does nothing.
/// - A slider hidden, disabled or moved to another window during a drag, or whose release never
///   came before its pointer's next press, keeps the value reached and emits editEnded(true) from
///   afterLayout() (or before its next edit).
/// - A key, D-pad or screen reader step is one edit, and only when it changes the value.
/// A handler that removes the slider gets no later signal from it, nor does destroying it emit any.
/// An exception from a handler propagates and the edit still ends, once: a drag at its release,
/// any other in the next update.
class Slider : public Widget {
public:
    /// Non-finite bounds fall back to 0 and 1, and reversed bounds are swapped.
    explicit Slider(float min = 0, float max = 1, float value = 0);
    /// Ignored when either bound is not finite (or the span overflows); reversed bounds are
    /// swapped. Re-clamps the value without emitting.
    Slider& setRange(float min, float max);
    /// NaN is ignored. Clamps and snaps to the step; emits nothing.
    Slider& setValue(float v);
    /// 0, a negative or a non-finite step means continuous. Re-snaps the value without emitting.
    Slider& setStep(float step);
    float value() const { return value_; }
    float minimum() const { return min_; }
    float maximum() const { return max_; }
    float step() const { return step_; }
    /// Re-lays the slider out; the value is kept. Emits nothing.
    Slider& setOrientation(Orientation o);
    Orientation orientation() const { return orientation_; }
    /// What a screen reader says for a value, such as "50 percent" or "Medium", in place of the
    /// number (null: the number again). Called with value() when the accessibility tree describes
    /// the slider, so it must not change the UI; an exception from it comes out of
    /// Context::update(). Set it again when its texts change for another reason than the value.
    Slider& setValueText(std::function<std::string(float)> text);
    /// Whether an edit is open (editBegun emitted, editEnded not yet).
    bool editing() const { return editing_; }
    /// Connects fn to changed.
    Slider& onChange(std::function<void(float)> fn) { changed.connect(std::move(fn)); return *this; }
    /// Connects fn to editBegun.
    Slider& onEditBegun(std::function<void()> fn) { editBegun.connect(std::move(fn)); return *this; }
    /// Connects fn to editEnded.
    Slider& onEditEnded(std::function<void(bool)> fn) { editEnded.connect(std::move(fn)); return *this; }
    Size measure(Size available) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override { return true; }
    Rect inkBounds() const override;
    /// Widget::setTooltip, returning this type for fluent chains.
    Slider& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    Slider& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    Slider& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    std::string_view typeName() const override { return "Slider"; }
    Role role() const override { return Role::Slider; }

    /// Fires with the new value when user input changes it (not from setValue), Escape's restore
    /// included.
    Signal<float> changed;
    /// An edit starts.
    Signal<> editBegun;
    /// An edit ends: true when its value stays, false when Escape put the old value back. Only
    /// Escape restores it: a pad's buttons and Key::Back never do.
    Signal<bool> editEnded;

protected:
    void paintContent(Painter& p) override;
    std::span<const std::string_view> styleParts() const override;
    void afterLayout() override;
    bool cancelPointerGesture() override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    /// Named by label(); range {minimum, maximum, value, step} and the value as text
    /// (setValueText's, else up to 3 decimals, trailing zeros trimmed). Increment and Decrement step
    /// up and down as the arrow keys do, one edit each. No Activate.
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;

private:
    float clampSnap(float v) const;
    /// Sets the value and emits changed when it moved, after UiFeedback::Step when `tell`.
    void userSet(float v, bool tell);
    /// Sets the value from a window point: its x when horizontal, its y when vertical.
    void setFromPoint(Vec2 pos);
    /// setFromPoint for a pointer event; a touch drag of a stepped slider ticks Selection per new step.
    void setFromPointTick(const PointerEvent& p);
    /// A key's, pad's or screen reader's new value: an edit of its own when it changes the value.
    void stepTo(float v);
    /// One whole edit around `change` (user code runs).
    template <class F>
    void wholeEdit(F change);
    /// Sends the end afterLayout() still owes, before a step reads the value. False when its
    /// handler removed or disabled the slider.
    bool settleEnd();
    void beginEdit();
    /// Ends the open edit, if any: editEnded(commit), unless the slider is being removed.
    void finishEdit(bool commit);
    /// Leaves the open edit's end to afterLayout(). Runs no user code.
    void oweEnd(bool commit);
    float keyStep() const;
    bool vertical() const { return orientation_ == Orientation::Vertical; }

    float min_ = 0, max_ = 1, value_ = 0, step_ = 0;
    Orientation orientation_ = Orientation::Horizontal;
    std::function<std::string(float)> valueText_;
    bool editing_ = false;
    float editStart_ = 0;            ///< the value before the edit
    std::optional<bool> endOwed_;    ///< the open edit's editEnded, from afterLayout()
    /// The pointer of the press in progress; its capture is checked on every event.
    bool dragging_ = false;
    bool cancelled_ = false;  ///< Escape ended the press's edit: the rest of it is ignored
    PointerType dragType_ = PointerType::Mouse;
    std::uint64_t dragId_ = 0;
};

/// A read-only fraction bar (part "fill"): the widget's own background is the track. It fills from the
/// side where the layout starts, and measures {160, 6} plus the padding.
///
/// Indeterminate (setIndeterminate(true), work of unknown length): the value is not drawn;
/// instead a fill segment 0.3 of the track's width sweeps from the start to the end every kSweepSeconds
/// (its position follows Context::time()), clipped to the track. A repeating Context timer at
/// 1/60 s repaints it. The timer runs only while the bar is drawn: in a window, it and every ancestor
/// visible (or playing its exit), and none scaled to nothing. It is started or stopped by
/// setIndeterminate, windowChanged and afterLayout() (requested by arrange), never by measure or
/// arrange. A hide stops it at its next tick (at most 1/60 s later), which invalidates the bar's
/// layout once; containers do not arrange hidden children, so the bar does no work while it stays
/// hidden, and the first arrange after it shows (in the first update) requests afterLayout(), which
/// starts it again. Scaled up from nothing no layout runs: the paint that shows it starts it.
/// Turning it off and destroying the bar cancel it at once. Idle: a shown indeterminate bar is an
/// exception to the rest rule (a still window has needsRedraw() false and
/// Context::timeUntilNextTimer() nullopt): it wakes the host every frame until turned off or hidden.
class ProgressBar : public Widget {
public:
    static constexpr double kSweepSeconds = 1.2;

    ProgressBar() = default;
    ~ProgressBar() override;

    /// Clamped to [0, 1]; NaN is ignored. Kept (not drawn) while indeterminate.
    ProgressBar& setValue(float fraction);
    float value() const { return value_; }
    /// Emits nothing.
    ProgressBar& setIndeterminate(bool on);
    bool indeterminate() const { return indeterminate_; }
    Size measure(Size available) override;
    void arrange(Rect r) override;
    /// Widget::setTooltip, returning this type for fluent chains.
    ProgressBar& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    ProgressBar& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    ProgressBar& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    std::string_view typeName() const override { return "ProgressBar"; }
    Role role() const override { return Role::ProgressBar; }

protected:
    void paintContent(Painter& p) override;
    std::span<const std::string_view> styleParts() const override;
    void afterLayout() override;
    void windowChanged(Window* old) override;
    /// Named by label(); range {0, 1, value, 0} and the value "NN%" (rounded); indeterminate: no
    /// range and the value "busy".
    void describeAccessibility(AccessInfo& out) const override;

private:
    /// Starts the sweep timer when it should run and does not, cancels it when it should not;
    /// when indeterminate but hidden in a window, invalidates its layout once (awaitingShow_),
    /// so the first arrange after the show requests afterLayout().
    void syncSweep();
    void stopSweep();

    float value_ = 0;
    bool indeterminate_ = false;
    bool awaitingShow_ = false;  ///< hidden while indeterminate; the layout was invalidated once
    TimerId sweepTimer_{};  ///< TimerId::Invalid
};

/// A select-only drop-down list (an editable one is ComboBox, combo_box.hpp). It draws the
/// selected item's text (or the placeholder, in the foreground of the part "placeholder",
/// built-in textMuted, while nothing is selected) and a 10 x 6 chevron (the part "arrow", stroked
/// 1.5 wide in its foreground) in the right padding, its right edge 12 from the widget's. It
/// measures the widest of its items and the placeholder, plus the padding.
///
/// Clicking it, or Enter, Space or gamepad A while it is focused, opens the list: a Popup in the
/// window's overlay (created on the first open), as wide as the Dropdown and at most 320 high,
/// holding a ScrollArea with one focusable item (typeName "DropdownItem", Checked while selected)
/// per entry. The list scrolls to show the selected item. When it was opened from the keyboard
/// or a gamepad (Window::focusVisible()), focus moves to the selected item (or the first);
/// otherwise Up/Down (or the D-pad) on the Dropdown move it there. In the list, Up/Down and the
/// D-pad move focus between the items (skipping hidden and disabled ones), scrolling the new one
/// into view, and are always consumed. Enter, Space, gamepad A or a click choose an item: it is selected, the list closes,
/// the Dropdown takes focus, and `changed` is emitted when the index differs. Escape, gamepad B,
/// Back or a press outside close the list without changing anything.
///
/// Type-ahead: a letter (A to Z) or digit key without Ctrl, Alt or Super goes to an entry, by
/// ItemView's rules: keys typed within a second form a prefix, and the next entry (wrapping) that
/// starts with it, ASCII case-insensitively, is the match; repeating one letter cycles through its
/// matches. In the open list it moves the focus. On the focused, closed Dropdown it opens the list with
/// the focus on the match, counted from the selected entry; without a match it does nothing and the key
/// goes on to the bindings. It selects nothing: Enter chooses.
///
/// Disabled entries (setItemEnabled): drawn with WidgetState::Disabled and told to screen readers. The
/// user cannot choose one, and the keys and type-ahead pass over it; app code may still select it, and
/// one that is selected when it is disabled stays selected. Where the focus would go to a disabled
/// selected entry it goes to the next enabled one, else to the nearest before it, else to the list
/// itself (Escape still closes it).
///
/// Lifetime: the list belongs to the overlay. Destroying the Dropdown removes it (deferred when
/// dispatching); removing the list (or destroying the window) leaves the Dropdown usable, and the
/// next open() creates a new one. isOpen() follows the list's Popup::isOpen(), so a list closed
/// by hiding the overlay reports closed.
class Dropdown : public Widget {
public:
    explicit Dropdown(std::vector<std::string> items = {});
    ~Dropdown() override;

    /// Replaces the entries, all enabled, and clears the selection, emitting nothing. An open list closes.
    Dropdown& setItems(std::vector<std::string> items);
    const std::vector<std::string>& items() const { return items_; }
    /// Whether the user can choose entry `index` (default true); ignored outside items(). An open list
    /// follows at once: focus on an entry that is disabled moves on. Emits nothing.
    Dropdown& setItemEnabled(std::size_t index, bool on);
    /// False for an index outside items().
    bool itemEnabled(std::size_t index) const;
    /// The selected entry's index; nullopt (or an index outside items()) selects nothing. Emits
    /// nothing.
    Dropdown& setSelected(std::optional<std::size_t> index);
    /// The selected entry's index, or nullopt when nothing is selected.
    std::optional<std::size_t> selected() const { return selected_; }
    /// The selected entry, or empty when nothing is selected.
    std::string_view selectedText() const;
    /// Shown while nothing is selected (default empty).
    Dropdown& setPlaceholder(std::string text);
    const std::string& placeholder() const { return placeholder_; }

    /// Opens the list. A no-op without a window, without items, or while disabled.
    void open();
    /// Closes the list (focus inside it returns to the Dropdown). A no-op unless open.
    void close();
    bool isOpen() const;

    /// Connects fn to changed.
    Dropdown& onChange(std::function<void(std::size_t)> fn) { changed.connect(std::move(fn)); return *this; }

    Size measure(Size available) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override { return true; }
    /// Widget::setTooltip, returning this type for fluent chains.
    Dropdown& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    Dropdown& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    Dropdown& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    std::string_view typeName() const override { return "Dropdown"; }
    Role role() const override { return Role::Dropdown; }

    /// Fires with the new index when the user chooses a different item (not from setSelected).
    /// A choice always selects an item, so the index is never "none".
    Signal<std::size_t> changed;

protected:
    /// Opens the list, or closes it when open.
    void activate() override;
    void paintContent(Painter& p) override;
    std::span<const std::string_view> styleParts() const override;
    /// Moves the (closed) list popup into the new window's overlay.
    void windowChanged(Window* old) override;
    /// AccessRole ComboBox, named by label(), the value selectedText(); expandable, expanded
    /// while isOpen(). Activate (as Enter) toggles the list; Expand (while closed) calls open(),
    /// Collapse (while open) close().
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;

private:
    /// @cond WB_INTERNAL
    friend class detail::DropdownItem;
    /// @endcond
    friend class ColorPicker;  // its modes' names follow the language (setOwnItem)
    /// Sets entry `index`'s text, also in an open list, unless the app called setItems. The
    /// selection stays.
    void setOwnItem(std::size_t index, const std::string& text);
    /// An item was chosen (by its activation).
    void choose(std::size_t index);
    void buildList(Window& win);
    /// Removes the list (closing it first), so the next open() builds a new one.
    void discardList();
    void syncChecked();
    /// The list's ScrollArea and its i-th item, or null.
    Widget* listArea() const;
    Widget* listItem(std::size_t i) const;
    /// Opens the list: with the focus on entry `match`, else as open() does.
    void showList(std::optional<std::size_t> match);
    /// What takes the focus for entry `from`: it, else the next that can, else the nearest before it,
    /// else the list's area. Null without a list.
    Widget* focusTarget(std::size_t from) const;
    /// Moves focus to focusTarget(from) and scrolls it into view.
    void focusList(std::size_t from);
    /// A letter or digit typed at entry `from` (none: before the first): focuses the match, opening a
    /// closed list. False without a match.
    bool typeAhead(char c, std::optional<std::size_t> from);

    std::vector<std::string> items_;
    std::vector<bool> disabled_;  ///< per entry; empty until one is disabled
    std::string typed_;           ///< type-ahead: the prefix, and when its last letter came
    double typedAt_ = 0;
    std::optional<std::size_t> selected_;
    std::string placeholder_;
    /// measure()'s text size (the widest item or placeholder) and what it was measured with.
    /// setItems and setPlaceholder invalidate it.
    struct MeasureCache {
        const FontProvider* provider = nullptr;
        std::uint64_t fontsGeneration = 0;  ///< provider->fontsGeneration()
        const Theme* theme = nullptr;
        std::uint64_t generation = 0;
        std::string family;
        int weight = 400;
        bool italic = false;
        float letterSpacing = 0;
        float fontSize = 0, scale = 0;
        Size text{};
        bool valid = false;
    };
    MeasureCache measured_;
    /// The list, in the overlay; nulled by popupGone_ when it is destroyed.
    Popup* popup_ = nullptr;
    ScopedConnection popupGone_;
};

/// @}

}  // namespace wb
