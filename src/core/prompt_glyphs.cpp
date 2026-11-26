#include "prompt_glyphs.hpp"

#include <algorithm>

namespace wb::detail {

namespace {
using K = PromptGlyph::Kind;

PromptGlyph text(std::string_view t, bool pill = false) { return {K::Text, t, pill, GamepadButton::A}; }
PromptGlyph shape(K k) { return {k, {}, false, GamepadButton::A}; }

PromptGlyph xboxGlyph(GamepadButton b) {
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
    case GamepadButton::Start: return text("Menu", true);
    case GamepadButton::Back: return text("View", true);
    case GamepadButton::Guide: return text("Guide", true);
    case GamepadButton::Misc: return text("Share", true);
    case GamepadButton::Touchpad: return text("Pad", true);
    default: return {K::Dpad, {}, false, b};
    }
}

PromptGlyph playStationGlyph(GamepadButton b) {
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
    case GamepadButton::Start: return text("Options", true);
    case GamepadButton::Back: return text("Share", true);
    case GamepadButton::Guide: return text("PS", true);
    case GamepadButton::Misc: return text("Mic", true);
    case GamepadButton::Touchpad: return text("Pad", true);
    default: return {K::Dpad, {}, false, b};
    }
}

// Positional: the south button reads "B" and the east one "A".
PromptGlyph nintendoGlyph(GamepadButton b) {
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
    case GamepadButton::Guide: return text("Home", true);
    case GamepadButton::Misc: return text("Capture", true);
    case GamepadButton::Touchpad: return text("Pad", true);
    default: return {K::Dpad, {}, false, b};
    }
}
}  // namespace

PromptGlyph promptGlyph(InputFamily family, GamepadButton button) {
    switch (family) {
    case InputFamily::PlayStation: return playStationGlyph(button);
    case InputFamily::Nintendo: return nintendoGlyph(button);
    default: return xboxGlyph(button);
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

}  // namespace wb::detail
