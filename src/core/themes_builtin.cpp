#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"

namespace wb::themes {

namespace {

constexpr Color kWhite{255, 255, 255, 255};
constexpr Color kBlack{0, 0, 0, 255};

void addRules(Theme& t, Color hoverBackground) {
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
    t.rule({"Button", "", Hovered}, {.background = hoverBackground});
    t.rule({"Button", "", Pressed}, {.background = p.primary, .foreground = p.onPrimary});
    t.rule({"Button", "", Disabled}, {.foreground = p.textMuted, .shadow = std::optional<Shadow>{}});
    t.rule({"Button", "primary"},
           {.background = p.primary, .foreground = p.onPrimary, .border = p.primary});
    t.rule({"Button", "danger"},
           {.background = p.danger, .foreground = p.onPrimary, .border = p.danger});
    t.rule({"Label"}, {.background = Color{0, 0, 0, 0}, .foreground = p.text});
}

std::shared_ptr<const Theme> makeDark() {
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
    auto t = std::make_shared<Theme>(k);
    addRules(*t, lerp(k.palette.surfaceRaised, kWhite, 0.06f));  // lightened by 6%
    return t;
}

std::shared_ptr<const Theme> makeLight() {
    ThemeTokens k = makeDark()->tokens();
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
    auto t = std::make_shared<Theme>(k);
    addRules(*t, lerp(k.palette.surfaceRaised, kBlack, 0.04f));  // darkened by 4%
    return t;
}

}  // namespace

std::shared_ptr<const Theme> dark() {
    static const std::shared_ptr<const Theme> t = makeDark();
    return t;
}

std::shared_ptr<const Theme> light() {
    static const std::shared_ptr<const Theme> t = makeLight();
    return t;
}

}  // namespace wb::themes
