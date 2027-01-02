#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/detail/part_ptr.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class Column;
class DragLabel;
class Dropdown;
class NumberField;
class Popup;
class Row;
class TextField;
class ColorButton;

namespace detail {
class ColorControl;
class ColorArea;
class ColorStrip;
class PopupWait;
class ColorPopup;
class ColorPreview;
class OwnTextList;
}  // namespace detail

/// Hue, saturation and value: h in [0, 360), s and v in [0, 1].
struct Hsv {
    float h = 0, s = 0, v = 0;
};

/// The HSV form of c's colour channels, each clamped to [0, 1] first (NaN as 0); alpha is
/// ignored. A grey (s 0) or black (v 0) has no hue: h is 0 there.
Hsv toHsv(ColorF c);
/// The colour of hsv with `alpha`: h is taken modulo 360 (360 is red again), s and v are clamped
/// to [0, 1], alpha to [0, 1] (NaN as 0).
ColorF fromHsv(Hsv hsv, float alpha = 1);
/// Reads `#RGB`, `#RGBA`, `#RRGGBB` and `#RRGGBBAA`: the '#' is optional, the digits any case, and
/// surrounding spaces are allowed. A short form repeats each digit (`#f80` is `#ff8800`). Without an
/// alpha part, alpha is 1. Anything else is nullopt.
std::optional<ColorF> parseHexColor(std::string_view text);
/// Upper case `#RRGGBB`, or `#RRGGBBAA` with alpha, from the colour clamped to [0, 1] and rounded to
/// the nearest of 0..255 (0.5 is 0x80).
std::string formatHexColor(ColorF c, bool withAlpha);

/// A colour picker (typeName "ColorPicker", Role::Generic), built from:
/// - the saturation-value area (typeName "ColorArea", focusable; part "marker", a 12-unit ring at
///   the colour), saturation to the right and value upward, over the current hue;
/// - the hue strip and the alpha strip (typeName "ColorStrip", tagged "hue" and "alpha"; parts
///   "thumb" and "checker"), hue 0 to 360 and alpha 0 to 1 from left to right;
/// - the old and new previews (part "preview" around both, over the part "checker", whose
///   background and foreground are the checkerboard's light and dark 6-unit squares); a click on
///   the old one (accessibility label "Original"; the new one is "Current") restores it;
/// - a hex TextField, a mode Dropdown ("RGB", "HSV") and a row of NumberFields with DragLabels
///   for their letters (the fields carry no prefix): R, G and B as integers 0 to 255, or H 0 to
///   360, S and V 0 to 100 (one decimal); A 0 to 100 while alpha is enabled. Switching the colour
///   model gives the first three fields the library's names and letters again, over an app's;
/// - an "Intensity" NumberField in stops [-10, 10] while HDR is on (setHdr);
/// - the host's swatches (setSwatches): Buttons (accessibility label "Swatch") that apply a
///   colour.
/// In a right-to-left layout the rows start at the right. The area and the strips are not turned:
/// their gradients, clicks and arrow keys are the same in both layouts.
///
/// Value: color(), sRGB-encoded floats with straight alpha. Without HDR every component is in
/// [0, 1]; with it the colour channels may exceed 1: the controls show the base colour, the
/// value divided by 2^intensity, where the intensity is log2 of the largest channel when that is
/// above 1, else 0 (setColor({4, 2, 1}) shows {1, 0.5, 0.25} at intensity 2), clamped to the
/// field's range. The picker keeps its own hue (and, at value 0, its saturation) while the colour
/// has none, so dragging through grey or black and back keeps it.
///
/// Edit sessions: every gesture is editBegun, any number of colorChanged, then
/// editEnded(committed), each emitted after the picker's state is updated:
/// - a press-drag in the area or a strip (the pointer is captured, touch too, as Slider's): the
///   release commits, Escape (cancelPointerGesture) restores the colour at the press
///   (colorChanged) and ends uncommitted; a Cancel commits; a capture the window drops keeps the
///   colour reached and owes editEnded(true), emitted from afterLayout() (nothing when the picker
///   is being destroyed);
/// - each arrow-key press on the focused area (Left/Right saturation, Up/Down value, 0.01, 0.1
///   with Shift) or strip (Left/Right: hue by 1, alpha by 0.01, ten times that with Shift) that
///   changes the colour;
/// - a hex entry committed as TextField::committed says (Enter, blur, a screen reader's SetText, an
///   edit without the focus) that differs from the colour
///   (a bad entry reverts with no signal; Escape while it differs reverts it and is consumed); an
///   entry without an alpha part keeps the alpha;
/// - every session of a channel field (typing, scrubbing it or its DragLabel, Up/Down),
///   forwarded as the picker's;
/// - a click on the old preview or a swatch that changes the colour.
/// A hex or channel entry still typed when a drag in the area or a strip, an arrow key on them or
/// a click on the old preview starts is committed first, as its own session, so sessions never
/// nest. setColor and the other setters emit nothing. Switching the mode is not an edit.
///
/// An eyedropper is out of scope (no platform call reads the screen).
class ColorPicker : public Widget {
public:
    static constexpr float kAreaWidth = 200, kAreaHeight = 150, kStripHeight = 14;

    ColorPicker();
    ~ColorPicker() override;

    /// Non-finite components count as 0; components are clamped to [0, 1] (without HDR) or to
    /// [0, 2^10] (with it), alpha to [0, 1]. Keeps the hue for greys. Emits nothing, and discards
    /// an uncommitted hex entry.
    ColorPicker& setColor(ColorF c);
    ColorF color() const { return color_; }
    /// Shows or hides the alpha strip and field (default true); the hex shows alpha with it.
    ColorPicker& setAlphaEnabled(bool on);
    bool alphaEnabled() const { return alphaEnabled_; }
    /// Shows or hides the Intensity field (default false); turning it off clamps the colour to
    /// [0, 1]. Emits nothing.
    ColorPicker& setHdr(bool on);
    bool hdr() const { return hdr_; }
    /// The colour the old preview shows (and restores when clicked). Default {0, 0, 0, 1}.
    ColorPicker& setOriginal(ColorF c);
    ColorF original() const { return original_; }
    /// Preset colours shown as a row of buttons (none: the row is hidden). Clicking one sets the
    /// colour, keeping the current alpha when alpha is disabled.
    ColorPicker& setSwatches(std::vector<ColorF> swatches);
    const std::vector<ColorF>& swatches() const { return swatches_; }
    /// The picker's hue in degrees, in [0, 360) (the hue strip's right end and the H field's
    /// maximum are just below 360), kept while the colour is grey.
    float hue() const { return hsv_.h; }
    /// Whether a session is open (editBegun emitted, editEnded not yet): a drag in the area or a
    /// strip, a channel field's session, or a one-shot edit while its signals run.
    bool editing() const;
    /// Where the area and the strips are, in window layout units, as last arranged (an empty rect
    /// for the hidden alpha strip): for tests and hosts' overlays.
    Rect areaRect() const;
    Rect hueRect() const;
    Rect alphaRect() const;

    /// Connects fn to editBegun.
    ColorPicker& onEditBegun(std::function<void()> fn) {
        editBegun.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to colorChanged.
    ColorPicker& onColorChanged(std::function<void(ColorF)> fn) {
        colorChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to editEnded.
    ColorPicker& onEditEnded(std::function<void(bool)> fn) {
        editEnded.connect(std::move(fn));
        return *this;
    }
    /// Widget::setTooltip, returning this type for fluent chains.
    ColorPicker& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    ColorPicker& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    ColorPicker& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    std::string_view typeName() const override { return "ColorPicker"; }
    Role role() const override { return Role::Generic; }

    /// A session starts.
    Signal<> editBegun;
    /// The colour changed during a session.
    Signal<ColorF> colorChanged;
    /// A session ends: committed, or cancelled with the colour at its start restored.
    Signal<bool> editEnded;

protected:
    void stringsChanged() override;
    /// Accessibility: a Group named by its label. The names and values here are the English of
    /// Context::strings. Its fields are named "Hex", "Color model",
    /// "Red", "Green", "Blue" (in HSV mode "Hue", "Saturation", "Value"), "Alpha" and
    /// "Intensity". Its controls describe themselves:
    /// - the area: a Slider "Saturation and value", valued "S NN%, V NN%", ranged over the value
    ///   (0 to 1). Increment and Decrement step the value axis by 0.01, as Up and Down do (one
    ///   session each); the saturation axis is reachable by Left and Right only.
    /// - the strips: Sliders "Hue" (0 to 360, step 1, valued in degrees) and "Alpha" (0 to 1,
    ///   step 0.01, valued "NN%"); Increment and Decrement are Right and Left.
    /// - the previews "Original" and "Current" and the swatches ("Swatch"): Buttons valued by
    ///   their colour's hex (formatHexColor, with alpha when it is below 1). Activate on the
    ///   original or a swatch applies it, as a click does; the current preview has no action.
    void describeAccessibility(AccessInfo& out) const override;
    void paintOverChildren(Painter& p) override;
    std::span<const std::string_view> styleParts() const override;
    void afterLayout() override;

private:
    /// @cond WB_INTERNAL
    friend class detail::ColorControl;
    friend class detail::ColorArea;
    friend class detail::ColorStrip;
    friend class detail::ColorPreview;
    /// @endcond
    friend class ColorButton;

    /// Everything an edit changes: the value, the hue state and the intensity.
    struct State {
        ColorF color;
        Hsv hsv;
        float intensity = 0;
    };

    State current() const { return {color_, hsv_, intensity_}; }
    /// The state for a whole colour (setColor, a swatch, the original).
    State fromColor(ColorF c) const;
    /// The state for a base colour at the current intensity (the hex and RGB fields).
    State fromBase(ColorF base) const;
    /// The state for an HSV colour at the current intensity.
    State fromHsvState(Hsv hsv, float alpha) const;
    /// The displayed colour: color() divided by 2^intensity.
    ColorF base() const;
    /// Takes s and updates every control but `source`.
    void adopt(const State& s, const Widget* source);
    /// A one-shot session (a key, a swatch, the old preview): flushEntries, then editNow.
    void edit(const State& s, const Widget* source);
    /// The one-shot session itself (the hex's commit): editBegun, colorChanged, editEnded(true),
    /// or nothing when the colour does not change.
    void editNow(const State& s, const Widget* source);
    /// The area's and strips' press-drag sessions, one at a time: `by` is the control whose press
    /// opens it (an open one ends first).
    void beginGesture(const Widget& by);
    void gestureTo(const State& s);
    void endGesture(bool commit);
    /// Ends the session, committed, if `by` opened it: another control's goes on.
    void endGestureOf(const Widget& by);
    /// A channel field's value changed (index 0-2 the colour channels, 3 alpha, 4 intensity).
    void channelChanged(int index, double v);
    void setMode(int mode);
    void configureFields();
    /// The letter and the spoken name of channel field 0 to 3 in the current mode.
    StringId letterOf(std::size_t field) const;
    StringId nameOf(std::size_t field) const;
    /// The library's own texts in the controls, from Context::strings; an app's stay.
    void refreshTexts();
    void refreshSwatchTexts();
    void syncControls(const Widget* source);
    void showHex();
    void commitHex();
    /// Commits every typed hex or channel entry, focused or not, as the field's Enter or blur
    /// would (ColorButton's commit, a re-open before a close's blur commits ran, and before an
    /// area or strip drag or a one-shot edit starts, so no session nests in another). A no-op
    /// while already flushing.
    void flushEntries();
    /// Drops every typed hex or channel entry (ColorButton's cancel), so no blur commits it later.
    void discardEntries();
    /// The channel field for channelChanged's index (4: intensity).
    NumberField& channelField(int index) const;
    /// A grey keeps the picker's hue; black also keeps its saturation.
    void keepHue(Hsv& h) const;
    void invalidateParts();

    ColorF color_{};
    Hsv hsv_{};
    float intensity_ = 0;
    ColorF original_{};
    bool alphaEnabled_ = true;
    bool hdr_ = false;
    int mode_ = 0;  ///< 0 RGB, 1 HSV
    std::vector<ColorF> swatches_;

    const Widget* gesture_ = nullptr;  ///< the control whose session is open
    bool oneShot_ = false;   ///< a one-shot edit's signals are running
    bool flushing_ = false;  ///< flushEntries is running (edit() does not flush again)
    State gestureStart_{};
    std::string hexShown_;          ///< what the picker last put in the hex field
    bool hexCommitOwed_ = false;    ///< a blur's commit, from afterLayout()
    std::unique_ptr<detail::PopupWait> hexWait_;  ///< while a popup at the hex field has the focus

    Column* root_ = nullptr;
    detail::ColorArea* area_ = nullptr;
    detail::ColorStrip* hueStrip_ = nullptr;
    detail::ColorStrip* alphaStrip_ = nullptr;
    Widget* originalBox_ = nullptr;
    Widget* currentBox_ = nullptr;
    TextField* hex_ = nullptr;
    Dropdown* modeBox_ = nullptr;
    std::array<DragLabel*, 4> labels_{};
    std::array<NumberField*, 4> fields_{};
    Row* intensityRow_ = nullptr;
    NumberField* intensityField_ = nullptr;
    detail::PartPtr<Row> swatchRow_;  ///< null once the app removed it
    std::unique_ptr<detail::OwnTextList> ownTexts_;
    std::shared_ptr<const Strings> textsFrom_;  ///< the strings they were made from
};

/// A swatch button (typeName "ColorButton", Role::Button, focusable) that edits a colour in a
/// ColorPicker shown in a Popup below it. It draws the colour in the part "swatch" (inside the
/// padding); a translucent colour shows its first half (the left one, or the right one in a
/// right-to-left layout) opaque and the other over the part "checker" (as most editors do).
/// setMixed(true) draws a diagonal hatch instead (several objects with different colours) until a
/// colour is set. It measures {40, 22} plus the padding.
///
/// A click, Enter, Space or gamepad A opens the popup (the picker created on the first open,
/// showing the colour, which is also its old preview). Opened from the keyboard or a gamepad
/// (Window::focusVisible()), focus moves to the picker's area; closing the popup returns focus
/// that was inside it to the button.
///
/// The popup's session: the first change emits editBegun, every change colorChanged (a live
/// preview; color() follows). The popup commits (editEnded(true)) when it closes by a press
/// outside (the button again included), by Enter that no control in it consumed (on a swatch or
/// the mode Dropdown, Enter activates it instead), by close(true), or by anything else that
/// closes or removes it. A hex or channel entry typed in the picker is committed first: at once
/// by close(true) (Enter in that field commits it and leaves the popup open); after any other
/// close by the field's own blur commit, the session then ending one afterLayout() round later.
/// Escape, Back or gamepad B (Popup::dismissByKey) and close(false) restore the colour at open
/// (colorChanged with it, when it differs) and end with editEnded(false). Closing with no change
/// since open emits nothing, and the picker's own sub-sessions never end the button's session.
///
/// Escape reaches the popup before any focused control in it (the window closes the topmost
/// dismissible popup first), so Escape while typing in the hex field or a channel field cancels
/// the whole popup edit, the uncommitted text included. Escape during a drag in the area or a
/// strip only cancels that drag (the window cancels pointer gestures first).
///
/// Lifetime: the popup belongs to the window's overlay (Dropdown's pattern). Destroying the button
/// removes it and emits nothing; removing the popup ends an open session, committed, from
/// afterLayout().
class ColorButton : public Widget {
public:
    explicit ColorButton(ColorF c = {});
    ~ColorButton() override;

    /// Clears mixed. Emits nothing; an open picker follows (its session stays open).
    ColorButton& setColor(ColorF c);
    ColorF color() const { return color_; }
    /// Passed on to the popup's picker (ColorPicker::setAlphaEnabled and setHdr). Turning HDR
    /// off clamps the colour to [0, 1].
    ///@{
    ColorButton& setAlphaEnabled(bool on);
    bool alphaEnabled() const { return alphaEnabled_; }
    ColorButton& setHdr(bool on);
    bool hdr() const { return hdr_; }
    ///@}
    /// Draws the hatch for several different colours (see the class description); setColor
    /// clears it.
    ColorButton& setMixed(bool on);
    bool mixed() const { return mixed_; }

    /// Opens the popup. A no-op while open, without a window, or while disabled.
    void open();
    /// Closes the popup: commit keeps the colour, otherwise the colour at open is restored. A
    /// no-op unless open.
    void close(bool commit);
    bool isOpen() const;
    /// The popup's picker, or null until the first open (and after its popup was removed).
    ColorPicker* picker() const { return picker_; }
    /// Whether the popup's session is open: from its first change (editBegun) until it ends
    /// (editEnded, which may come one afterLayout() round after the popup closed).
    bool editing() const { return session_ && changed_; }

    /// Connects fn to editBegun.
    ColorButton& onEditBegun(std::function<void()> fn) {
        editBegun.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to colorChanged.
    ColorButton& onColorChanged(std::function<void(ColorF)> fn) {
        colorChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to editEnded.
    ColorButton& onEditEnded(std::function<void(bool)> fn) {
        editEnded.connect(std::move(fn));
        return *this;
    }
    /// Widget::setTooltip, returning this type for fluent chains.
    ColorButton& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    ColorButton& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    ColorButton& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    Size measure(Size available) override;
    bool focusable() const override { return true; }
    std::string_view typeName() const override { return "ColorButton"; }
    Role role() const override { return Role::Button; }

    /// The popup's session starts (its first change).
    Signal<> editBegun;
    /// The colour changed in the popup, or was restored by a cancel.
    Signal<ColorF> colorChanged;
    /// The popup's session ends: committed, or cancelled with the colour at open restored.
    Signal<bool> editEnded;

protected:
    /// Accessibility: a Button valued by its colour's hex (formatHexColor, with alpha when it is
    /// below 1; empty while mixed, which sets `mixed`), expandable, expanded while isOpen(). Its
    /// popup is named as the button, or "Color picker" while the button has no name.
    /// Activate is a click (activate()): it opens the popup, or commits and closes it.
    void describeAccessibility(AccessInfo& out) const override;
    /// Opens the popup, or closes it (committed) when open.
    void activate() override;
    void paintContent(Painter& p) override;
    std::span<const std::string_view> styleParts() const override;
    void afterLayout() override;
    /// Moves the (closed) popup into the new window's overlay.
    void windowChanged(Window* old) override;

private:
    /// @cond WB_INTERNAL
    friend class detail::ColorPopup;
    /// @endcond

    void buildPopup(Window& win);
    void pickerChanged(ColorF c);
    /// The popup closed or went away other than through close(commit): no user code here; the
    /// session ends committed from afterLayout().
    void popupDropped();
    /// Drops the popup without emitting: it is removed (deferred while dispatching).
    void forgetPopup();
    void endSession(bool commit);

    ColorF color_{};
    bool alphaEnabled_ = true;
    bool hdr_ = false;
    bool mixed_ = false;

    detail::ColorPopup* popup_ = nullptr;
    ColorPicker* picker_ = nullptr;
    ScopedConnection popupGone_;
    ScopedConnection pickerChanged_;

    bool session_ = false;      ///< open() started a session that has not ended
    bool changed_ = false;      ///< editBegun was emitted for it
    bool endOwed_ = false;      ///< the popup went away: editEnded(true) from afterLayout()
    bool endWaited_ = false;    ///< ... after one round, for the controls' blur commits
    ColorF atOpen_{};
    bool mixedAtOpen_ = false;
};

/// @}

}  // namespace wb
