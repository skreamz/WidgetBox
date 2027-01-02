// Colours: HSV and hex helpers, ColorPicker (area, strips, previews, fields) and ColorButton.
#include "widgetbox/color_picker.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "access_format.hpp"
#include "hold_hook.hpp"
#include "mirror.hpp"
#include "number_text.hpp"
#include "own_text.hpp"
#include "popup_focus.hpp"
#include "skin_paint.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace {

constexpr std::array<std::string_view, 2> kPickerParts{"preview", "checker"};
constexpr std::array<std::string_view, 1> kAreaParts{"marker"};
constexpr std::array<std::string_view, 2> kStripParts{"thumb", "checker"};
constexpr std::array<std::string_view, 2> kButtonParts{"swatch", "checker"};

constexpr float kChecker = 6;        // the checkerboard's square
constexpr float kMarker = 12;        // the area's ring
constexpr float kThumbWidth = 6;     // a strip's thumb
constexpr float kInkReach = 12;      // how far the marker, thumbs and their shadows reach out
constexpr float kMaxIntensity = 10;  // stops
// The largest hue: Hsv's h is in [0, 360).
const float kMaxHue = std::nextafter(360.f, 0.f);
constexpr float kSpacing = 8;

float finite01(float v) { return std::isnan(v) ? 0.f : std::clamp(v, 0.f, 1.f); }

Rect outset(Rect r, float by) { return {r.x - by, r.y - by, r.w + 2 * by, r.h + 2 * by}; }

Rect unite(Rect a, Rect b) {
    const float x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
    const float x1 = std::max(a.x + a.w, b.x + b.w), y1 = std::max(a.y + a.h, b.y + b.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

bool drawsShadow(const Style& s) {
    return s.shadow && s.shadow->color.a > 0 && std::isfinite(s.shadow->blur) &&
           std::isfinite(s.shadow->offset.x) && std::isfinite(s.shadow->offset.y);
}

void strokeBorder(Painter& p, Rect r, const Style& s) {
    if (s.borderWidth > 0 && s.border.a > 0) p.strokeRoundedRect(r, s.radius, s.borderWidth, s.border);
}

// A shape box: its shadow, background and border (ColorArea's marker without a mark image).
void paintShapeBox(Painter& p, Rect r, const Style& s) {
    if (drawsShadow(s)) p.shadow(r, s.radius, s.shadow->blur, s.shadow->offset, s.shadow->color);
    if (s.background.a > 0) p.fillRoundedRect(r, s.radius, s.background);
    strokeBorder(p, r, s);
}

// A part's box (style s, slot `slot` of w): its shadow, then through its effects its skin or
// background, and its border.
void paintBox(Painter& p, const Widget& w, detail::PartSlot slot, Rect r, const Style& s) {
    if (drawsShadow(s)) p.shadow(r, s.radius, s.shadow->blur, s.shadow->offset, s.shadow->color);
    detail::PartEffects fx(p, w, slot, r, s);
    detail::paintSkinOrFill(p, w, slot, r, s, s.radius);
    strokeBorder(p, r, s);
}

// The checkerboard under translucent colours (the "checker" part, slot `slot` of w): its skin
// over r, or else its background with its foreground on alternate kChecker squares, clipped to r.
// A skin cross-fades with the squares as its fallback. The squares are counted from r's left, or from
// its right when `fromRight`.
void paintChecker(Painter& p, const Widget& w, detail::PartSlot slot, Rect r, const Style& s, bool fromRight) {
    if (r.empty()) return;
    detail::PartEffects fx(p, w, slot, r, s);
    // Without a skin the squares always draw; in a cross-fade they count only when visible.
    const bool shows = s.background.a > 0 || s.foreground.a > 0 || !(s.skin || s.skinFrom);
    detail::paintSkinOr(p, w, slot, r, s, shows, [&] {
        p.fillRect(r, s.background);
        if (s.foreground.a == 0) return;
        p.pushClip(r);
        int row = 0;
        for (float y = r.y; y < r.y + r.h; y += kChecker, ++row)
            for (float x = r.x + (row % 2 ? kChecker : 0.f); x < r.x + r.w; x += 2 * kChecker)
                p.fillRect(detail::mirrorIf(fromRight, r, {x, y, kChecker, kChecker}), s.foreground);
        p.popClip();
    });
}

// Sets a flag for its scope; a throwing handler cannot leave it set.
struct ScopedFlag {
    bool& flag;
    explicit ScopedFlag(bool& f) : flag(f) { flag = true; }
    ~ScopedFlag() { flag = false; }
    ScopedFlag(const ScopedFlag&) = delete;
    ScopedFlag& operator=(const ScopedFlag&) = delete;
};

// A fraction in [0, 1] as whole percent (accessibility values).
int percentOf(float f) { return static_cast<int>(std::lround(finite01(f) * 100.f)); }

// A colour's accessible value: its hex, with alpha when it is below 1.
std::string hexValue(ColorF c) { return formatHexColor(c, c.a < 1); }

Color opaque(Color c) {
    c.a = 255;
    return c;
}

ColorF sanitize(ColorF c, float maxComponent) {
    auto ch = [maxComponent](float v) { return std::isnan(v) ? 0.f : std::clamp(v, 0.f, maxComponent); };
    return {ch(c.r), ch(c.g), ch(c.b), finite01(c.a)};
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// The hex digits of a #RGB.. text without the '#' and spaces, or empty when it is not one.
std::string_view hexDigits(std::string_view t) {
    while (!t.empty() && t.front() == ' ') t.remove_prefix(1);
    while (!t.empty() && t.back() == ' ') t.remove_suffix(1);
    if (!t.empty() && t.front() == '#') t.remove_prefix(1);
    if (t.size() != 3 && t.size() != 4 && t.size() != 6 && t.size() != 8) return {};
    for (char c : t)
        if (hexDigit(c) < 0) return {};
    return t;
}

}  // namespace

// --- HSV and hex ---------------------------------------------------------------------------------

Hsv toHsv(ColorF c) {
    const float r = finite01(c.r), g = finite01(c.g), b = finite01(c.b);
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
    const float d = mx - mn;
    Hsv out{0, mx > 0 ? d / mx : 0.f, mx};
    if (d > 0) {
        float h;
        if (mx == r) h = (g - b) / d;
        else if (mx == g) h = 2 + (b - r) / d;
        else h = 4 + (r - g) / d;
        h *= 60;
        if (h < 0) h += 360;
        out.h = h >= 360 ? 0.f : h;
    }
    return out;
}

ColorF fromHsv(Hsv hsv, float alpha) {
    float h = std::isfinite(hsv.h) ? std::fmod(hsv.h, 360.f) : 0.f;
    if (h < 0) h += 360;
    const float s = finite01(hsv.s), v = finite01(hsv.v);
    const float c = v * s;
    const float hp = h / 60;
    const float x = c * (1 - std::fabs(std::fmod(hp, 2.f) - 1));
    float r = 0, g = 0, b = 0;
    switch (static_cast<int>(hp) % 6) {
    case 0: r = c; g = x; break;
    case 1: r = x; g = c; break;
    case 2: g = c; b = x; break;
    case 3: g = x; b = c; break;
    case 4: r = x; b = c; break;
    default: r = c; b = x; break;
    }
    const float m = v - c;
    return {r + m, g + m, b + m, finite01(alpha)};
}

std::optional<ColorF> parseHexColor(std::string_view text) {
    const std::string_view d = hexDigits(text);
    if (d.empty()) return std::nullopt;
    const bool shortForm = d.size() <= 4;
    auto channel = [&](std::size_t i) {
        const int v = shortForm ? hexDigit(d[i]) * 17 : hexDigit(d[2 * i]) * 16 + hexDigit(d[2 * i + 1]);
        return static_cast<float>(v) / 255.f;
    };
    const bool alpha = d.size() == 4 || d.size() == 8;
    return ColorF{channel(0), channel(1), channel(2), alpha ? channel(3) : 1.f};
}

std::string formatHexColor(ColorF c, bool withAlpha) {
    static constexpr char kDigits[] = "0123456789ABCDEF";
    const Color b = c.toColor();
    std::string out = "#";
    for (std::uint8_t v : {b.r, b.g, b.b, b.a}) {
        out += kDigits[v >> 4];
        out += kDigits[v & 15];
    }
    if (!withAlpha) out.resize(7);
    return out;
}

// --- The area and the strips ---------------------------------------------------------------------

namespace detail {

// A press-drag control of a ColorPicker: the pointer is captured on a primary press (as
// Slider's), and the drag is one picker session.
class ColorControl : public Widget {
public:
    explicit ColorControl(ColorPicker& p) : picker_(&p) {}
    bool focusable() const override { return true; }

    bool handleEvent(const Event& e) override {
        if (auto* p = std::get_if<PointerEvent>(&e)) return handlePointer(*p);
        if (auto* k = std::get_if<KeyEvent>(&e); k && k->down) return handleKey(*k);
        return false;
    }

    Rect inkBounds() const override { return unite(Widget::inkBounds(), outset(bounds(), kInkReach)); }

protected:
    // The state for a pointer at `pos` (window layout units).
    virtual void pointAt(Vec2 pos) = 0;
    virtual bool handleKey(const KeyEvent& k) = 0;
    ColorPicker& picker() const { return *picker_; }

    bool cancelPointerGesture() override {
        if (!dragging_) return false;
        dragging_ = false;
        picker_->endGesture(false);
        return true;
    }
    void captureDropped(PointerType type, std::uint64_t id) override {
        if (!dragging_ || type != dragType_ || id != dragId_) return;
        dragging_ = false;  // no user code here: editEnded(true) in afterLayout()
        endOwed_ = true;
        requestAfterLayout();
    }
    void afterLayout() override {
        // Only its own session: another control's press may have ended that and opened one since.
        if (std::exchange(endOwed_, false)) picker_->endGestureOf(*this);
    }

private:
    bool handlePointer(const PointerEvent& p) {
        switch (p.action) {
        case PointerAction::Down: {
            if (p.button != 0) return false;
            // Another pointer is consumed without taking over while the first holds its capture.
            if (dragging_ && (dragType_ != p.type || dragId_ != p.pointerId)) {
                PointerEvent first = p;
                first.type = dragType_;
                first.pointerId = dragId_;
                if (holdsCapture(first)) return true;
                dragging_ = false;
                picker_->endGesture(true);
            }
            // A lost capture's session ends now, not at the next layout, during this press.
            if (std::exchange(endOwed_, false)) picker_->endGestureOf(*this);
            // A typed hex or channel entry is committed first, as its own session, so its blur
            // commit neither nests in the drag's session nor is dropped by it.
            picker_->flushEntries();
            // Handlers may have hidden, disabled or removed this control (the capture is gone).
            if (removalPendingFor(*this) || !capturePointer(p)) return true;
            detail::HoldHook::continuousDrag(*this);  // held still then dragged, it keeps dragging
            dragging_ = true;
            dragType_ = p.type;
            dragId_ = p.pointerId;
            picker_->beginGesture(*this);
            pointAt(p.pos);
            return true;
        }
        case PointerAction::Move:
            if (!dragging_ || dragType_ != p.type || dragId_ != p.pointerId) return false;
            pointAt(p.pos);
            return true;
        case PointerAction::Up:
        case PointerAction::Cancel:
            if (!dragging_ || dragType_ != p.type || dragId_ != p.pointerId) return false;
            dragging_ = false;
            picker_->endGesture(true);
            return true;
        default: return false;
        }
    }

    ColorPicker* picker_;
    bool dragging_ = false;
    bool endOwed_ = false;
    PointerType dragType_ = PointerType::Mouse;
    std::uint64_t dragId_ = 0;
};

// The saturation-value area: saturation to the right, value upward, over the picker's hue. A scale
// of its own, as the strips are: nothing in it is turned in a right-to-left layout.
class ColorArea final : public ColorControl {
public:
    using ColorControl::ColorControl;
    Size measure(Size) override { return {ColorPicker::kAreaWidth, ColorPicker::kAreaHeight}; }
    std::string_view typeName() const override { return "ColorArea"; }

protected:
    std::span<const std::string_view> styleParts() const override { return kAreaParts; }

    void pointAt(Vec2 pos) override {
        const Rect b = bounds();
        Hsv h = picker().hsv_;
        h.s = b.w > 0 ? std::clamp((pos.x - b.x) / b.w, 0.f, 1.f) : 0.f;
        h.v = b.h > 0 ? 1 - std::clamp((pos.y - b.y) / b.h, 0.f, 1.f) : 0.f;
        picker().gestureTo(picker().fromHsvState(h, picker().color_.a));
    }

    bool handleKey(const KeyEvent& k) override {
        const float step = k.mods.shift ? 0.1f : 0.01f;
        switch (k.key) {
        case Key::Left: moveBy(-step, 0); break;
        case Key::Right: moveBy(step, 0); break;
        case Key::Up: moveBy(0, step); break;
        case Key::Down: moveBy(0, -step); break;
        default: return false;
        }
        return true;
    }

    // A Slider over the value axis; the saturation axis is reachable by Left and Right only
    // (one accessible range per node).
    void describeAccessibility(AccessInfo& out) const override {
        ColorControl::describeAccessibility(out);
        out.actions.remove(AccessAction::Activate);  // activate() does nothing
        out.role = AccessRole::Slider;
        if (out.name.empty()) out.name = stringsOf(*this).get(StringId::ColorAreaName);
        const Hsv h = picker().hsv_;
        out.range = AccessRange{0, 1, h.v, 0.01};
        const WholeNumber s(percentOf(h.s)), v(percentOf(h.v));
        StringsInto::format(out.value, stringsOf(*this), StringId::ColorAreaValue, {{"s", s.text()}, {"v", v.text()}});
        if (enabled()) {
            out.actions.add(AccessAction::Increment);
            out.actions.add(AccessAction::Decrement);
        }
    }

    // Increment and Decrement are Up and Down: the value by 0.01, through the same moveBy.
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override {
        if (action != AccessAction::Increment && action != AccessAction::Decrement)
            return ColorControl::performAccessibilityAction(action, args);
        if (!enabled()) return false;
        moveBy(0, action == AccessAction::Increment ? 0.01f : -0.01f);
        return true;
    }

    void paintContent(Painter& p) override {
        const Style& s = style();
        const Rect b = bounds();
        const Rect in = b.inset(Insets::all(std::max(0.f, s.borderWidth)));
        const Color hue = fromHsv({picker().hsv_.h, 1, 1}).toColor();
        const Color white{255, 255, 255, 255}, black{0, 0, 0, 255}, clear{0, 0, 0, 0};
        // Two 1D layers, so no diagonal seam shows: white to the hue, then clear to black.
        p.fillGradient(in, white, hue, white, hue);
        p.fillGradient(in, clear, clear, black, black);
        strokeBorder(p, b, s);
        const Hsv h = picker().hsv_;
        const Vec2 c{b.x + h.s * b.w, b.y + (1 - h.v) * b.h};
        // Part "marker" is a mark: its image replaces the whole box.
        const Rect m{c.x - kMarker * 0.5f, c.y - kMarker * 0.5f, kMarker, kMarker};
        const Style& ms = partStyle(0);
        detail::paintMark(p, *this, 1, m, ms, [&] { paintShapeBox(p, m, ms); });
    }

private:
    // The arrow keys' edit: saturation and value moved by ds and dv, clamped to [0, 1].
    void moveBy(float ds, float dv) {
        Hsv h = picker().hsv_;
        h.s = std::clamp(h.s + ds, 0.f, 1.f);
        h.v = std::clamp(h.v + dv, 0.f, 1.f);
        picker().edit(picker().fromHsvState(h, picker().color_.a), nullptr);
    }
};

// The hue strip (tag "hue") or the alpha strip (tag "alpha"), left to right.
class ColorStrip final : public ColorControl {
public:
    ColorStrip(ColorPicker& p, bool alpha) : ColorControl(p), alpha_(alpha) { setTag(alpha ? "alpha" : "hue"); }
    Size measure(Size) override { return {ColorPicker::kAreaWidth, ColorPicker::kStripHeight}; }
    std::string_view typeName() const override { return "ColorStrip"; }

protected:
    std::span<const std::string_view> styleParts() const override { return kStripParts; }

    void pointAt(Vec2 pos) override {
        const Rect b = bounds();
        const float t = b.w > 0 ? std::clamp((pos.x - b.x) / b.w, 0.f, 1.f) : 0.f;
        set(alpha_ ? t : t * 360);
    }

    bool handleKey(const KeyEvent& k) override {
        int dir = 0;
        if (k.key == Key::Left) dir = -1;
        else if (k.key == Key::Right) dir = 1;
        else return false;
        stepBy(dir, k.mods.shift);
        return true;
    }

    // A Slider named "Hue" or "Alpha" (alpha_, the flag its tag comes from).
    void describeAccessibility(AccessInfo& out) const override {
        ColorControl::describeAccessibility(out);
        out.actions.remove(AccessAction::Activate);  // activate() does nothing
        out.role = AccessRole::Slider;
        const ColorPicker& pk = picker();
        if (alpha_) {
            if (out.name.empty()) out.name = stringsOf(*this).get(StringId::ColorAlpha);
            out.range = AccessRange{0, 1, pk.color_.a, 0.01};
            percentText(out.value, stringsOf(*this), percentOf(pk.color_.a));
        } else {
            if (out.name.empty()) out.name = stringsOf(*this).get(StringId::ColorHue);
            out.range = AccessRange{0, 360, pk.hsv_.h, 1};
            degreesText(out.value, stringsOf(*this), StringId::ColorHueDegrees, std::lround(pk.hsv_.h));
        }
        if (enabled()) {
            out.actions.add(AccessAction::Increment);
            out.actions.add(AccessAction::Decrement);
        }
    }

    // Increment and Decrement are Right and Left: the same stepBy.
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override {
        if (action != AccessAction::Increment && action != AccessAction::Decrement)
            return ColorControl::performAccessibilityAction(action, args);
        if (!enabled()) return false;
        stepBy(action == AccessAction::Increment ? 1 : -1, false);
        return true;
    }

private:
    // The arrow keys' edit: hue by 1 or alpha by 0.01 (ten times that when `big`) in `dir`.
    void stepBy(int dir, bool big) {
        const float step = (alpha_ ? 0.01f : 1.f) * (big ? 10.f : 1.f);
        const float now = alpha_ ? picker().color_.a : picker().hsv_.h;
        const float next = std::clamp(now + static_cast<float>(dir) * step, 0.f, alpha_ ? 1.f : kMaxHue);
        ColorPicker& pk = picker();
        if (alpha_) {
            ColorPicker::State s = pk.current();
            s.color.a = next;
            pk.edit(s, nullptr);
        } else {
            Hsv h = pk.hsv_;
            h.h = next;
            pk.edit(pk.fromHsvState(h, pk.color_.a), nullptr);
        }
    }

protected:
    void paintContent(Painter& p) override {
        const Style& s = style();
        const Rect b = bounds();
        const Rect in = b.inset(Insets::all(std::max(0.f, s.borderWidth)));
        ColorPicker& pk = picker();
        float t;
        if (alpha_) {
            paintChecker(p, *this, 2, in, partStyle(1), false);
            const Color c = pk.base().toColor();
            Color from = c, to = c;
            from.a = 0;
            to.a = 255;
            p.fillGradient(in, from, to, from, to);
            t = pk.color_.a;
        } else {
            // Six 1D segments: red, yellow, green, cyan, blue, magenta, red.
            for (int i = 0; i < 6; ++i) {
                const float x0 = in.x + in.w * static_cast<float>(i) / 6;
                const float x1 = in.x + in.w * static_cast<float>(i + 1) / 6;
                const Color a = fromHsv({60.f * static_cast<float>(i), 1, 1}).toColor();
                const Color z = fromHsv({60.f * static_cast<float>(i + 1), 1, 1}).toColor();
                p.fillGradient({x0, in.y, x1 - x0, in.h}, a, z, a, z);
            }
            t = pk.hsv_.h / 360;
        }
        strokeBorder(p, b, s);
        const float cx = std::clamp(b.x + std::clamp(t, 0.f, 1.f) * b.w, b.x + kThumbWidth * 0.5f,
                                    std::max(b.x + kThumbWidth * 0.5f, b.x + b.w - kThumbWidth * 0.5f));
        paintBox(p, *this, 1, {cx - kThumbWidth * 0.5f, b.y, kThumbWidth, b.h}, partStyle(0));
    }

private:
    void set(float v) {
        ColorPicker& pk = picker();
        if (alpha_) {
            ColorPicker::State s = pk.current();
            s.color.a = v;
            pk.gestureTo(s);
        } else {
            Hsv h = pk.hsv_;
            h.h = v;
            pk.gestureTo(pk.fromHsvState(h, pk.color_.a));
        }
    }

    bool alpha_;
};

// A host swatch: a Button that draws its colour (accessibility label "Swatch", which the picker gives
// it: ColorPicker::refreshSwatchTexts).
class SwatchButton final : public Button {
public:
    explicit SwatchButton(ColorF c) : Button(""), color_(c) {
        layout().preferred = Size{20, 20};
    }
    ColorF color() const { return color_; }
    void describeAccessibility(AccessInfo& out) const override {
        Button::describeAccessibility(out);
        out.value = hexValue(color_);
    }

protected:
    void paintContent(Painter& p) override {
        const Rect r = bounds().inset(Insets::all(3));
        const Color c = color_.toColor();
        p.fillRect(r, c);
    }

private:
    ColorF color_;
};

// The old ("Original") or new ("Current") preview: a plain box (typeName "Widget") the picker
// paints over; a click on the old one restores it (ColorPicker::handleEvent). Accessible as a
// Button valued by its colour's hex; Activate on the old one is that click's edit.
class ColorPreview final : public Widget {
public:
    ColorPreview(ColorPicker& p, bool original) : picker_(&p), original_(original) {}

    void describeAccessibility(AccessInfo& out) const override {
        Widget::describeAccessibility(out);
        out.role = AccessRole::Button;
        out.value = hexValue(original_ ? picker_->original_ : picker_->color_);
        if (original_ && enabled()) out.actions.add(AccessAction::Activate);
    }
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override {
        if (action != AccessAction::Activate || !original_) return Widget::performAccessibilityAction(action, args);
        if (!enabled()) return false;
        picker_->edit(picker_->fromColor(picker_->original_), nullptr);
        return true;
    }

private:
    ColorPicker* picker_;
    bool original_;
};

// ColorButton's popup: Escape, Back and B cancel the button's session, Enter commits it, and a
// close by anything else ends it committed (from the button's afterLayout()).
class ColorPopup final : public Popup {
public:
    ColorButton* button = nullptr;

    // Dismissible, so a screen reader lists it: it needs a name.
    void describeAccessibility(AccessInfo& out) const override {
        Popup::describeAccessibility(out);
        if (out.name.empty()) out.name = stringsOf(*this).get(StringId::ColorPickerName);
    }

    // Enter commits, except on a Button (a swatch) or a Dropdown (the mode), which it activates.
    bool handleEvent(const Event& e) override {
        auto* k = std::get_if<KeyEvent>(&e);
        if (!k || !k->down || k->repeat || k->key != Key::Enter || !button) return Popup::handleEvent(e);
        const Widget* f = window() ? window()->focusedWidget() : nullptr;
        if (dynamic_cast<const Button*>(f) || dynamic_cast<const Dropdown*>(f)) return false;
        button->close(true);
        return true;
    }

protected:
    void dismissByKey() override {
        if (button) button->close(false);
        else close();
    }
    void openChanged() override {
        if (button && !isOpen()) button->popupDropped();
    }
};

}  // namespace detail

// --- ColorPicker ---------------------------------------------------------------------------------

ColorPicker::ColorPicker() : ownTexts_(std::make_unique<detail::OwnTextList>()) {
    detail::OwnTextList& texts = *ownTexts_;  // worded at the end
    root_ = &add<Column>();
    root_->setSpacing(kSpacing);
    area_ = &root_->add<detail::ColorArea>(*this);
    hueStrip_ = &root_->add<detail::ColorStrip>(*this, false);
    alphaStrip_ = &root_->add<detail::ColorStrip>(*this, true);

    auto& top = root_->add<Row>();
    top.setSpacing(kSpacing);
    auto& previews = top.add<Row>();
    previews.layout().crossAlign = Align::Center;
    originalBox_ = &previews.add<detail::ColorPreview>(*this, true);
    originalBox_->layout().preferred = Size{24, 24};
    currentBox_ = &previews.add<detail::ColorPreview>(*this, false);
    currentBox_->layout().preferred = Size{24, 24};
    texts.label(*originalBox_, StringId::ColorOriginal);
    texts.label(*currentBox_, StringId::ColorCurrent);
    hex_ = &top.add<TextField>();
    hex_->setTextDirection(TextDirection::LeftToRight);
    texts.name(*hex_, StringId::ColorHex);
    hex_->layout().preferred.w = 96;
    hex_->layout().stretch = 1;
    // Enter, and the edits that no blur follows: SetText, and text dragged out without the focus.
    hex_->onCommit([this](const std::string&) { commitHex(); });
    hex_->blurred.connect([this] {
        if (hex_->text() == hexShown_) return;
        hexCommitOwed_ = true;  // a blur may come from a removal: the commit waits for afterLayout()
        requestAfterLayout();
    });
    modeBox_ = &top.add<Dropdown>(std::vector<std::string>{std::string(Strings::english(StringId::ColorModelRgb)),
                                                           std::string(Strings::english(StringId::ColorModelHsv))});
    modeBox_->setSelected(0);
    texts.add(*modeBox_, [box = modeBox_](const Strings& s) {
        box->setOwnItem(0, s.get(StringId::ColorModelRgb));
        box->setOwnItem(1, s.get(StringId::ColorModelHsv));
    });
    texts.name(*modeBox_, StringId::ColorModel);
    modeBox_->onChange([this](std::size_t i) { setMode(static_cast<int>(i)); });

    auto& channels = root_->add<Row>();
    channels.setSpacing(4);
    for (std::size_t i = 0; i < fields_.size(); ++i) {
        labels_[i] = &channels.add<DragLabel>("");
        labels_[i]->layout().crossAlign = Align::Center;
        auto& nf = channels.add<NumberField>();
        labels_[i]->setTarget(&nf);
        nf.layout().preferred.w = 48;
        nf.layout().stretch = 1;
        fields_[i] = &nf;
        // The spoken names; the letters are what the labels show. Of the first three, by mode.
        texts.add(*labels_[i], [this, i](const Strings& s) { detail::OwnText::text(*labels_[i], s.get(letterOf(i))); });
        texts.add(nf, [this, &nf, i](const Strings& s) { detail::OwnText::name(nf, s.get(nameOf(i))); });
        const int index = static_cast<int>(i);
        nf.onEditBegun([this] { editBegun.emit(); })
            .onValueChanged([this, index](double v) { channelChanged(index, v); })
            .onEditEnded([this](bool c) { editEnded.emit(c); });
    }

    intensityRow_ = &root_->add<Row>();
    intensityRow_->setSpacing(4);
    auto& il = intensityRow_->add<DragLabel>("");
    texts.text(il, StringId::ColorIntensityLabel);
    il.layout().crossAlign = Align::Center;
    intensityField_ = &intensityRow_->add<NumberField>();
    intensityField_->layout().stretch = 1;
    texts.name(*intensityField_, StringId::ColorIntensity);
    il.setTarget(intensityField_);
    intensityField_->setRange(-kMaxIntensity, kMaxIntensity).setDecimals(2);
    intensityField_->onEditBegun([this] { editBegun.emit(); })
        .onValueChanged([this](double v) { channelChanged(4, v); })
        .onEditEnded([this](bool c) { editEnded.emit(c); });
    intensityRow_->setVisible(false, Transition::Immediate);

    swatchRow_ = &root_->add<Row>();
    swatchRow_->setSpacing(4);
    swatchRow_->setVisible(false, Transition::Immediate);

    configureFields();
    refreshTexts();
    syncControls(nullptr);
}

ColorPicker::~ColorPicker() = default;

StringId ColorPicker::letterOf(std::size_t field) const {
    static constexpr std::array<StringId, 3> kRgb{StringId::ColorLetterRed, StringId::ColorLetterGreen,
                                                  StringId::ColorLetterBlue};
    static constexpr std::array<StringId, 3> kHsv{StringId::ColorLetterHue, StringId::ColorLetterSaturation,
                                                  StringId::ColorLetterValue};
    return field == 3 ? StringId::ColorLetterAlpha : mode_ == 0 ? kRgb[field] : kHsv[field];
}

StringId ColorPicker::nameOf(std::size_t field) const {
    static constexpr std::array<StringId, 3> kRgb{StringId::ColorRed, StringId::ColorGreen, StringId::ColorBlue};
    static constexpr std::array<StringId, 3> kHsv{StringId::ColorHue, StringId::ColorSaturation, StringId::ColorValue};
    return field == 3 ? StringId::ColorAlpha : mode_ == 0 ? kRgb[field] : kHsv[field];
}

void ColorPicker::refreshTexts() {
    detail::noteTable(textsFrom_, *this);
    ownTexts_->refresh(detail::stringsOf(*this));
    refreshSwatchTexts();
}

// Apart from ownTexts_, which would keep an entry for every swatch there ever was.
void ColorPicker::refreshSwatchTexts() {
    if (!swatchRow_) return;
    const Strings& strings = detail::stringsOf(*this);
    for (const auto& c : swatchRow_->children())
        if (dynamic_cast<detail::SwatchButton*>(c.get()))
            detail::OwnText::label(*c, strings.get(StringId::ColorSwatch));
}

void ColorPicker::stringsChanged() { refreshTexts(); }

Rect ColorPicker::areaRect() const { return area_->bounds(); }
Rect ColorPicker::hueRect() const { return hueStrip_->bounds(); }
Rect ColorPicker::alphaRect() const { return alphaStrip_->visible() ? alphaStrip_->bounds() : Rect{}; }

void ColorPicker::keepHue(Hsv& h) const {
    if (h.v == 0) {  // black: no hue and no saturation
        h.h = hsv_.h;
        h.s = hsv_.s;
    } else if (h.s == 0) {  // grey: no hue
        h.h = hsv_.h;
    }
}

ColorPicker::State ColorPicker::fromColor(ColorF c) const {
    State s;
    s.color = sanitize(c, hdr_ ? std::exp2(kMaxIntensity) : 1.f);
    const float mx = std::max({s.color.r, s.color.g, s.color.b});
    s.intensity = hdr_ && mx > 1 ? std::min(std::log2(mx), kMaxIntensity) : 0.f;
    const float k = std::exp2(-s.intensity);
    const ColorF b{s.color.r * k, s.color.g * k, s.color.b * k, s.color.a};
    s.hsv = toHsv(b);
    keepHue(s.hsv);
    return s;
}

ColorPicker::State ColorPicker::fromBase(ColorF b) const {
    b = sanitize(b, 1);
    State s;
    s.intensity = intensity_;
    const float k = std::exp2(intensity_);
    s.color = {b.r * k, b.g * k, b.b * k, b.a};
    s.hsv = toHsv(b);
    keepHue(s.hsv);
    return s;
}

ColorPicker::State ColorPicker::fromHsvState(Hsv h, float alpha) const {
    State s;
    s.hsv = {std::clamp(std::isfinite(h.h) ? h.h : 0.f, 0.f, kMaxHue), finite01(h.s), finite01(h.v)};
    s.intensity = intensity_;
    const ColorF b = fromHsv(s.hsv, alpha);
    const float k = std::exp2(intensity_);
    s.color = {b.r * k, b.g * k, b.b * k, b.a};
    return s;
}

ColorF ColorPicker::base() const {
    const float k = std::exp2(-intensity_);
    return {color_.r * k, color_.g * k, color_.b * k, color_.a};
}

void ColorPicker::adopt(const State& s, const Widget* source) {
    color_ = s.color;
    hsv_ = s.hsv;
    intensity_ = s.intensity;
    syncControls(source);
}

void ColorPicker::edit(const State& s, const Widget* source) {
    flushEntries();  // a typed entry is its own session first (a no-op while flushing)
    editNow(s, source);
}

void ColorPicker::editNow(const State& s, const Widget* source) {
    if (s.color == color_) {  // only the hue state moved (a grey's hue, black's saturation)
        adopt(s, source);
        return;
    }
    std::optional<Context::DispatchGuard> guard;  // handlers may remove the picker: it waits
    if (Context* c = context()) guard.emplace(*c);
    const ScopedFlag oneShot{oneShot_};
    editBegun.emit();
    adopt(s, source);
    colorChanged.emit(color_);
    oneShot_ = false;
    editEnded.emit(true);
}

bool ColorPicker::editing() const {
    if (gesture_ || oneShot_) return true;
    for (int i = 0; i < 5; ++i)
        if (channelField(i).editing()) return true;
    return false;
}

void ColorPicker::beginGesture(const Widget& by) {
    if (gesture_) endGesture(true);
    gesture_ = &by;
    gestureStart_ = current();
    editBegun.emit();
}

void ColorPicker::gestureTo(const State& s) {
    if (!gesture_) return;
    const bool differs = !(s.color == color_);
    adopt(s, nullptr);
    if (differs) colorChanged.emit(color_);
}

void ColorPicker::endGesture(bool commit) {
    if (!gesture_) return;
    gesture_ = nullptr;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    if (!commit) {
        const bool differs = !(gestureStart_.color == color_);
        adopt(gestureStart_, nullptr);
        if (differs) colorChanged.emit(color_);
    }
    editEnded.emit(commit);
}

void ColorPicker::endGestureOf(const Widget& by) {
    if (gesture_ == &by) endGesture(true);
}

void ColorPicker::channelChanged(int index, double v) {
    const auto f = static_cast<float>(v);
    State s = current();
    if (index == 3) {
        s.color.a = finite01(f / 100);
    } else if (index == 4) {
        const ColorF b = base();
        s.intensity = std::clamp(f, -kMaxIntensity, kMaxIntensity);
        const float k = std::exp2(s.intensity);
        s.color = {b.r * k, b.g * k, b.b * k, b.a};
    } else if (mode_ == 0) {
        ColorF b = base();
        (index == 0 ? b.r : index == 1 ? b.g : b.b) = static_cast<float>(v / 255);
        s = fromBase(b);
    } else {
        Hsv h = hsv_;
        if (index == 0) h.h = f;
        else if (index == 1) h.s = f / 100;
        else h.v = f / 100;
        s = fromHsvState(h, color_.a);
    }
    const Widget* source = &channelField(index);
    const bool differs = !(s.color == color_);
    adopt(s, source);
    if (differs) colorChanged.emit(color_);
}

void ColorPicker::configureFields() {
    for (std::size_t i = 0; i < 3; ++i) {
        NumberField& nf = *fields_[i];
        if (mode_ == 0) {
            nf.setInteger(true).setRange(0, 255);
        } else {
            nf.setInteger(false).setDecimals(1).setRange(0, i == 0 ? static_cast<double>(kMaxHue) : 100);
        }
    }
    fields_[3]->setInteger(false).setDecimals(1).setRange(0, 100);
}

void ColorPicker::setMode(int mode) {
    if (mode != 0 && mode != 1) return;
    mode_ = mode;
    configureFields();
    // The fields mean something else now, so a name an app gave them ends.
    for (std::size_t i = 0; i < 3; ++i) {
        detail::OwnText::reclaim(*labels_[i], detail::OwnText::Text);
        detail::OwnText::reclaim(*fields_[i], detail::OwnText::Name);
    }
    refreshTexts();
    syncControls(nullptr);
}

void ColorPicker::syncControls(const Widget* source) {
    const ColorF b = base();
    for (std::size_t i = 0; i < 3; ++i) {
        if (fields_[i] == source) continue;
        double v;
        if (mode_ == 0) v = static_cast<double>(i == 0 ? b.r : i == 1 ? b.g : b.b) * 255;
        else v = i == 0 ? hsv_.h : static_cast<double>(i == 1 ? hsv_.s : hsv_.v) * 100;
        fields_[i]->setValue(v);
    }
    if (fields_[3] != source) fields_[3]->setValue(static_cast<double>(color_.a) * 100);
    if (intensityField_ != source) intensityField_->setValue(intensity_);
    showHex();
    invalidateParts();
}

void ColorPicker::invalidateParts() {
    invalidatePaint();
    area_->invalidatePaint();
    hueStrip_->invalidatePaint();
    alphaStrip_->invalidatePaint();
}

void ColorPicker::showHex() {
    hexShown_ = formatHexColor(base(), alphaEnabled_);
    if (hex_->text() != hexShown_) hex_->setText(hexShown_);
}

void ColorPicker::commitHex() {
    hexCommitOwed_ = false;
    const std::string text = hex_->text();
    if (text == hexShown_) return;
    const std::optional<ColorF> c = parseHexColor(text);
    if (!c) {
        showHex();  // reverts, with no signal but the refused commit's Error (the hex field's)
        if (Context* ctx = context()) ctx->emitFeedback(UiFeedback::Error, hex_);
        return;
    }
    ColorF b = *c;
    const std::size_t digits = hexDigits(text).size();
    if (!alphaEnabled_ || (digits != 4 && digits != 8)) b.a = color_.a;
    const State s = fromBase(b);
    if (s.color == color_) {
        showHex();
        return;
    }
    editNow(s, nullptr);  // the hex is the entry being committed: nothing to flush first
}

NumberField& ColorPicker::channelField(int index) const {
    return index == 4 ? *intensityField_ : *fields_[static_cast<std::size_t>(index)];
}

void ColorPicker::flushEntries() {
    if (flushing_) return;  // a handler of one of its sessions flushed again
    const ScopedFlag flushing{flushing_};
    std::optional<Context::DispatchGuard> guard;  // handlers may remove the picker: it waits
    if (Context* c = context()) guard.emplace(*c);
    if (hex_->text() != hexShown_) commitHex();
    hexCommitOwed_ = false;
    for (int i = 0; i < 5; ++i) {
        NumberField& nf = channelField(i);
        if (!detail::NumberText::entry(nf)) continue;
        // As the field's own commit would: evaluate, normalise through setValue (which keeps the
        // entry text, P14), then show the value, so its blur has nothing left to commit.
        const double before = nf.value();
        if (const std::optional<double> v = detail::NumberText::evaluate(nf)) nf.setValue(*v);
        detail::NumberText::dropEntry(nf);
        if (nf.value() == before) continue;
        const ScopedFlag oneShot{oneShot_};
        editBegun.emit();
        channelChanged(i, nf.value());
        oneShot_ = false;
        editEnded.emit(true);
    }
}

void ColorPicker::discardEntries() {
    hexCommitOwed_ = false;
    showHex();
    for (int i = 0; i < 5; ++i)
        if (NumberField& nf = channelField(i); detail::NumberText::entry(nf)) detail::NumberText::dropEntry(nf);
}

void ColorPicker::afterLayout() {
    if (detail::textOutdated(textsFrom_, *this)) refreshTexts();  // built before it was in a window
    // With the focus in the field's menu, the entry goes on.
    if (hexCommitOwed_) {
        if (!hexWait_) hexWait_ = std::make_unique<detail::PopupWait>();
        if (hexWait_->waits(*hex_, [this] { requestAfterLayout(); })) return;
    }
    if (std::exchange(hexCommitOwed_, false) && !hex_->hasFocus()) commitHex();
}

ColorPicker& ColorPicker::setColor(ColorF c) {
    hexCommitOwed_ = false;
    adopt(fromColor(c), nullptr);
    return *this;
}

ColorPicker& ColorPicker::setAlphaEnabled(bool on) {
    alphaEnabled_ = on;
    alphaStrip_->setVisible(on, Transition::Immediate);
    labels_[3]->setVisible(on, Transition::Immediate);
    fields_[3]->setVisible(on, Transition::Immediate);
    showHex();
    return *this;
}

ColorPicker& ColorPicker::setHdr(bool on) {
    if (on == hdr_) return *this;
    hdr_ = on;
    intensityRow_->setVisible(on, Transition::Immediate);
    adopt(fromColor(color_), nullptr);
    return *this;
}

ColorPicker& ColorPicker::setOriginal(ColorF c) {
    original_ = sanitize(c, hdr_ ? std::exp2(kMaxIntensity) : 1.f);
    invalidatePaint();
    return *this;
}

ColorPicker& ColorPicker::setSwatches(std::vector<ColorF> swatches) {
    swatches_ = std::move(swatches);
    if (!swatchRow_) return *this;
    std::vector<Widget*> old;
    for (const auto& c : swatchRow_->children()) old.push_back(c.get());
    for (Widget* w : old) w->remove(Transition::Immediate);
    for (const ColorF& c : swatches_) {
        auto& b = swatchRow_->add<detail::SwatchButton>(c);
        b.onClick([this, c] {
            ColorF next = c;
            if (!alphaEnabled_) next.a = color_.a;
            edit(fromColor(next), nullptr);
        });
    }
    refreshSwatchTexts();
    swatchRow_->setVisible(!swatches_.empty(), Transition::Immediate);
    return *this;
}

Size ColorPicker::measure(Size available) { return root_->measureCached(available); }

void ColorPicker::arrange(Rect r) {
    Widget::arrange(r);
    root_->arrangeCached(r);
    if (detail::textOutdated(textsFrom_, *this)) requestAfterLayout();
}

bool ColorPicker::handleEvent(const Event& e) {
    if (auto* p = std::get_if<PointerEvent>(&e)) {
        if (p->action == PointerAction::Down && p->button == 0 && originalBox_->bounds().contains(p->pos)) {
            edit(fromColor(original_), nullptr);
            return true;
        }
        return false;
    }
    // Escape while a hex entry differs reverts it.
    if (auto* k = std::get_if<KeyEvent>(&e);
        k && k->down && k->key == Key::Escape && hex_->hasFocus() && hex_->text() != hexShown_) {
        showHex();
        return true;
    }
    return false;
}

void ColorPicker::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.role = AccessRole::Group;
}

std::span<const std::string_view> ColorPicker::styleParts() const { return kPickerParts; }

void ColorPicker::paintOverChildren(Painter& p) {
    const Rect o = originalBox_->bounds(), c = currentBox_->bounds();
    if (o.empty() || c.empty()) return;
    const Rect both = unite(o, c);
    // The checker (slot 2), the preview's skin or background (slot 1), then the colours over
    // them, inset by the preview's padding.
    const Style& ps = partStyle(0);
    const bool mirror = detail::rtl(*this);
    paintChecker(p, *this, 2, both, partStyle(1), mirror);
    {
        detail::PartEffects fx(p, *this, 1, both, ps);
        detail::paintSkinOrFill(p, *this, 1, both, ps, ps.radius);
    }
    const Rect in = both.inset(detail::sided(ps.padding, mirror));
    p.fillRect(o.intersect(in), original_.toColor());
    p.fillRect(c.intersect(in), color_.toColor());
    strokeBorder(p, both, ps);
}

// --- ColorButton ---------------------------------------------------------------------------------

ColorButton::ColorButton(ColorF c) : color_(sanitize(c, std::exp2(kMaxIntensity))) {}

// Runs inside Widget::teardown's dispatch scope, so the removal is deferred. Nothing is emitted:
// the popup's close on the anchor's destruction found no afterLayout() to request.
ColorButton::~ColorButton() { forgetPopup(); }

void ColorButton::forgetPopup() {
    if (!popup_) return;
    popup_->button = nullptr;
    pickerChanged_.disconnect();
    popupGone_.disconnect();
    picker_ = nullptr;
    std::exchange(popup_, nullptr)->remove(Transition::Immediate);
}

ColorButton& ColorButton::setColor(ColorF c) {
    color_ = sanitize(c, hdr_ ? std::exp2(kMaxIntensity) : 1.f);
    mixed_ = false;
    if (picker_ && isOpen()) picker_->setColor(color_);
    invalidatePaint();
    return *this;
}

ColorButton& ColorButton::setAlphaEnabled(bool on) {
    alphaEnabled_ = on;
    if (picker_) picker_->setAlphaEnabled(on);
    return *this;
}

ColorButton& ColorButton::setHdr(bool on) {
    hdr_ = on;
    if (picker_) picker_->setHdr(on);
    if (!on) color_ = sanitize(color_, 1);
    invalidatePaint();
    return *this;
}

ColorButton& ColorButton::setMixed(bool on) {
    mixed_ = on;
    invalidatePaint();
    return *this;
}

bool ColorButton::isOpen() const { return popup_ && popup_->isOpen(); }

void ColorButton::buildPopup(Window& win) {
    auto& p = win.overlay().add<detail::ColorPopup>();
    p.button = this;
    auto& scroll = p.add<ScrollArea>();
    scroll.setDirections(true, true);
    picker_ = &scroll.add<ColorPicker>();
    picker_->refreshTexts();  // in the Context's language from the start
    popup_ = &p;
    popupGone_ = p.destroyed.connect([this] {
        popup_ = nullptr;
        picker_ = nullptr;
        pickerChanged_.disconnect();
        popupDropped();
    });
    pickerChanged_ = picker_->colorChanged.connect([this](ColorF c) { pickerChanged(c); });
}

void ColorButton::open() {
    Window* win = window();
    if (isOpen() || !win || !enabled()) return;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    if (session_) {  // the popup went away and the owed end has not run yet: end it now, with
        // the entries the close left pending (their blur commits have not run yet)
        if (picker_) picker_->flushEntries();
        session_ = false;
        endOwed_ = false;
        endSession(true);
    }
    if (!popup_) buildPopup(*win);
    picker_->setHdr(hdr_);
    picker_->setAlphaEnabled(alphaEnabled_);
    picker_->setOriginal(color_);
    picker_->setColor(color_);
    popup_->open(*this, Placement::Below);
    if (!popup_ || !popup_->isOpen()) return;  // refused: the window or this button is being torn down
    session_ = true;
    changed_ = false;
    endOwed_ = false;
    atOpen_ = color_;
    mixedAtOpen_ = mixed_;
    // Opened from the keyboard or a gamepad: the area takes focus, so the arrows edit at once.
    if (win->focusVisible()) picker_->area_->focus();  // last: focus handlers are user code
}

void ColorButton::close(bool commit) {
    if (!session_ || endOwed_) {
        if (isOpen()) popup_->close();
        return;
    }
    std::optional<Context::DispatchGuard> guard;  // handlers may remove this button: it waits
    if (Context* c = context()) guard.emplace(*c);
    // Typed hex and channel entries: committed into the session, or dropped before the close's
    // blur could commit them (into a session re-opened before that commit runs).
    if (picker_) {
        if (commit) picker_->flushEntries();
        else picker_->discardEntries();
    }
    if (!session_) return;  // a handler ended it
    session_ = false;
    if (isOpen()) popup_->close();
    endSession(commit);
}

void ColorButton::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (mixed_) out.states.mixed = true;
    else out.value = hexValue(color_);
    out.states.expandable = true;
    out.states.expanded = isOpen();
}

void ColorButton::activate() {
    if (isOpen()) close(true);
    else open();
}

void ColorButton::pickerChanged(ColorF c) {
    if (!session_) return;  // a late commit after a cancel (an entry blurred by the close)
    color_ = c;
    mixed_ = false;
    invalidatePaint();
    if (!changed_) {
        changed_ = true;
        editBegun.emit();
    }
    colorChanged.emit(color_);
}

void ColorButton::popupDropped() {
    if (!session_ || endOwed_) return;
    endOwed_ = true;
    endWaited_ = false;
    requestAfterLayout();
}

void ColorButton::afterLayout() {
    if (!endOwed_) return;
    // The popup's controls lost focus after it closed: their blur commits run from their own
    // afterLayout() in this round, so the session ends in the next one, with their changes.
    if (!std::exchange(endWaited_, true)) {
        requestAfterLayout();
        return;
    }
    endOwed_ = false;
    if (!session_ || isOpen()) return;  // ended, or re-opened meanwhile: the session goes on
    session_ = false;
    endSession(true);
}

void ColorButton::endSession(bool commit) {
    if (!changed_) return;
    changed_ = false;
    if (!commit) {
        const bool differs = !(color_ == atOpen_);
        color_ = atOpen_;
        mixed_ = mixedAtOpen_;
        invalidatePaint();
        if (differs) colorChanged.emit(color_);
    }
    editEnded.emit(commit);
}

// moveTo closed the popup before the move, so it moves closed.
void ColorButton::windowChanged(Window* /*old*/) {
    Window* win = window();
    if (!popup_ || !win || popup_->window() == win) return;
    if (!popup_->moveTo(win->overlay())) forgetPopup();  // the popup is being removed
}

Size ColorButton::measure(Size) {
    const Insets pad = style().padding;
    return {40 + pad.left + pad.right, 22 + pad.top + pad.bottom};
}

std::span<const std::string_view> ColorButton::styleParts() const { return kButtonParts; }

void ColorButton::paintContent(Painter& p) {
    const bool mirror = detail::rtl(*this);
    const Rect sw = detail::paddedBox(*this, style().padding);
    if (sw.empty()) return;
    // The swatch's skin or background (slot 1), then the colour over it, inset by the swatch's
    // padding (the checker is slot 2).
    const Style& ss = partStyle(0);
    const Style& cs = partStyle(1);
    {
        detail::PartEffects fx(p, *this, 1, sw, ss);
        detail::paintSkinOrFill(p, *this, 1, sw, ss, ss.radius);
    }
    const Rect in = sw.inset(detail::sided(ss.padding, mirror));
    // (A padding covering the swatch leaves only its skin and border.)
    if (!in.empty()) {
        if (mixed_) {
            // A diagonal hatch in the checker's colours.
            p.fillRect(in, cs.background);
            p.pushClip(in);
            for (float x = in.x - in.h; x < in.x + in.w; x += kChecker) {
                const Rect box = detail::mirrorIf(mirror, in, {x, in.y, in.h, in.h});
                const float foot = mirror ? box.x + box.w : box.x, top = mirror ? box.x : x + in.h;
                const Vec2 line[] = {{foot, in.y + in.h}, {top, in.y}};
                p.strokePolyline(line, 1.5f, cs.foreground);
            }
            p.popClip();
        } else {
            const Color c = color_.toColor();
            if (c.a == 255) {
                p.fillRect(in, c);
            } else {
                const float half = std::floor(in.w * 0.5f);
                p.fillRect(detail::mirrorIf(mirror, in, {in.x, in.y, half, in.h}), opaque(c));
                const Rect clear = detail::mirrorIf(mirror, in, {in.x + half, in.y, in.w - half, in.h});
                paintChecker(p, *this, 2, clear, cs, mirror);
                p.fillRect(clear, c);
            }
        }
    }
    strokeBorder(p, sw, ss);
}

}  // namespace wb
