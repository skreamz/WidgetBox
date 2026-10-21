#include "widgetbox/theme.hpp"

#include <cstdint>
#include <utility>

#include "widgetbox/widget.hpp"

namespace wb::themes {

namespace {

constexpr Color kWhite{255, 255, 255, 255};
constexpr Color kBlack{0, 0, 0, 255};

// Hover: lightened 6% toward white (dark themes) or darkened 4% toward black (light themes).
Color hovered(Color c, bool isLight) { return isLight ? lerp(c, kBlack, 0.04f) : lerp(c, kWhite, 0.06f); }
// Pressed: darkened 12% toward black.
Color pressed(Color c) { return lerp(c, kBlack, 0.12f); }

void addRules(Theme& t) {
    const ThemeTokens& k = t.tokens();
    const auto& p = k.palette;
    t.rule({"Panel"}, {.background = p.surface,
                       .radius = k.radiusMd,
                       .padding = Insets::all(k.spacingUnit * 3)});
    t.rule({"Button"}, {.background = p.surfaceRaised,
                        .foreground = p.text,
                        .border = p.border,
                        .borderWidth = 1.f,
                        .radius = k.radiusSm,
                        .padding = Insets{12, 6, 12, 6},
                        .shadow = k.elevation1,
                        .transitionSeconds = k.transitionSeconds});
    t.rule({"Button", "", Hovered}, {.background = hovered(p.surfaceRaised, k.isLight)});
    t.rule({"Button", "", Pressed}, {.background = p.primary, .foreground = p.onPrimary});
    t.rule({"Button", "", Disabled}, {.foreground = p.textMuted, .clearShadow = true});
    // Tagged buttons keep their colour in every state (these outrank the untagged state rules).
    for (auto [tag, c] : {std::pair{"primary", p.primary}, std::pair{"danger", p.danger}}) {
        t.rule({"Button", tag}, {.background = c, .foreground = p.onPrimary, .border = c});
        t.rule({"Button", tag, Hovered}, {.background = hovered(c, k.isLight), .foreground = p.onPrimary});
        t.rule({"Button", tag, Pressed}, {.background = pressed(c), .foreground = p.onPrimary});
    }
    t.rule({"Label"}, {.background = Color{0, 0, 0, 0}, .foreground = p.text});
}

}  // namespace

ThemeTokens darkTokens() {
    ThemeTokens k;
    k.palette = {.background = Color::fromHex(0x16171BFF),
                 .surface = Color::fromHex(0x1F2127FF),
                 .surfaceRaised = Color::fromHex(0x2A2D35FF),
                 .primary = Color::fromHex(0x4C8DFFFF),
                 .onPrimary = Color::fromHex(0xFFFFFFFF),
                 .text = Color::fromHex(0xE8EAEFFF),
                 .textMuted = Color::fromHex(0x9AA0ABFF),
                 .border = Color::fromHex(0x363A44FF),
                 .focusRing = Color::fromHex(0x7FB0FFFF),
                 .danger = Color::fromHex(0xF2545BFF)};
    k.radiusSm = 4; k.radiusMd = 6; k.radiusLg = 10;
    k.spacingUnit = 4; k.borderWidth = 1; k.fontSize = 14; k.fontFamily = "Inter";
    k.elevation1 = {{0, 1}, 3, Color::fromHex(0x00000059)};
    k.elevation2 = {{0, 4}, 12, Color::fromHex(0x00000066)};
    k.transitionSeconds = 0.12f;
    return k;
}

ThemeTokens lightTokens() {
    ThemeTokens k = darkTokens();
    k.isLight = true;
    k.palette.background = Color::fromHex(0xF6F7F9FF);
    k.palette.surface = Color::fromHex(0xFFFFFFFF);
    k.palette.surfaceRaised = Color::fromHex(0xFFFFFFFF);
    k.palette.primary = Color::fromHex(0x2F6FEBFF);
    k.palette.text = Color::fromHex(0x1B1D22FF);
    k.palette.textMuted = Color::fromHex(0x5E6573FF);
    k.palette.border = Color::fromHex(0xD9DCE3FF);
    k.palette.focusRing = Color::fromHex(0x2F6FEBFF);
    // Half of dark's shadow alpha (integer division: 0x59 -> 44, 0x66 -> 51).
    k.elevation1.color.a = static_cast<std::uint8_t>(k.elevation1.color.a / 2);
    k.elevation2.color.a = static_cast<std::uint8_t>(k.elevation2.color.a / 2);
    return k;
}

std::shared_ptr<Theme> fromTokens(ThemeTokens tokens) {
    auto t = std::make_shared<Theme>(std::move(tokens));
    addRules(*t);
    return t;
}

std::shared_ptr<const Theme> dark() {
    static const std::shared_ptr<const Theme> t = fromTokens(darkTokens());
    return t;
}

std::shared_ptr<const Theme> light() {
    static const std::shared_ptr<const Theme> t = fromTokens(lightTokens());
    return t;
}

}  // namespace wb::themes
