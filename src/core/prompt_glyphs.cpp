#include "prompt_glyphs.hpp"

#include <algorithm>

#include "skin_paint.hpp"
#include "widget_text.hpp"

namespace wb::detail {

namespace {
using K = PromptGlyph::Kind;

PromptGlyph text(std::string_view t, bool pill = false) { return {K::Text, t, pill, GamepadButton::A}; }
PromptGlyph shape(K k) { return {k, {}, false, GamepadButton::A}; }

PromptGlyph xboxGlyph(const Strings& str, GamepadButton b) {
    switch (b) {
    case GamepadButton::A: return text("A");
    case GamepadButton::B: return text("B");
    case GamepadButton::X: return text("X");
    case GamepadButton::Y: return text("Y");
    case GamepadButton::LeftShoulder: return text("LB", true);
    case GamepadButton::RightShoulder: return text("RB", true);
    case GamepadButton::LeftTrigger: return text("LT", true);
    case GamepadButton::RightTrigger: return text("RT", true);
    case GamepadButton::LeftStick: return text("LS", true);
    case GamepadButton::RightStick: return text("RS", true);
    case GamepadButton::Start: return text(str.get(StringId::PromptXboxMenu), true);
    case GamepadButton::Back: return text(str.get(StringId::PromptXboxView), true);
    case GamepadButton::Guide: return text(str.get(StringId::PromptXboxGuide), true);
    case GamepadButton::Misc: return text(str.get(StringId::PromptXboxShare), true);
    case GamepadButton::Touchpad: return text(str.get(StringId::PromptTouchpad), true);
    default: return {K::Dpad, {}, false, b};
    }
}

PromptGlyph playStationGlyph(const Strings& str, GamepadButton b) {
    switch (b) {
    case GamepadButton::A: return shape(K::Cross);
    case GamepadButton::B: return shape(K::Circle);
    case GamepadButton::X: return shape(K::Square);
    case GamepadButton::Y: return shape(K::Triangle);
    case GamepadButton::LeftShoulder: return text("L1", true);
    case GamepadButton::RightShoulder: return text("R1", true);
    case GamepadButton::LeftTrigger: return text("L2", true);
    case GamepadButton::RightTrigger: return text("R2", true);
    case GamepadButton::LeftStick: return text("L3", true);
    case GamepadButton::RightStick: return text("R3", true);
    case GamepadButton::Start: return text(str.get(StringId::PromptPlayStationOptions), true);
    case GamepadButton::Back: return text(str.get(StringId::PromptPlayStationShare), true);
    case GamepadButton::Guide: return text("PS", true);
    case GamepadButton::Misc: return text(str.get(StringId::PromptPlayStationMic), true);
    case GamepadButton::Touchpad: return text(str.get(StringId::PromptTouchpad), true);
    default: return {K::Dpad, {}, false, b};
    }
}

// Positional: the south button reads "B" and the east one "A".
PromptGlyph nintendoGlyph(const Strings& str, GamepadButton b) {
    switch (b) {
    case GamepadButton::A: return text("B");
    case GamepadButton::B: return text("A");
    case GamepadButton::X: return text("Y");
    case GamepadButton::Y: return text("X");
    case GamepadButton::LeftShoulder: return text("L", true);
    case GamepadButton::RightShoulder: return text("R", true);
    case GamepadButton::LeftTrigger: return text("ZL", true);
    case GamepadButton::RightTrigger: return text("ZR", true);
    case GamepadButton::LeftStick: return text("LS", true);
    case GamepadButton::RightStick: return text("RS", true);
    case GamepadButton::Start: return text("+", true);
    case GamepadButton::Back: return text("-", true);
    case GamepadButton::Guide: return text(str.get(StringId::PromptNintendoHome), true);
    case GamepadButton::Misc: return text(str.get(StringId::PromptNintendoCapture), true);
    case GamepadButton::Touchpad: return text(str.get(StringId::PromptTouchpad), true);
    default: return {K::Dpad, {}, false, b};
    }
}
}  // namespace

PromptGlyph promptGlyph(const Strings& strings, InputFamily family, GamepadButton button) {
    switch (family) {
    case InputFamily::PlayStation: return playStationGlyph(strings, button);
    case InputFamily::Nintendo: return nintendoGlyph(strings, button);
    default: return xboxGlyph(strings, button);
    }
}

void paintPromptPlate(Painter& p, const ThemeTokens& tk, Rect box) {
    const float r = std::min(box.w, box.h) / 2;
    p.fillRoundedRect(box, r, tk.palette.surfaceRaised);
    p.strokeRoundedRect(box, r, 1, tk.palette.border);
}

void paintPromptShape(Painter& p, const ThemeTokens& tk, Rect box, const PromptGlyph& g) {
    const Vec2 c{box.x + box.w / 2, box.y + box.h / 2};
    const float h = std::min(box.w, box.h);
    const float s = h * 0.4f;  // half the shape's extent
    const float lw = std::max(1.5f, h * 0.09f);
    const Color ink = tk.palette.text;
    switch (g.kind) {
    case K::Cross: {
        const Vec2 a[] = {{c.x - s * 0.8f, c.y - s * 0.8f}, {c.x + s * 0.8f, c.y + s * 0.8f}};
        const Vec2 b[] = {{c.x + s * 0.8f, c.y - s * 0.8f}, {c.x - s * 0.8f, c.y + s * 0.8f}};
        p.strokePolyline(a, lw, ink);
        p.strokePolyline(b, lw, ink);
        break;
    }
    case K::Circle: {
        const float d = s * 1.7f;
        p.strokeRoundedRect({c.x - d / 2, c.y - d / 2, d, d}, d / 2, lw, ink);
        break;
    }
    case K::Square: {
        const float d = s * 1.6f;
        p.strokeRoundedRect({c.x - d / 2, c.y - d / 2, d, d}, 0, lw, ink);
        break;
    }
    case K::Triangle: {
        const float d = s * 0.95f;
        const Vec2 t[] = {{c.x, c.y - d}, {c.x + d, c.y + d * 0.7f}, {c.x - d, c.y + d * 0.7f}, {c.x, c.y - d}};
        p.strokePolyline(t, lw, ink);
        break;
    }
    case K::Dpad: {
        // A plus of four arms; the arm of the button is filled with the text colour, the rest
        // with the rim colour.
        const float thick = s * 0.62f, reach = s;
        const struct { GamepadButton b; Rect r; } arms[] = {
            {GamepadButton::DPadUp, {c.x - thick / 2, c.y - reach, thick, reach - thick / 2}},
            {GamepadButton::DPadDown, {c.x - thick / 2, c.y + thick / 2, thick, reach - thick / 2}},
            {GamepadButton::DPadLeft, {c.x - reach, c.y - thick / 2, reach - thick / 2, thick}},
            {GamepadButton::DPadRight, {c.x + thick / 2, c.y - thick / 2, reach - thick / 2, thick}}};
        p.fillRect({c.x - thick / 2, c.y - thick / 2, thick, thick}, tk.palette.border);
        for (const auto& a : arms)
            p.fillRoundedRect(a.r, 1, a.b == g.button ? tk.palette.text : tk.palette.border);
        break;
    }
    case K::Text: break;
    }
}

namespace {
constexpr float kPillPadEm = 0.7f;  // text padding in a pill or keycap, in icon heights

// The name of a glyph that is drawn, for screen readers.
StringId shapeName(PromptGlyph::Kind k) {
    switch (k) {
    case K::Circle: return StringId::PromptCircle;
    case K::Square: return StringId::PromptSquare;
    case K::Triangle: return StringId::PromptTriangle;
    default: return StringId::PromptCross;
    }
}

StringId dpadName(GamepadButton b) {
    switch (b) {
    case GamepadButton::DPadUp: return StringId::PromptDpadUp;
    case GamepadButton::DPadDown: return StringId::PromptDpadDown;
    case GamepadButton::DPadLeft: return StringId::PromptDpadLeft;
    default: return StringId::PromptDpadRight;
    }
}
}  // namespace

PromptShown resolvePrompt(const Theme& th, const Strings& strings, InputFamily family,
                          const std::optional<GamepadButton>& button, const std::optional<Shortcut>& key) {
    PromptShown s;
    s.family = family;
    using SK = PromptShown::Kind;
    switch (family) {
    case InputFamily::KeyboardMouse:
        if (!key) break;
        if (const NineSlice* icon = th.promptIcon(key->key)) {
            s.kind = SK::ThemeIcon;
            s.icon = icon;
        } else {
            s.kind = SK::Keycap;
        }
        break;
    case InputFamily::Touch:
        if (button)
            if (const NineSlice* icon = th.promptIcon(InputFamily::Touch, *button)) {
                s.kind = SK::ThemeIcon;
                s.icon = icon;
            }
        break;
    default:
        if (!button) break;
        if (const NineSlice* icon = th.promptIcon(family, *button)) {
            s.kind = SK::ThemeIcon;
            s.icon = icon;
        } else {
            s.kind = SK::Glyph;
            s.glyph = promptGlyph(strings, family, *button);
        }
        break;
    }
    return s;
}

float promptIconWidth(const Widget& w, const Style& font, const PromptShown& s, std::string_view keyText, float h) {
    using SK = PromptShown::Kind;
    const TextOptions none;
    switch (s.kind) {
    case SK::Nothing: return 0;
    case SK::Keycap: return std::max(h, measureText(w, font, keyText, none).w + h * kPillPadEm);
    case SK::Glyph:
        if (s.glyph.kind == K::Text && s.glyph.pill)
            return std::max(h, measureText(w, font, s.glyph.text, none).w + h * kPillPadEm);
        return h;
    case SK::ThemeIcon: return h;
    }
    return h;
}

void paintPromptIcon(Painter& p, const Widget& w, const Style& font, const PromptShown& s, std::string_view keyText,
                     Rect box) {
    using SK = PromptShown::Kind;
    const ThemeTokens& tk = w.theme().tokens();
    const TextOptions none;
    switch (s.kind) {
    case SK::ThemeIcon: paintMarkImage(p, w, 0, *s.icon, box, font, 1.f, false); break;
    case SK::Keycap:
        paintPromptPlate(p, tk, box);
        paintText(p, w, font, keyText, box, tk.palette.text, none, Align::Center);
        break;
    case SK::Glyph:
        paintPromptGlyph(p, tk, box, s.glyph,
                         [&](Rect r, Color c) { paintText(p, w, font, s.glyph.text, r, c, none, Align::Center); });
        break;
    case SK::Nothing: break;
    }
}

void promptButtonName(const Strings& strings, InputFamily family, GamepadButton b, std::string& out) {
    const InputFamily f =
        family == InputFamily::KeyboardMouse || family == InputFamily::Touch ? InputFamily::Gamepad : family;
    const PromptGlyph g = promptGlyph(strings, f, b);
    if (g.kind == K::Text) out.assign(g.text);
    else if (g.kind == K::Dpad) out.assign(strings.get(dpadName(b)));
    else out.assign(strings.get(shapeName(g.kind)));
}

}  // namespace wb::detail
