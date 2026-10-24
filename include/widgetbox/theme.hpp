#pragma once

#include <bit>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

struct Shadow {
    Vec2 offset{};
    float blur = 0;
    Color color{0, 0, 0, 0};
    friend constexpr bool operator==(const Shadow&, const Shadow&) = default;
};

struct NineSlice {
    TextureId texture{TextureId::Invalid};
    Insets slice{};
    Size textureSize{};
    // The sub-rectangle of the texture to slice, in texture pixels (an atlas entry). Empty means
    // the whole texture, {0, 0, textureSize}.
    Rect region{};
    friend constexpr bool operator==(const NineSlice&, const NineSlice&) = default;
};

// A relative colour: the colour it is applied to, mixed `amount` of the way toward `toward`
// (lerp). amount is cleaned when applied: clamped to [0, 1], NaN means 0.
struct ColorMix {
    Color toward;
    float amount = 0;
    friend bool operator==(const ColorMix&, const ColorMix&) = default;
};

// The keyboard-focus ring. Its inner edge sits `offset` outside the widget bounds (negative
// moves it inside) and it is stroked `width` wide. A transparent colour or a width <= 0 draws
// no ring.
struct FocusRing {
    Color color{0, 0, 0, 0};
    float width = 2, offset = 0;
    friend bool operator==(const FocusRing&, const FocusRing&) = default;
};

struct ThemeTokens {
    struct {
        Color background, surface, surfaceRaised, primary, onPrimary, text, textMuted, border,
            focusRing, danger, success, warning, scrim;
    } palette{};
    float radiusSm = 0, radiusMd = 0, radiusLg = 0;
    // A host token: no built-in rule reads it (the pad tokens below replaced it).
    float spacingUnit = 4;
    // Layout density read by the built-in rules; the defaults reproduce the Layer 1 paddings.
    float controlPadX = 12, controlPadY = 6, itemPadX = 8, itemPadY = 5, panelPad = 12;
    float borderWidth = 1;
    float fontSize = 14;
    std::string fontFamily;
    Shadow elevation1, elevation2;
    float transitionSeconds = 0;
    // Picks the built-in hover and press math in themes::fromTokens: false lightens toward white
    // (dark themes), true darkens toward black (light themes).
    bool isLight = false;
};

// The resolved look of one widget in one state.
struct Style {
    Color background{0, 0, 0, 0}, foreground, border{0, 0, 0, 0};
    float borderWidth = 0, radius = 0;
    Insets padding;
    std::optional<Shadow> shadow;
    std::optional<NineSlice> skin;
    float fontSize = 14;
    float transitionSeconds = 0;
    FocusRing focusRing;
    // The family passed to the FontProvider; empty means the theme's tokens.fontFamily.
    // Weights are picked by family name ("Inter SemiBold").
    std::string fontFamily;
    friend bool operator==(const Style&, const Style&) = default;
};

// Every Style field, optional. A set field overrides the style it is applied to.
// shadow/skin are removed with clearShadow/clearSkin, which win over a value set in the
// same patch. The mixes are relative: they run after every absolute field and tint the colour
// the style holds at that point (so a state rule's mix tints whatever lower-specificity rules
// produced). Member initializers keep partial designated initialization warning-free.
struct StylePatch {
    std::optional<Color> background{}, foreground{}, border{};
    std::optional<float> borderWidth{}, radius{};
    std::optional<Insets> padding{};
    std::optional<Shadow> shadow{};
    std::optional<NineSlice> skin{};
    bool clearShadow = false, clearSkin = false;
    std::optional<float> fontSize{};
    std::optional<float> transitionSeconds{};
    std::optional<ColorMix> backgroundMix{}, foregroundMix{}, borderMix{};
    std::optional<FocusRing> focusRing{};
    std::optional<std::string> fontFamily{};

    void applyTo(Style& s) const;
};

// Colors and floats (the focus ring's colour, width and offset included) interpolate (t clamped
// to [0, 1], NaN means 0, as for Color's lerp and ColorMix amounts); the optionals and
// fontFamily snap at t >= 0.5.
Style lerp(const Style& a, const Style& b, float t);

struct Selector {
    std::string type{};  // empty matches any widget type
    std::string tag{};   // empty matches any tag
    std::uint8_t states = 0;  // WidgetState bits that must all be set
    // The style part this rule styles (Widget::styleParts); empty means the widget itself.
    // A part must match exactly, so part rules and widget rules never mix. It does not
    // count toward specificity.
    std::string part{};

    int specificity() const {
        return (type.empty() ? 0 : 1) + (tag.empty() ? 0 : 10) + std::popcount(states) * 100;
    }
    bool matches(std::string_view widgetType, std::string_view widgetTag, std::uint8_t state,
                 std::string_view widgetPart = {}) const {
        return (type.empty() || type == widgetType) && (tag.empty() || tag == widgetTag) &&
               (state & states) == states && part == widgetPart;
    }
};

// Widgets record the Theme object and generation they resolved against, and re-resolve
// (without animating) on the next Context::update() when either differs. So a theme can be
// mutated in place after setTheme, and the change shows on the next update.
class Theme {
public:
    explicit Theme(ThemeTokens tokens);
    // Copies take the content and a fresh generation.
    Theme(const Theme& other);
    Theme& operator=(const Theme& other);
    ~Theme() = default;

    const ThemeTokens& tokens() const { return tokens_; }
    // Process-unique. Renewed by construction, copying, rule(), setTokens(), clearRules() and
    // assign().
    std::uint64_t generation() const { return generation_; }

    Theme& rule(Selector sel, StylePatch patch);
    // Replaces the tokens. Rules already added (themes::fromTokens' built-in ones included)
    // keep the values they were built with.
    void setTokens(ThemeTokens tokens);
    void clearRules();
    // Every rule's selector, in insertion order (read-only; for tools and tests).
    std::vector<Selector> selectors() const;
    // Replaces the tokens and rules with `other`'s, keeping this object's identity, so every
    // widget that uses this theme re-resolves (hot reload).
    void assign(const Theme& other);

    // Starts from the token defaults (foreground palette.text, border palette.border,
    // fontSize and fontFamily, focus ring {palette.focusRing, 2, 0}), then applies the rules
    // matching (type, tag, state, part) in ascending specificity (ties by insertion order).
    Style resolve(std::string_view type, std::string_view tag, std::uint8_t state,
                  std::string_view part = {}) const;

private:
    struct Rule { Selector selector; StylePatch patch; };
    ThemeTokens tokens_;
    std::vector<Rule> rules_;
    std::uint64_t generation_;
};

namespace themes {
// The tokens of the built-in themes, as a starting point for edits.
ThemeTokens darkTokens();
ThemeTokens lightTokens();
// The dark and light tokens at editor density: smaller type, radii and padding.
ThemeTokens editorDarkTokens();
ThemeTokens editorLightTokens();
// A new, mutable theme with every built-in rule generated from `tokens` (hover, pressed and
// tag colours derive from its palette; tokens.isLight picks the hover math). Add or override
// rules with ->rule(...).
std::shared_ptr<Theme> fromTokens(ThemeTokens tokens);
// fromTokens(darkTokens()) and fromTokens(lightTokens()); each returns the same shared
// instance on every call. To customise one, copy it:
//     auto t = std::make_shared<Theme>(*themes::dark());
//     t->rule({"Button"}, {.radius = 8});
std::shared_ptr<const Theme> dark();
std::shared_ptr<const Theme> light();
// fromTokens(editorDarkTokens()) and fromTokens(editorLightTokens()); shared instances too.
std::shared_ptr<const Theme> editorDark();
std::shared_ptr<const Theme> editorLight();
}  // namespace themes

}  // namespace wb
