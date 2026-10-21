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
};

struct NineSlice {
    TextureId texture{TextureId::Invalid};
    Insets slice{};
    Size textureSize{};
};

struct ThemeTokens {
    struct {
        Color background, surface, surfaceRaised, primary, onPrimary, text, textMuted, border,
            focusRing, danger;
    } palette{};
    float radiusSm = 0, radiusMd = 0, radiusLg = 0;
    float spacingUnit = 4;
    float borderWidth = 1;
    float fontSize = 14;
    std::string fontFamily;
    Shadow elevation1, elevation2;
    float transitionSeconds = 0;
    // Picks the built-in hover math in themes::fromTokens: false lightens toward white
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
};

// Every Style field, optional. A set field overrides the style it is applied to.
// shadow/skin are removed with clearShadow/clearSkin, which win over a value set in the
// same patch. Member initializers keep partial designated initialization warning-free.
struct StylePatch {
    std::optional<Color> background{}, foreground{}, border{};
    std::optional<float> borderWidth{}, radius{};
    std::optional<Insets> padding{};
    std::optional<Shadow> shadow{};
    std::optional<NineSlice> skin{};
    bool clearShadow = false, clearSkin = false;
    std::optional<float> fontSize{};
    std::optional<float> transitionSeconds{};

    void applyTo(Style& s) const;
};

// Colors and floats interpolate (t clamped to [0, 1], NaN-safe); the optionals snap at t >= 0.5.
Style lerp(const Style& a, const Style& b, float t);

struct Selector {
    std::string type{};  // empty matches any widget type
    std::string tag{};   // empty matches any tag
    std::uint8_t states = 0;  // WidgetState bits that must all be set

    int specificity() const {
        return (type.empty() ? 0 : 1) + (tag.empty() ? 0 : 10) + std::popcount(states) * 100;
    }
    bool matches(std::string_view widgetType, std::string_view widgetTag, std::uint8_t state) const {
        return (type.empty() || type == widgetType) && (tag.empty() || tag == widgetTag) &&
               (state & states) == states;
    }
};

class Theme {
public:
    explicit Theme(ThemeTokens tokens) : tokens_(std::move(tokens)) {}
    const ThemeTokens& tokens() const { return tokens_; }

    Theme& rule(Selector sel, StylePatch patch);

    // Starts from the token defaults, then applies matching rules in ascending specificity
    // (ties by insertion order).
    Style resolve(std::string_view type, std::string_view tag, std::uint8_t state) const;

private:
    struct Rule { Selector selector; StylePatch patch; };
    ThemeTokens tokens_;
    std::vector<Rule> rules_;
};

namespace themes {
// The tokens of the built-in themes, as a starting point for edits.
ThemeTokens darkTokens();
ThemeTokens lightTokens();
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
}  // namespace themes

}  // namespace wb
