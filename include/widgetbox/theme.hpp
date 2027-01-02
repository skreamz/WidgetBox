#pragma once

#include <bit>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/easing.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/gesture_settings.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/widget_state.hpp"

namespace wb {

/// @addtogroup theming
/// @{

struct Animation;  // animation.hpp

/// A drop shadow: `offset` and `blur` are in layout units. A transparent colour draws none.
struct Shadow {
    Vec2 offset{};
    float blur = 0;
    Color color{0, 0, 0, 0};
    friend constexpr bool operator==(const Shadow&, const Shadow&) = default;
};

/// A text outline: glyphs stroked `width` layout units wide (round joins) in `color`, drawn under
/// the fill. The stroke grows outward from each glyph's edge, so the fill drawn on top is never
/// thinned and `width` is the ring that shows. A width <= 0 or NaN, or a transparent colour,
/// draws none. It never changes a measured size, and it needs a FontProvider with glyph variants
/// (FontSystem; see FontProvider::shapeVariantFor): over any other provider it is not drawn. In a
/// style transition the colour animates but the width snaps half-way, as the other non-animated
/// fields do: each width is its own set of rasterized glyphs.
struct TextOutline {
    float width = 1;             ///< the stroke width in layout units
    Color color{0, 0, 0, 255};   ///< the stroke colour
    /// Equal when every field is.
    friend constexpr bool operator==(const TextOutline&, const TextOutline&) = default;
};

/// A text shadow: the glyphs (or their outline, when there is one) drawn again at `offset`
/// (layout units) in `color`, blurred by `blur` layout units (Gaussian sigma = blur / 2, as CSS
/// text-shadow), under the outline and the fill. A blur < 0 or NaN counts as 0; a transparent
/// colour or a non-finite offset draws none. It never changes a measured size. Over a
/// FontProvider without glyph variants (see FontProvider::shapeVariantFor) the blur is ignored:
/// the plain glyphs are drawn at the offset. In a style transition the colour and the offset
/// animate but the blur snaps half-way, as the other non-animated fields do: each blur is its own
/// set of rasterized glyphs.
struct TextShadow {
    Vec2 offset{1, 1};           ///< where the shadow is drawn, from the glyphs, in layout units
    float blur = 0;              ///< the blur radius in layout units
    Color color{0, 0, 0, 255};   ///< the shadow colour
    /// Equal when every field is.
    friend constexpr bool operator==(const TextShadow&, const TextShadow&) = default;
};

/// A relative colour: the colour it is applied to, mixed `amount` of the way toward `toward`
/// (lerp). amount is cleaned when applied: clamped to [0, 1], NaN means 0.
struct ColorMix {
    Color toward;
    float amount = 0;
    friend bool operator==(const ColorMix&, const ColorMix&) = default;
};

/// The keyboard-focus ring. Its inner edge sits `offset` outside the widget bounds (negative
/// moves it inside) and it is stroked `width` wide. A transparent colour or a width <= 0 draws
/// no ring.
struct FocusRing {
    Color color{0, 0, 0, 0};
    float width = 2, offset = 0;
    friend bool operator==(const FocusRing&, const FocusRing&) = default;
};

/// The values a theme is built from (themes::fromTokens): the palette, corner radii, padding,
/// border, font and shadows. Rules keep the values they were built with (Theme::setTokens).
struct ThemeTokens {
    /// The palette: the colours every built-in rule is generated from.
    struct {
        Color background, surface, surfaceRaised, primary, onPrimary, text, textMuted, border,
            focusRing, danger, success, warning, scrim;
    } palette{};
    float radiusSm = 0, radiusMd = 0, radiusLg = 0;
    /// A host token: no built-in rule reads it (the pad tokens below replaced it).
    float spacingUnit = 4;
    /// Layout density read by the built-in rules.
    float controlPadX = 12, controlPadY = 6, itemPadX = 8, itemPadY = 5, panelPad = 12;
    float borderWidth = 1;
    float fontSize = 14;
    std::string fontFamily;
    Shadow elevation1, elevation2;
    float transitionSeconds = 0;
    /// Picks the built-in hover and press math in themes::fromTokens: false lightens toward white
    /// (dark themes), true darkens toward black (light themes).
    bool isLight = false;
};

/// The animations a widget's style plays (theme and code alike; see Widget::remove and
/// Theme::setAnimation):
/// - appear: when the widget becomes effectively visible in a window (added under visible
///   ancestors, setVisible(true), moved from under a hidden parent or from another window),
///   started after that update's layout, before anything paints.
/// - disappear: when the widget's own setVisible(false) or remove() runs while it is effectively
///   visible in a window; it is painted as a ghost (exiting()) until the animation ends.
/// - enter, leave: on a state change, the new style's enter starts when it differs from the old
///   style's, and the old style's leave starts when it differs from the new style's. Only state
///   changes start them: not the state a widget is created in (its first resolve), not a change
///   that comes with a re-resolve of the whole style (a theme change, hot reload or setTag in the
///   same update), and never on a widget that is hidden (or under a hidden ancestor) or exiting.
///   When the state that named an enter is left (the new style's enter differs), a repeating one
///   (repeat other than 0, finite or -1) that is still running stops with Revert, after the old
///   style's leave started: a leave that animates the same properties takes them first, from
///   where the enter was. An enter that plays once plays to its end.
/// The animations a trigger started restart when the widget re-resolves its style against a
/// changed theme (see Theme::setAnimation). Code-started animations are never touched.
struct AnimationTriggers {
    std::shared_ptr<const Animation> appear{}, disappear{}, enter{}, leave{};
    friend bool operator==(const AnimationTriggers&, const AnimationTriggers&) = default;
};

/// The resolved look of one widget in one state.
struct Style {
    Color background{0, 0, 0, 0}, foreground, border{0, 0, 0, 0};
    float borderWidth = 0, radius = 0;
    Insets padding;
    std::optional<Shadow> shadow;
    std::optional<NineSlice> skin;
    float fontSize = 14;
    float transitionSeconds = 0;
    /// The curve of the state transitions into this style (over transitionSeconds).
    Easing transitionEase{Ease::Smoothstep};
    FocusRing focusRing;
    /// The family passed to the FontProvider; empty means the theme's tokens.fontFamily.
    /// fontWeight and fontItalic pick a face within it (FontKey).
    std::string fontFamily;
    /// Read from the resolved style of the widget's state (never an interpolated one).
    AnimationTriggers triggers{};
    /// Theme::resolve sanitises them (detail::sanitize); Widget::setEffects overrides them.
    Effects effects{};
    /// A part's glyph image (a checkbox's tick, a dropdown's arrow), drawn in place of its shape,
    /// and the image drawn in place of the focus ring's stroke. Theme::resolve sanitises skin,
    /// mark and focusRingSkin (detail::sanitize).
    std::optional<NineSlice> mark{}, focusRingSkin{};
    /// Multiply the skin's and the mark's texels (the vertex colour, straight alpha). Style fields,
    /// not image fields: they cascade independently of the rule that set the image.
    Color skinTint{255, 255, 255, 255}, markTint{255, 255, 255, 255};
    TextureFilter imageFilter = TextureFilter::Linear;
    SkinFit skinFit = SkinFit::Stretch;
    /// A ScrollArea's behaviour past its content's end under a touch pan or a fling.
    /// Platform reads GestureSettings::overscroll (ScrollArea::overscrollStyle). No built-in rule
    /// sets it.
    Overscroll overscroll = Overscroll::Platform;
    /// The cross-fade state, written only by lerp: below a mix of 1 the painter draws the old
    /// image (skinFrom, or the fill when there is none) at full opacity, then the new one (skin,
    /// or the fill) over it at opacity skinMix. Marks likewise.
    std::optional<NineSlice> skinFrom{}, markFrom{};
    float skinMix = 1, markMix = 1;
    /// The font weight, 100 to 900 (400 regular, 700 bold); clamped when used. A family without
    /// that weight uses its nearest face, synthesised bolder when needed (FontKey).
    int fontWeight = 400;
    /// Italic: the family's italic face, or a slanted upright one when it has none.
    bool fontItalic = false;
    /// A multiplier of the font's line height: the line pitch, the extra room split above and below
    /// each line. 0, a negative value or NaN means the font's own. Only widgets whose text can run
    /// to several lines honour it (Label, TextEdit and so the code editor, the tooltip, Toast,
    /// a Checkbox, Radio or Switch that wraps, and text drawn with Widget::drawText), for
    /// every line including a single one; single-line widgets ignore it (TextField, Button,
    /// Dropdown, TableHeader, TabBar, item view rows, menus, Dialog titles and the HUD widgets).
    float lineHeight = 0;
    /// Layout units added after each cluster but the last on a line (negative tightens), and none for
    /// one without width, as TextOptions::letterSpacing says. NaN counts as 0. A theme or a
    /// StylePatch clamps it to [-kMaxLetterSpacing, kMaxLetterSpacing].
    float letterSpacing = 0;
    /// Drawn around the glyphs, under them, by the widgets that draw their text through the shared
    /// styled-text path: Label, Button, CheckBox and the other toggles, Dropdown, Menu, MenuBar,
    /// TabBar, TableHeader, the item views (list, tree, table and grid rows), the tooltip, Toast,
    /// Dialog titles, the HUD widgets (Counter, TransientLayer, Compass labels), ButtonPrompt,
    /// toolbar buttons, NumberField's prefix and suffix, PropertyGrid names, the drag ghost,
    /// DockSpace's empty text, the touch controls and the touch selection bar, and by
    /// Widget::drawText in any widget. Editable text has
    /// no decorations: TextField and TextEdit (and the code editor). The decorations draw even
    /// when the text colour is transparent, so outline-only and shadow-only (hollow) text work;
    /// fade text with opacity (Widget::setOpacity), which fades the text and its decorations
    /// together, as every colour takes the paint opacity.
    std::optional<TextOutline> textOutline{};
    /// Drawn under the glyphs and the outline, by the same widgets as textOutline.
    std::optional<TextShadow> textShadow{};
    friend bool operator==(const Style&, const Style&) = default;
};

/// Every Style field, optional. A set field overrides the style it is applied to.
/// shadow/skin/mark/focusRingSkin are removed with clearShadow/clearSkin/clearMark/
/// clearFocusRingSkin, which win over a value set in the same patch. The triggers (onAppear,
/// onDisappear, onEnter, onLeave) set that animation; an engaged null clears one a
/// lower-specificity rule set. The mixes are relative: they run after
/// every absolute field and tint the colour the style holds at that point (so a state rule's mix
/// tints whatever lower-specificity rules produced). The effect fields set their slot of
/// Style::effects (colorEffect sets effects.color); clearEffects empties the whole Effects first,
/// before the patch's own effect fields apply, and clearSpread, clearColorEffect, clearDeform,
/// clearBackdrop and clearShader each remove one slot (winning over a value set in the same
/// patch, as clearShadow does).
// Member initializers keep partial designated initialization warning-free.
struct StylePatch {
    std::optional<Color> background{}, foreground{}, border{};
    OptionalFloat borderWidth{}, radius{};
    std::optional<Insets> padding{};
    std::optional<Shadow> shadow{};
    std::optional<NineSlice> skin{};
    bool clearShadow = false, clearSkin = false;
    std::optional<NineSlice> mark{}, focusRingSkin{};
    bool clearMark = false, clearFocusRingSkin = false;
    std::optional<Color> skinTint{}, markTint{};
    std::optional<TextureFilter> imageFilter{};
    std::optional<SkinFit> skinFit{};
    std::optional<Overscroll> overscroll{};
    OptionalFloat fontSize{};
    OptionalFloat transitionSeconds{};
    std::optional<Easing> transitionEase{};
    std::optional<ColorMix> backgroundMix{}, foregroundMix{}, borderMix{};
    std::optional<FocusRing> focusRing{};
    std::optional<std::string> fontFamily{};
    std::optional<std::shared_ptr<const Animation>> onAppear{}, onDisappear{}, onEnter{}, onLeave{};
    std::optional<SpreadEffect> spread{};
    std::optional<ColorEffect> colorEffect{};
    std::optional<DeformEffect> deform{};
    std::optional<BackdropBlur> backdrop{};
    std::optional<CustomShader> shader{};
    std::optional<bool> isolate{};
    bool clearEffects = false;
    bool clearSpread = false, clearColorEffect = false, clearDeform = false, clearBackdrop = false,
         clearShader = false;
    /// Style::fontWeight.
    std::optional<int> fontWeight{};
    /// Style::fontItalic.
    std::optional<bool> fontItalic{};
    /// Style::lineHeight.
    OptionalFloat lineHeight{};
    /// Style::letterSpacing.
    OptionalFloat letterSpacing{};
    /// Style::textOutline (clearTextOutline removes one).
    std::optional<TextOutline> textOutline{};
    /// Style::textShadow (clearTextShadow removes one).
    std::optional<TextShadow> textShadow{};
    /// Removes Style::textOutline; wins over textOutline set in the same patch.
    bool clearTextOutline = false;
    /// Removes Style::textShadow; wins over textShadow set in the same patch.
    bool clearTextShadow = false;

    void applyTo(Style& s) const;
};

/// Colors and floats (the focus ring's colour, width and offset included) interpolate (t clamped
/// to [0, 1], NaN means 0, as for Color's lerp and ColorMix amounts); the optionals and
/// fontFamily, transitionEase and the triggers snap at t >= 0.5. The effects lerp as
/// lerp(Effects, Effects, float) does. Images: equal skins (==) keep the skin, and the tints lerp
/// as colours; different skins (image to none and none to image included) give skin = b.skin,
/// skinFrom = a.skin and skinMix = t, and at t >= 1 skinFrom is empty and skinMix 1. Marks follow
/// the same rule. imageFilter, skinFit, overscroll and focusRingSkin snap at t >= 0.5, and so does
/// lineHeight when either end is the font's own (0, negative or NaN), which is not a multiplier.
Style lerp(const Style& a, const Style& b, float t);

/// Which widgets a theme rule styles (Theme::rule). An empty type or tag matches any, every state
/// bit in `states` must be set, and the part must match exactly.
struct Selector {
    std::string type{};  ///< empty matches any widget type
    std::string tag{};   ///< empty matches any tag
    WidgetStates states{};  ///< WidgetState bits that must all be set
    /// The style part this rule styles (Widget::styleParts); empty means the widget itself.
    /// A part must match exactly, so part rules and widget rules never mix. It does not
    /// count toward specificity.
    std::string part{};

    /// The rule's rank: 100 per required state, 10 for a tag, 1 for a type. Rules apply in
    /// ascending specificity (Theme::resolve).
    int specificity() const {
        return (type.empty() ? 0 : 1) + (tag.empty() ? 0 : 10) + std::popcount(states.bits()) * 100;
    }
    /// Whether the selector picks a widget of this type and tag in this state, for this style
    /// part (empty: the widget itself).
    bool matches(std::string_view widgetType, std::string_view widgetTag, WidgetStates state,
                 std::string_view widgetPart = {}) const {
        return (type.empty() || type == widgetType) && (tag.empty() || tag == widgetTag) &&
               state.hasAll(states) && part == widgetPart;
    }
};

class Theme;
/// @cond WB_INTERNAL
namespace detail {
bool disappearNamesWidget(const Theme& t, std::string_view type, std::string_view tag, WidgetStates state);
}
/// @endcond

/// Widgets record the Theme object and generation they resolved against, and re-resolve
/// (without animating) on the next Context::update() when either differs. So a theme can be
/// mutated in place after setTheme, and the change shows on the next update.
class Theme {
public:
    /// A theme with these tokens and no rules (themes::fromTokens also adds the built-in ones).
    explicit Theme(ThemeTokens tokens);
    /// Copies take the content and a fresh generation.
    Theme(const Theme& other);
    /// assign(other): takes the content and keeps this object's identity.
    Theme& operator=(const Theme& other);
    ~Theme() = default;

    /// The tokens the theme was made with, or the last setTokens.
    const ThemeTokens& tokens() const { return tokens_; }
    /// Process-unique. Renewed by construction, copying, rule(), setTokens(), clearRules(),
    /// setAnimation() and assign().
    std::uint64_t generation() const { return generation_; }

    /// Adds a rule: the widgets `sel` picks get `patch` (see resolve). Renews the generation and
    /// returns *this, so rules chain.
    Theme& rule(Selector sel, StylePatch patch);
    /// Replaces the tokens. Rules already added (themes::fromTokens' built-in ones included)
    /// keep the values they were built with.
    void setTokens(ThemeTokens tokens);
    /// Removes every rule; the tokens, animations and prompt icons stay. Renews the generation.
    void clearRules();
    /// Every rule's selector, in insertion order (read-only; for tools and tests).
    std::vector<Selector> selectors() const;

    /// Named animations (a theme file's `@animation` blocks). Keyed by a->name; a null animation or
    /// an empty name is ignored; the same name replaces. Renews the generation. When the theme a
    /// widget resolves against changes (hot reload, setTheme, setTag), each running animation one
    /// of its triggers started is restarted, in the next update, with this theme's animation of
    /// the same name at the same elapsed time; without one it stops with its values reverted
    /// (unless the widget's new style still names that very animation: it runs on). Code-started
    /// animations are untouched.
    Theme& setAnimation(std::shared_ptr<const Animation> a);
    /// Null when there is none.
    std::shared_ptr<const Animation> animation(std::string_view name) const;
    /// Sorted.
    std::vector<std::string> animationNames() const;
    /// Button prompt icons (ButtonPrompt; a theme file's `@prompts` blocks): the image shown for a
    /// gamepad button in an input family, or for a key in KeyboardMouse. The same (family, button)
    /// or key replaces. Renews the generation. promptIcon(Key) is the KeyboardMouse table. Null
    /// when there is none (the prompt draws its built-in glyph).
    ///@{
    Theme& setPromptIcon(InputFamily f, GamepadButton b, NineSlice icon);
    Theme& setPromptIcon(Key k, NineSlice icon);
    const NineSlice* promptIcon(InputFamily f, GamepadButton b) const;
    const NineSlice* promptIcon(Key k) const;
    ///@}
    /// Replaces the tokens, rules, animations and prompt icons with `other`'s, keeping this object's identity, so every
    /// widget that uses this theme re-resolves (hot reload).
    void assign(const Theme& other);

    /// Starts from the token defaults (foreground palette.text, border palette.border,
    /// fontSize and fontFamily, focus ring {palette.focusRing, 2, 0}), then applies the rules
    /// matching (type, tag, state, part) in ascending specificity (ties by insertion order).
    Style resolve(std::string_view type, std::string_view tag, WidgetStates state,
                  std::string_view part = {}) const;

private:
    /// @cond WB_INTERNAL
    friend bool detail::disappearNamesWidget(const Theme&, std::string_view, std::string_view, WidgetStates);
    /// @endcond
    struct Rule { Selector selector; StylePatch patch; };
    ThemeTokens tokens_;
    std::vector<Rule> rules_;
    std::map<std::string, std::shared_ptr<const Animation>, std::less<>> animations_;
    /// Keyed by (family, button) packed as family * 256 + button, and by key.
    std::map<std::uint32_t, NineSlice> buttonIcons_;
    std::map<Key, NineSlice> keyIcons_;
    std::uint64_t generation_;
};

namespace themes {
/// The tokens of the built-in themes, as a starting point for edits.
ThemeTokens darkTokens();
ThemeTokens lightTokens();
/// The dark and light tokens at editor density: smaller type, radii and padding.
ThemeTokens editorDarkTokens();
ThemeTokens editorLightTokens();
/// A new, mutable theme with every built-in rule generated from `tokens` (hover, pressed and
/// tag colours derive from its palette; tokens.isLight picks the hover math). Add or override
/// rules with ->rule(...).
std::shared_ptr<Theme> fromTokens(ThemeTokens tokens);
/// fromTokens(darkTokens()) and fromTokens(lightTokens()); each returns the same shared
/// instance on every call. To customise one, copy it:
///     auto t = std::make_shared<Theme>(*themes::dark());
///     t->rule({"Button"}, {.radius = 8});
std::shared_ptr<const Theme> dark();
std::shared_ptr<const Theme> light();
/// fromTokens(editorDarkTokens()) and fromTokens(editorLightTokens()); shared instances too.
std::shared_ptr<const Theme> editorDark();
std::shared_ptr<const Theme> editorLight();
}  // namespace themes

/// @}

}  // namespace wb
