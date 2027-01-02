#include "widgetbox/theme.hpp"

#include <cstdint>
#include <string_view>
#include <utility>

#include "widgetbox/widget.hpp"

namespace wb::themes {

namespace {

constexpr Color kWhite{255, 255, 255, 255};
constexpr Color kBlack{0, 0, 0, 255};

void addRules(Theme& t) {
    const ThemeTokens& k = t.tokens();
    const auto& p = k.palette;
    // Relative state tints, applied over whatever the type and tag rules produced: hover
    // lightens 6% toward white (dark themes) or darkens 4% toward black (light themes). Hovered
    // and pressed together apply both, hover first.
    // Press moves 12% further in the theme's own direction: toward white in dark themes, toward
    // black in light ones (option (a) of the 1e-1 final review). A fixed press toward black
    // (the earlier rule) cancelled the dark hover, so a pressed control read as resting; now
    // pressed differs from hover and from rest by a clear step in both themes.
    const ColorMix hoverMix = k.isLight ? ColorMix{kBlack, 0.04f} : ColorMix{kWhite, 0.06f};
    const ColorMix pressMix = k.isLight ? ColorMix{kBlack, 0.12f} : ColorMix{kWhite, 0.12f};
    t.rule({"Panel"}, {.background = p.surface,
                       .radius = k.radiusMd,
                       .padding = Insets::all(k.panelPad)});
    // A framed group: a border, no fill.
    t.rule({"Panel", "frame"}, {.background = Color{0, 0, 0, 0},
                                .border = p.border,
                                .borderWidth = k.borderWidth});
    t.rule({"Separator"}, {.border = p.border, .borderWidth = 1.f});
    t.rule({"Button"}, {.background = p.surfaceRaised,
                        .foreground = p.text,
                        .border = p.border,
                        .borderWidth = 1.f,
                        .radius = k.radiusSm,
                        .padding = Insets{k.controlPadX, k.controlPadY, k.controlPadX, k.controlPadY},
                        .shadow = k.elevation1,
                        .transitionSeconds = k.transitionSeconds});
    // A checked checkable Button: a quarter of the way to the primary colour, with a primary
    // border. Before the hover and press rules, which tint it like any other background.
    t.rule({"Button", "", WidgetState::Checked}, {.border = p.primary, .backgroundMix = ColorMix{p.primary, 0.25f}});
    t.rule({"Button", "", WidgetState::Hovered}, {.backgroundMix = hoverMix});
    t.rule({"Button", "", WidgetState::Pressed}, {.backgroundMix = pressMix});
    t.rule({"Button", "", WidgetState::Disabled}, {.foreground = p.textMuted, .clearShadow = true});
    // A value it cannot accept (a PropertyGrid editor's refused edit): after the checked, hover
    // and focus rules, so it shows through them.
    t.rule({"Button", "", WidgetState::Invalid}, {.border = p.danger});
    // Tagged buttons keep their colour in every state: the state mixes tint it.
    for (auto [tag, c] : {std::pair{"primary", p.primary}, std::pair{"danger", p.danger}})
        t.rule({"Button", tag}, {.background = c, .foreground = p.onPrimary, .border = c});
    // A checked tagged button: its own colour again (the primary tint of Button:checked would
    // hide on primary and muddy danger), 30% toward black, in its own colour's border. These
    // outrank the hover and press rules, so the two below tint it again.
    for (auto [tag, c] : {std::pair{"primary", p.primary}, std::pair{"danger", p.danger}}) {
        t.rule({"Button", tag, WidgetState::Checked}, {.background = c, .border = c});
        t.rule({"Button", tag, WidgetState::Checked}, {.backgroundMix = ColorMix{kBlack, 0.3f}});
        t.rule({"Button", tag, WidgetState::Checked | WidgetState::Hovered}, {.backgroundMix = hoverMix});
        t.rule({"Button", tag, WidgetState::Checked | WidgetState::Pressed}, {.backgroundMix = pressMix});
    }
    // A touch control's button (touch_controls.hpp) and the binding buttons look like a Button.
    for (const char* type : {"TouchButton", "BindingButton", "KeyBindingButton"}) {
        t.rule({type}, {.background = p.surfaceRaised,
                        .foreground = p.text,
                        .border = p.border,
                        .borderWidth = 1.f,
                        .radius = k.radiusSm,
                        .padding = Insets{k.controlPadX, k.controlPadY, k.controlPadX, k.controlPadY},
                        .shadow = k.elevation1,
                        .transitionSeconds = k.transitionSeconds});
        t.rule({type, "", WidgetState::Hovered}, {.backgroundMix = hoverMix});
        t.rule({type, "", WidgetState::Pressed}, {.backgroundMix = pressMix});
        t.rule({type, "", WidgetState::Disabled}, {.foreground = p.textMuted, .clearShadow = true});
    }
    for (const char* type : {"Checkbox", "Radio"}) {
        // The radius only rounds the focus ring (no fill, no border).
        t.rule({type}, {.background = Color{0, 0, 0, 0},
                        .foreground = p.text,
                        .radius = k.radiusSm,
                        .padding = Insets{0, 2, 0, 2}});
        t.rule({type, "", WidgetState::Disabled}, {.foreground = p.textMuted});
        t.rule({type, "", {}, "indicator"}, {.background = p.background,
                                           .foreground = p.onPrimary,
                                           .border = p.border,
                                           .borderWidth = 1.f,
                                           .radius = type[0] == 'R' ? 8.f : k.radiusSm,
                                           .transitionSeconds = k.transitionSeconds});
        t.rule({type, "", WidgetState::Hovered, "indicator"}, {.border = p.textMuted});
        t.rule({type, "", WidgetState::Checked, "indicator"}, {.background = p.primary, .border = p.primary});
        t.rule({type, "", WidgetState::Pressed, "indicator"}, {.backgroundMix = pressMix});
        // Disabled: no hover border, and a checked box drops the primary fill.
        t.rule({type, "", WidgetState::Disabled, "indicator"}, {.border = p.border});
        // A refused value (a PropertyGrid editor): after hover and checked.
        t.rule({type, "", WidgetState::Invalid, "indicator"}, {.border = p.danger});
        t.rule({type, "", WidgetState::Checked | WidgetState::Disabled, "indicator"}, {.background = p.border,
                                                            .foreground = p.textMuted,
                                                            .border = p.border});
        // An indeterminate Checkbox's box: the primary fill with an onPrimary dash.
        if (type[0] == 'C') {
            t.rule({type, "", {}, "mixed"}, {.background = p.primary,
                                           .foreground = p.onPrimary,
                                           .border = p.primary,
                                           .borderWidth = 1.f,
                                           .radius = k.radiusSm});
            // Disabled, it drops the primary fill as a checked box does.
            t.rule({type, "", WidgetState::Disabled, "mixed"}, {.background = p.border,
                                                  .foreground = p.textMuted,
                                                  .border = p.border});
        }
    }
    // Switch: transparent like Checkbox; a border-coloured pill track that takes the primary
    // colour when on, and a white thumb that slides on its own transition (the Checked one).
    // Disabled, an on track drops the primary fill as a checked box does.
    t.rule({"Switch"}, {.background = Color{0, 0, 0, 0},
                        .foreground = p.text,
                        .radius = k.radiusSm,
                        .padding = Insets{0, 2, 0, 2}});
    t.rule({"Switch", "", WidgetState::Disabled}, {.foreground = p.textMuted});
    t.rule({"Switch", "", {}, "track"}, {.background = p.border, .radius = 10.f, .transitionSeconds = k.transitionSeconds});
    t.rule({"Switch", "", WidgetState::Checked, "track"}, {.background = p.primary});
    t.rule({"Switch", "", WidgetState::Hovered, "track"}, {.backgroundMix = hoverMix});
    t.rule({"Switch", "", WidgetState::Pressed, "track"}, {.backgroundMix = pressMix});
    t.rule({"Switch", "", WidgetState::Checked | WidgetState::Disabled, "track"}, {.background = p.border});
    t.rule({"Switch", "", {}, "thumb"}, {.background = kWhite,
                                       .radius = 8.f,
                                       .shadow = k.elevation1,
                                       .transitionSeconds = k.transitionSeconds});
    t.rule({"Switch", "", WidgetState::Disabled, "thumb"}, {.background = p.textMuted, .clearShadow = true});
    // Tracks use the border colour: surfaceRaised is white in the light theme, so a track on a
    // Panel (surface, also white) would not show.
    t.rule({"Slider", "", {}, "track"}, {.background = p.border, .radius = 2.f});
    t.rule({"Slider", "", {}, "fill"}, {.background = p.primary, .radius = 2.f});
    t.rule({"Slider", "", WidgetState::Disabled, "fill"}, {.background = p.textMuted});
    t.rule({"Slider", "", {}, "thumb"}, {.background = Color{255, 255, 255, 255},
                                       .border = p.border,
                                       .borderWidth = 1.f,
                                       .radius = 8.f,
                                       .shadow = k.elevation1});
    t.rule({"Slider", "", WidgetState::Disabled, "thumb"}, {.background = p.textMuted, .border = p.textMuted, .clearShadow = true});
    t.rule({"ProgressBar"}, {.background = p.border, .radius = 3.f});
    t.rule({"ProgressBar", "", {}, "fill"}, {.background = p.primary, .radius = 3.f});
    t.rule({"ValueBar"}, {.background = p.border, .radius = 3.f});
    t.rule({"ValueBar", "", {}, "fill"}, {.background = p.primary, .radius = 3.f});
    t.rule({"ValueBar", "", {}, "lag"}, {.background = p.warning, .radius = 3.f});
    t.rule({"ValueBar", "", {}, "gain"}, {.background = p.success, .radius = 3.f});
    // The item views are ScrollAreas of their own types: a ScrollArea rule does not reach them.
    Color thumb = p.textMuted;
    Color thumbHover = p.textMuted;
    thumb.a = 0x80;
    thumbHover.a = 0xB3;
    for (const char* area : {"ScrollArea", "ListView", "TreeView", "GridView", "TableBody"}) {
        t.rule({area, "", {}, "thumb"}, {.background = thumb, .radius = 3.f});
        t.rule({area, "", WidgetState::Hovered, "thumb"}, {.background = thumbHover});
        // The pull-to-refresh indicator: a raised disc with a spinner in the primary colour.
        // (A disc: half of ScrollArea::kRefreshIndicatorSize.)
        t.rule({area, "", {}, "refresh"}, {.background = p.surfaceRaised, .foreground = p.primary, .radius = 16.f});
    }
    // A TextEdit is a ScrollArea too (setPullToRefresh): the same indicator.
    t.rule({"TextEdit", "", {}, "refresh"}, {.background = p.surfaceRaised, .foreground = p.primary, .radius = 16.f});
    // No rule for "track" (3d): the bars' tracks stay transparent unless a theme skins them.
    // Inset, so a ScrollArea filling the window still shows its focus ring.
    t.rule({"ScrollArea"}, {.focusRing = FocusRing{p.focusRing, 2.f, -2.f}});
    // A ScreenStack takes focus only so back input reaches it (its top has nothing focusable):
    // no ring around the whole screen (ruling R10).
    t.rule({"ScreenStack"}, {.focusRing = FocusRing{}});
    t.rule({"Label"}, {.background = Color{0, 0, 0, 0}, .foreground = p.text});
    // A Label that scrubs a NumberField: the primary colour while it is dragged.
    t.rule({"DragLabel"}, {.background = Color{0, 0, 0, 0}, .foreground = p.text});
    t.rule({"DragLabel", "", WidgetState::Pressed}, {.foreground = p.primary});
    // A file dialog's status line (a listing error, a folder that cannot be made).
    t.rule({"Label", "file-error"}, {.foreground = p.danger});
    // An input dialog's error line (askText, askNumber: why OK is disabled).
    t.rule({"Label", "dialog-error"}, {.foreground = p.danger});
    Color highlight = p.primary;
    highlight.a = 0x33;
    Color selection = p.primary;
    selection.a = 0x66;
    // The text fields: a subclass with its own typeName repeats TextField's rules.
    for (const char* type : {"TextField", "NumberField", "ComboBox"}) {
        // Hover is inserted before focus, so a hovered focused field shows the focus border.
        t.rule({type}, {.background = p.background,
                        .foreground = p.text,
                        .border = p.border,
                        .borderWidth = 1.f,
                        .radius = k.radiusSm,
                        .padding = Insets{k.itemPadX, k.controlPadY, k.itemPadX, k.controlPadY},
                        .transitionSeconds = k.transitionSeconds});
        t.rule({type, "", WidgetState::Hovered}, {.border = p.textMuted});
        t.rule({type, "", WidgetState::Focused}, {.border = p.primary});
        t.rule({type, "", WidgetState::Disabled}, {.foreground = p.textMuted});
        t.rule({type, "", WidgetState::ReadOnly}, {.background = p.surface});  // nothing to type into
        // Text it cannot accept (Widget::setInvalidReason): after focus and hover, so it shows
        // through both.
        t.rule({type, "", WidgetState::Invalid}, {.border = p.danger});
        t.rule({type, "", {}, "selection"}, {.background = selection});
        t.rule({type, "", {}, "placeholder"}, {.foreground = p.textMuted});
    }
    // The field an item view edits a row in: over the row's text, so barely taller than a line.
    t.rule({"TextField", "item-editor"}, {.padding = Insets{4, 2, 4, 2}});
    // The text editor (2e): TextField's look, its own scrollbar thumbs, and the current line, find
    // matches and selection behind the text.
    t.rule({"TextEdit"}, {.background = p.background,
                          .foreground = p.text,
                          .border = p.border,
                          .borderWidth = 1.f,
                          .radius = k.radiusSm,
                          .padding = Insets{k.itemPadX, k.controlPadY, k.itemPadX, k.controlPadY},
                          .transitionSeconds = k.transitionSeconds});
    t.rule({"TextEdit", "", WidgetState::Hovered}, {.border = p.textMuted});
    t.rule({"TextEdit", "", WidgetState::Focused}, {.border = p.primary});
    t.rule({"TextEdit", "", WidgetState::Disabled}, {.foreground = p.textMuted});
    t.rule({"TextEdit", "", WidgetState::Invalid}, {.border = p.danger});  // a refused value
    Color editThumb = p.textMuted;
    editThumb.a = 0x80;
    t.rule({"TextEdit", "", {}, "thumb"}, {.background = editThumb, .radius = 3.f});
    editThumb.a = 0xB3;
    t.rule({"TextEdit", "", WidgetState::Hovered, "thumb"}, {.background = editThumb});
    t.rule({"TextEdit", "", {}, "selection"}, {.background = selection});
    t.rule({"TextEdit", "", {}, "placeholder"}, {.foreground = p.textMuted});
    Color currentLine = p.text;
    currentLine.a = 0x0F;
    t.rule({"TextEdit", "", {}, "current-line"}, {.background = currentLine});
    t.rule({"TextEdit", "", {}, "find-match"}, {.background = highlight});
    Color findCurrent = p.warning;
    findCurrent.a = 0x66;
    t.rule({"TextEdit", "", {}, "find-current"}, {.background = findCurrent});
    // TextEdit's gutter: the line numbers (the current lines' brighter), the fold arrows, and the
    // box after a folded line.
    t.rule({"TextEdit", "", {}, "gutter"}, {.background = Color{0, 0, 0, 0}, .padding = Insets{4, 0, 8, 0}});
    t.rule({"TextEdit", "", {}, "line-number"}, {.foreground = p.textMuted});
    t.rule({"TextEdit", "", {}, "line-number-current"}, {.foreground = p.text});
    t.rule({"TextEdit", "", {}, "fold-marker"}, {.foreground = p.textMuted});
    t.rule({"TextEdit", "", {}, "fold"}, {.background = highlight,
                                         .foreground = p.textMuted,
                                         .radius = k.radiusSm,
                                         .padding = Insets{4, 0, 4, 0}});
    // A direction mark the editor shows: its code in a box that stands out from the text and lets a selection
    // through.
    Color markFill = p.warning;
    markFill.a = 0x33;
    t.rule({"TextEdit", "", {}, "direction-mark"}, {.background = markFill,
                                                   .foreground = p.text,
                                                   .border = p.warning,
                                                   .borderWidth = 1.f,
                                                   .radius = k.radiusSm});
    // TextEdit's find bar: a raised card over the text, its option toggles, and its status line
    // showing a pattern's error.
    t.rule({"TextFindBar"}, {.background = p.surfaceRaised,
                             .border = p.border,
                             .borderWidth = 1.f,
                             .radius = k.radiusSm,
                             .padding = Insets{4, 4, 4, 4},
                             .shadow = k.elevation1});
    t.rule({"FindToggle"}, {.background = Color{0, 0, 0, 0},
                            .foreground = p.textMuted,
                            .radius = k.radiusSm,
                            .padding = Insets{4, 2, 4, 2}});
    t.rule({"FindToggle", "", WidgetState::Hovered}, {.backgroundMix = hoverMix});
    t.rule({"FindToggle", "", WidgetState::Checked}, {.background = highlight, .foreground = p.text});
    t.rule({"Label", "find-error"}, {.foreground = p.danger});
    // TextEdit decorations by class (TextDecoration.<class>): diagnostics, range highlights, boxes.
    t.rule({"TextDecoration", "error"}, {.foreground = p.danger});
    t.rule({"TextDecoration", "warning"}, {.foreground = p.warning});
    t.rule({"TextDecoration", "info"}, {.foreground = p.primary});
    t.rule({"TextDecoration", "hint"}, {.foreground = p.textMuted});
    t.rule({"TextDecoration", "highlight"}, {.background = highlight});
    t.rule({"TextDecoration", "box"}, {.border = p.textMuted, .borderWidth = 1.f, .radius = k.radiusSm});
    // A snippet's tab stops (widgetbox::code).
    t.rule({"TextDecoration", "snippet"}, {.border = selection, .borderWidth = 1.f, .radius = k.radiusSm});
    // TextEdit gutter markers by class (GutterMarker.<class>): diagnostics and breakpoints.
    t.rule({"GutterMarker", "error"}, {.foreground = p.danger});
    t.rule({"GutterMarker", "warning"}, {.foreground = p.warning});
    t.rule({"GutterMarker", "info"}, {.foreground = p.primary});
    t.rule({"GutterMarker", "breakpoint"}, {.foreground = p.danger});
    // NumberField's prefix and suffix, 6 from the value, and the value's fraction under the text.
    t.rule({"NumberField", "", {}, "prefix"}, {.foreground = p.textMuted, .padding = Insets{0, 0, 6, 0}});
    t.rule({"NumberField", "", {}, "suffix"}, {.foreground = p.textMuted, .padding = Insets{6, 0, 0, 0}});
    t.rule({"NumberField", "", {}, "fill"}, {.background = highlight});
    // ComboBox's arrow, and its list on the popup's card (the popup draws the background).
    t.rule({"ComboBox", "", {}, "arrow"}, {.foreground = p.textMuted});
    t.rule({"ComboList"}, {.background = Color{0, 0, 0, 0}});
    // Button's base look, with room on the right for the arrow.
    t.rule({"Dropdown"}, {.background = p.surfaceRaised,
                          .foreground = p.text,
                          .border = p.border,
                          .borderWidth = 1.f,
                          .radius = k.radiusSm,
                          .padding = Insets{k.controlPadX, k.controlPadY, 32, k.controlPadY},
                          .shadow = k.elevation1,
                          .transitionSeconds = k.transitionSeconds});
    t.rule({"Dropdown", "", WidgetState::Hovered}, {.backgroundMix = hoverMix});
    t.rule({"Dropdown", "", WidgetState::Pressed}, {.backgroundMix = pressMix});
    t.rule({"Dropdown", "", WidgetState::Disabled}, {.foreground = p.textMuted});
    t.rule({"Dropdown", "", WidgetState::Invalid}, {.border = p.danger});  // a refused value
    t.rule({"Dropdown", "", {}, "arrow"}, {.foreground = p.textMuted});
    t.rule({"Dropdown", "", {}, "placeholder"}, {.foreground = p.textMuted});
    t.rule({"DropdownItem"}, {.background = Color{0, 0, 0, 0},
                              .radius = k.radiusSm,
                              .padding = Insets{k.itemPadX, k.itemPadY, k.itemPadX, k.itemPadY},
                              .transitionSeconds = k.transitionSeconds});
    t.rule({"DropdownItem", "", WidgetState::Hovered}, {.background = highlight});
    t.rule({"DropdownItem", "", WidgetState::Focused}, {.background = highlight});
    t.rule({"DropdownItem", "", WidgetState::Checked}, {.foreground = p.primary});
    t.rule({"DropdownItem", "", WidgetState::Disabled}, {.foreground = p.textMuted});
    t.rule({"Tooltip"}, {.background = p.surfaceRaised,
                         .foreground = p.text,
                         .border = p.border,
                         .borderWidth = 1.f,
                         .radius = k.radiusSm,
                         .padding = Insets{k.itemPadX, 4, k.itemPadX, 4},
                         .shadow = k.elevation2,
                         .fontSize = 12.f});
    // A rich tooltip's Label (Widget::setTooltip(RichText)): the tooltip's text look.
    t.rule({"Label", "tooltip-text"}, {.foreground = p.text, .fontSize = 12.f});
    // The Dropdown list and other popups (Task 4).
    t.rule({"Popup"}, {.background = p.surfaceRaised,
                       .border = p.border,
                       .borderWidth = 1.f,
                       .radius = k.radiusMd,
                       .padding = Insets::all(4),
                       .shadow = k.elevation2});
    // Menus (2a-2): the Popup look, with highlighted items in the editor density's padding.
    t.rule({"Menu"}, {.background = p.surfaceRaised,
                      .border = p.border,
                      .borderWidth = 1.f,
                      .radius = k.radiusMd,
                      .padding = Insets::all(4),
                      .shadow = k.elevation2});
    t.rule({"MenuItem"}, {.background = Color{0, 0, 0, 0},
                          .foreground = p.text,
                          .radius = k.radiusSm,
                          .padding = Insets{k.itemPadX, k.itemPadY, k.itemPadX, k.itemPadY},
                          .transitionSeconds = k.transitionSeconds});
    t.rule({"MenuItem", "", WidgetState::Hovered}, {.background = highlight});
    t.rule({"MenuItem", "", WidgetState::Focused}, {.background = highlight});
    t.rule({"MenuItem", "", WidgetState::Disabled}, {.foreground = p.textMuted});
    t.rule({"MenuItem", "", {}, "check"}, {.foreground = p.text});
    t.rule({"MenuItem", "", {}, "shortcut"}, {.foreground = p.textMuted});
    t.rule({"MenuItem", "", {}, "arrow"}, {.foreground = p.textMuted});
    // Touch selection (4b): the handles' knobs in the primary colour, and the edit bar on the
    // menu's card with its items lit as menu items are.
    t.rule({"SelectionHandle"}, {.background = p.primary, .radius = 11.f});
    t.rule({"EditBar"}, {.background = p.surfaceRaised,
                         .border = p.border,
                         .borderWidth = 1.f,
                         .radius = k.radiusMd,
                         .padding = Insets::all(4),
                         .shadow = k.elevation2});
    t.rule({"EditBar", "", {}, "item"}, {.background = Color{0, 0, 0, 0},
                                       .foreground = p.text,
                                       .radius = k.radiusSm,
                                       .padding = Insets{12, 8, 12, 8},
                                       .transitionSeconds = k.transitionSeconds});
    t.rule({"EditBar", "", WidgetState::Hovered, "item"}, {.background = highlight});
    t.rule({"EditBar", "", WidgetState::Pressed, "item"}, {.background = highlight});
    t.rule({"EditBar", "", {}, "separator"}, {.background = p.border});
    t.rule({"MenuBar"}, {.background = p.surface, .padding = Insets{4, 2, 4, 2}});
    t.rule({"MenuBarItem"}, {.background = Color{0, 0, 0, 0},
                             .foreground = p.text,
                             .radius = k.radiusSm,
                             .padding = Insets{k.itemPadX, k.itemPadY, k.itemPadX, k.itemPadY},
                             .transitionSeconds = k.transitionSeconds});
    t.rule({"MenuBarItem", "", WidgetState::Hovered}, {.background = highlight});
    t.rule({"MenuBarItem", "", WidgetState::Checked}, {.background = highlight});
    t.rule({"MenuBarItem", "", WidgetState::Focused}, {.background = highlight});
    t.rule({"Toolbar"}, {.background = p.surface, .padding = Insets::all(2)});
    t.rule({"ToolButton"}, {.background = Color{0, 0, 0, 0},
                            .foreground = p.text,
                            .radius = k.radiusSm,
                            .padding = Insets::all(k.controlPadY),
                            .transitionSeconds = k.transitionSeconds});
    t.rule({"ToolButton", "", WidgetState::Hovered}, {.background = highlight});
    t.rule({"ToolButton", "", WidgetState::Pressed}, {.backgroundMix = pressMix});
    t.rule({"ToolButton", "", WidgetState::Checked}, {.background = highlight, .foreground = p.primary});
    t.rule({"ToolButton", "", WidgetState::Disabled}, {.foreground = p.textMuted});
    // The toolbar's overflow button looks like a ToolButton (no Checked state).
    t.rule({"ToolbarOverflow"}, {.background = Color{0, 0, 0, 0},
                                 .foreground = p.text,
                                 .radius = k.radiusSm,
                                 .padding = Insets::all(k.controlPadY),
                                 .transitionSeconds = k.transitionSeconds});
    t.rule({"ToolbarOverflow", "", WidgetState::Hovered}, {.background = highlight});
    t.rule({"ToolbarOverflow", "", WidgetState::Pressed}, {.backgroundMix = pressMix});
    t.rule({"ToolbarOverflow", "", WidgetState::Disabled}, {.foreground = p.textMuted});
    // Splitter handles: a centred 1-unit line in the border colour; hover and drag fill the
    // whole handle.
    t.rule({"Splitter", "", {}, "handle"}, {.background = Color{0, 0, 0, 0},
                                          .border = p.border,
                                          .borderWidth = 1.f,
                                          .transitionSeconds = k.transitionSeconds});
    Color handleHover = p.primary;
    handleHover.a = 0x66;
    t.rule({"Splitter", "", WidgetState::Hovered, "handle"}, {.background = handleHover});
    t.rule({"Splitter", "", WidgetState::Pressed, "handle"}, {.background = p.primary});
    t.rule({"Splitter", "", WidgetState::Focused, "handle"}, {.background = handleHover});
    // Dialogs: the scrim over the window, a raised card, its title and a resizable card's grip.
    t.rule({"Dialog"}, {.background = p.scrim});
    t.rule({"Dialog", "", {}, "card"}, {.background = p.surface,
                                      .border = p.border,
                                      .borderWidth = 1.f,
                                      .radius = k.radiusLg,
                                      .padding = Insets::all(k.panelPad),
                                      .shadow = k.elevation2});
    t.rule({"Dialog", "", {}, "title"}, {.foreground = p.text, .padding = Insets{0, 0, 0, 8}, .fontSize = 16.f});
    t.rule({"Dialog", "", {}, "grip"}, {.foreground = p.textMuted});  // a resizable card's corner grip
    // Toasts: a raised card with a kind-coloured accent bar and a close x (its hover rule applies
    // while the toast itself is hovered: anywhere over it except its action button).
    t.rule({"Toast"}, {.background = p.surfaceRaised,
                       .foreground = p.text,
                       .border = p.border,
                       .borderWidth = 1.f,
                       .radius = k.radiusMd,
                       .padding = Insets::all(k.panelPad),
                       .shadow = k.elevation2});
    t.rule({"Toast", "", {}, "accent"}, {.background = p.primary});
    t.rule({"Toast", "success", {}, "accent"}, {.background = p.success});
    t.rule({"Toast", "warning", {}, "accent"}, {.background = p.warning});
    t.rule({"Toast", "error", {}, "accent"}, {.background = p.danger});
    t.rule({"Toast", "", {}, "close"}, {.foreground = p.textMuted});
    t.rule({"Toast", "", WidgetState::Hovered, "close"}, {.foreground = p.text});
    // Data views (2b): the view draws no focus ring (its current row does); rows snap between
    // looks (no transition), so a recycled row never fades from another row's selection.
    Color inactive = p.textMuted;
    inactive.a = 0x33;
    for (const auto& [view, row] : {std::pair{"ListView", "ListRow"}, std::pair{"TreeView", "TreeRow"},
                                    std::pair{"TableBody", "TableRow"}}) {
        t.rule({view}, {.background = p.surface, .focusRing = FocusRing{}});
        t.rule({row}, {.background = Color{0, 0, 0, 0},
                       .foreground = p.text,
                       .padding = Insets{k.itemPadX, k.itemPadY, k.itemPadX, k.itemPadY},
                       .focusRing = FocusRing{p.focusRing, 1.f, -1.f}});
        t.rule({row, "", WidgetState::Hovered}, {.background = highlight});
        t.rule({row, "", WidgetState::Checked}, {.background = selection});
        t.rule({row, "inactive", WidgetState::Checked}, {.background = inactive});
        t.rule({row, "", WidgetState::Disabled}, {.foreground = p.textMuted});
    }
    t.rule({"TreeRow", "", {}, "branch"}, {.foreground = p.textMuted});
    t.rule({"TreeRow", "", WidgetState::Hovered, "branch"}, {.foreground = p.text});
    // Table headers (2b-2): a bottom line under the sections, each with a 1-unit separator at
    // its end; the sorted column's title in the text colour.
    t.rule({"TableHeader"}, {.background = p.surface, .foreground = p.textMuted, .border = p.border, .borderWidth = 1.f});
    t.rule({"TableHeader", "", {}, "section"}, {.foreground = p.textMuted,
                                              .border = p.border,
                                              .borderWidth = 1.f,
                                              .padding = Insets{k.itemPadX, k.itemPadY, k.itemPadX, k.itemPadY}});
    t.rule({"TableHeader", "", WidgetState::Hovered, "section"}, {.background = highlight});
    t.rule({"TableHeader", "", WidgetState::Pressed, "section"}, {.backgroundMix = pressMix});
    t.rule({"TableHeader", "", WidgetState::Checked, "section"}, {.foreground = p.text});
    t.rule({"TableHeader", "", {}, "sortArrow"}, {.foreground = p.textMuted});
    // Thumbnail grids (2b-2): rounded cells on the view's padding, the current cell's ring
    // inside it; cells snap between looks like rows (pooled: no transition).
    t.rule({"GridView"}, {.background = p.surface, .padding = Insets::all(8), .focusRing = FocusRing{}});
    t.rule({"GridView", "", {}, "marquee"}, {.background = highlight, .border = p.primary, .borderWidth = 1.f});
    t.rule({"GridCell"}, {.background = Color{0, 0, 0, 0},
                          .foreground = p.text,
                          .radius = k.radiusMd,
                          .padding = Insets::all(6),
                          .focusRing = FocusRing{p.focusRing, 2.f, -2.f}});
    t.rule({"GridCell", "", WidgetState::Hovered}, {.background = highlight});
    t.rule({"GridCell", "", WidgetState::Checked}, {.background = selection});
    t.rule({"GridCell", "inactive", WidgetState::Checked}, {.background = inactive});
    t.rule({"GridCell", "", WidgetState::Disabled}, {.foreground = p.textMuted});
    // Drag and drop (2b-2): the preview follows the pointer on a raised card; muted while
    // nothing accepts the drag.
    t.rule({"DragPreview"}, {.background = p.surfaceRaised,
                             .foreground = p.text,
                             .border = p.border,
                             .borderWidth = 1.f,
                             .radius = k.radiusSm,
                             .padding = Insets{k.itemPadX, k.itemPadY, k.itemPadX, k.itemPadY},
                             .shadow = k.elevation2});
    t.rule({"DragPreview", "refused"}, {.foreground = p.textMuted});
    // In a preview window outside every window (2c-2): opaque (the window clears to the theme
    // background) and outlined in the primary colour.
    t.rule({"DragPreview", "window"}, {.background = p.surface, .border = p.primary, .borderWidth = 2.f, .radius = k.radiusMd});
    // Item views' drop indicator: a 2-unit line between rows or cells, an item's outline.
    for (const char* view : {"ListView", "TreeView", "GridView", "TableBody"})
        t.rule({view, "", {}, "dropIndicator"}, {.background = p.primary, .border = p.primary, .borderWidth = 2.f});
    // Tab bars (2c-1): a bottom line under the tabs (as TableHeader); the current tab on the
    // surface with a 2-unit indicator, primary on the active dock stack's bar (tag "active").
    t.rule({"TabBar"}, {.background = p.background, .border = p.border, .borderWidth = 1.f});
    t.rule({"TabBar", "", {}, "tab"}, {.foreground = p.textMuted,
                                     .radius = k.radiusSm,
                                     .padding = Insets{k.itemPadX, k.itemPadY, k.itemPadX, k.itemPadY},
                                     .focusRing = FocusRing{p.focusRing, 2.f, -2.f}});
    t.rule({"TabBar", "", WidgetState::Hovered, "tab"}, {.background = highlight, .foreground = p.text});
    t.rule({"TabBar", "", WidgetState::Pressed, "tab"}, {.backgroundMix = pressMix});
    t.rule({"TabBar", "", WidgetState::Checked, "tab"}, {.background = p.surface, .foreground = p.text});
    // Half as strong as the other tabs, whose text is muted already.
    Color faint = p.textMuted;
    faint.a = 0x80;
    t.rule({"TabBar", "", WidgetState::Disabled, "tab"}, {.foreground = faint});
    t.rule({"TabBar", "", {}, "indicator"}, {.background = p.textMuted});
    t.rule({"TabBar", "active", {}, "indicator"}, {.background = p.primary});
    t.rule({"TabBar", "", {}, "close"}, {.foreground = p.textMuted, .radius = k.radiusSm});
    t.rule({"TabBar", "", WidgetState::Hovered, "close"}, {.background = highlight, .foreground = p.text});
    t.rule({"TabBar", "", WidgetState::Disabled, "close"}, {.foreground = faint});
    t.rule({"TabBar", "", {}, "overflow"}, {.foreground = p.textMuted});
    t.rule({"TabBar", "", {}, "insert"}, {.background = p.primary});
    t.rule({"TabView"}, {.background = p.surface});
    // Calendar (batch 7): a card with no ring of its own (the selected day draws it), a muted
    // weekday row, and days that snap between looks as grid cells do: a highlight under the
    // pointer, the selection filled with the primary colour, today outlined in it, the days of
    // the months around muted, and days outside the range dimmer than the rest. The month
    // buttons are flat, as ToolButtons.
    t.rule({"Calendar"}, {.background = p.surface,
                          .foreground = p.text,
                          .radius = k.radiusMd,
                          .padding = Insets::all(8),
                          .focusRing = FocusRing{}});
    t.rule({"Calendar", "", {}, "header"}, {.foreground = p.text,
                                          .padding = Insets{k.itemPadX, k.itemPadY, k.itemPadX, k.itemPadY}});
    t.rule({"Calendar", "", WidgetState::Disabled, "header"}, {.foreground = p.textMuted});
    t.rule({"Calendar", "", {}, "weekday"}, {.foreground = p.textMuted, .padding = Insets{0, k.itemPadY, 0, k.itemPadY}});
    for (const char* part : {"day", "today", "outside"}) {
        const bool outside = std::string_view(part) == "outside";
        t.rule({"Calendar", "", {}, part}, {.background = Color{0, 0, 0, 0},
                                          .foreground = outside ? p.textMuted : p.text,
                                          .radius = k.radiusSm,
                                          .focusRing = FocusRing{p.focusRing, 2.f, 0.f}});
        t.rule({"Calendar", "", WidgetState::Hovered, part}, {.background = highlight});
        t.rule({"Calendar", "", WidgetState::Pressed, part}, {.backgroundMix = pressMix});
        t.rule({"Calendar", "", WidgetState::Checked, part}, {.background = p.primary, .foreground = p.onPrimary});
        t.rule({"Calendar", "", WidgetState::Checked | WidgetState::Hovered, part}, {.backgroundMix = hoverMix});
        t.rule({"Calendar", "", WidgetState::Checked | WidgetState::Pressed, part}, {.backgroundMix = pressMix});
        t.rule({"Calendar", "", WidgetState::Disabled, part}, {.foreground = outside ? p.border : p.textMuted});
        t.rule({"Calendar", "", WidgetState::Checked | WidgetState::Disabled, part}, {.background = p.border,
                                                                                    .foreground = p.textMuted});
    }
    t.rule({"Calendar", "", {}, "today"}, {.foreground = p.primary, .border = p.primary, .borderWidth = 1.f});
    t.rule({"Calendar", "", WidgetState::Checked, "today"}, {.foreground = p.onPrimary});
    t.rule({"Calendar", "", WidgetState::Disabled, "today"}, {.foreground = p.textMuted, .border = p.border});
    t.rule({"CalendarButton"}, {.background = Color{0, 0, 0, 0},
                                .foreground = p.text,
                                .radius = k.radiusSm,
                                .transitionSeconds = k.transitionSeconds});
    t.rule({"CalendarButton", "", WidgetState::Hovered}, {.background = highlight});
    t.rule({"CalendarButton", "", WidgetState::Pressed}, {.backgroundMix = pressMix});
    t.rule({"CalendarButton", "", WidgetState::Disabled}, {.foreground = p.textMuted});
    // DateField (batch 7): a transparent row of its TextField (styled by the TextField rules, with
    // :invalid for an unparsable date) and a flat calendar button.
    t.rule({"DateField"}, {.background = Color{0, 0, 0, 0}});
    t.rule({"DateFieldButton"}, {.background = Color{0, 0, 0, 0},
                                 .foreground = p.text,
                                 .radius = k.radiusSm,
                                 .transitionSeconds = k.transitionSeconds});
    t.rule({"DateFieldButton", "", WidgetState::Hovered}, {.background = highlight});
    t.rule({"DateFieldButton", "", WidgetState::Pressed}, {.backgroundMix = pressMix});
    t.rule({"DateFieldButton", "", WidgetState::Disabled}, {.foreground = p.textMuted});
    // TimeField (batch 7): a TextField's box; the current segment filled with the selection
    // colour while the field has focus.
    t.rule({"TimeField"}, {.background = p.background,
                           .foreground = p.text,
                           .border = p.border,
                           .borderWidth = 1.f,
                           .radius = k.radiusSm,
                           .padding = Insets{k.itemPadX, k.controlPadY, k.itemPadX, k.controlPadY},
                           .transitionSeconds = k.transitionSeconds});
    t.rule({"TimeField", "", WidgetState::Hovered}, {.border = p.textMuted});
    t.rule({"TimeField", "", WidgetState::Focused}, {.border = p.primary});
    t.rule({"TimeField", "", WidgetState::Disabled}, {.foreground = p.textMuted});
    t.rule({"TimeField", "", WidgetState::Invalid}, {.border = p.danger});  // outside its range
    t.rule({"TimeField", "", {}, "segment"}, {.background = Color{0, 0, 0, 0},
                                            .foreground = p.text,
                                            .radius = k.radiusSm,
                                            .padding = Insets{1, 0, 1, 0}});
    t.rule({"TimeField", "", WidgetState::Focused, "segment"}, {.background = selection});
    t.rule({"TimeField", "", WidgetState::Disabled, "segment"}, {.foreground = p.textMuted});
    t.rule({"TimeField", "", {}, "placeholder"}, {.foreground = p.textMuted});
    // Docking (2c-1): the areas on the background (DockSpace, the main one, has its own type);
    // each stack a bordered surface; an empty main area's "Drop panels here" muted; panels
    // transparent over their stack.
    t.rule({"DockArea"}, {.background = p.background});
    t.rule({"DockSpace"}, {.background = p.background});
    t.rule({"DockStack"}, {.background = p.surface, .border = p.border, .borderWidth = 1.f});
    t.rule({"DockStack", "", {}, "empty"}, {.foreground = p.textMuted});
    t.rule({"DockPanel"}, {.background = Color{0, 0, 0, 0}});
    // A floating frame: a raised, bordered card over the window's content.
    t.rule({"DockFrame"},
           {.background = p.surface, .border = p.border, .borderWidth = 1.f, .radius = k.radiusMd, .shadow = k.elevation2});
    // A dock drag's feedback: the preview a translucent primary with a primary border, the
    // markers raised cards (the one in use primary).
    t.rule({"DockDropOverlay", "", {}, "preview"},
           {.background = highlight, .border = p.primary, .borderWidth = 2.f, .radius = k.radiusSm});
    t.rule({"DockDropOverlay", "", {}, "marker"}, {.background = p.surfaceRaised,
                                                  .foreground = p.textMuted,
                                                  .border = p.border,
                                                  .borderWidth = 1.f,
                                                  .radius = k.radiusSm,
                                                  .shadow = k.elevation1});
    t.rule({"DockDropOverlay", "", {}, "markerHot"},
           {.background = p.primary, .foreground = p.onPrimary, .border = p.primary, .borderWidth = 1.f,
            .radius = k.radiusSm});
    // Colours (2d-1): the picker's previews and the checkerboard under translucent colours (its
    // light and dark 6-unit squares are the checker part's background and foreground).
    t.rule({"ColorPicker", "", {}, "preview"}, {.border = p.border, .borderWidth = 1.f, .radius = k.radiusSm});
    t.rule({"ColorPicker", "", {}, "checker"}, {.background = p.surfaceRaised, .foreground = p.border});
    // The saturation-value area and its 12-unit ring.
    t.rule({"ColorArea"}, {.border = p.border,
                           .borderWidth = 1.f,
                           .radius = k.radiusSm,
                           .focusRing = FocusRing{p.focusRing, 2.f, 0.f}});
    t.rule({"ColorArea", "", {}, "marker"},
           {.border = kWhite, .borderWidth = 2.f, .radius = 6.f, .shadow = k.elevation1});
    // The hue and alpha strips.
    t.rule({"ColorStrip"}, {.border = p.border,
                            .borderWidth = 1.f,
                            .radius = k.radiusSm,
                            .focusRing = FocusRing{p.focusRing, 2.f, 0.f}});
    t.rule({"ColorStrip", "", {}, "thumb"},
           {.background = kWhite, .border = p.border, .borderWidth = 1.f, .radius = 2.f, .shadow = k.elevation1});
    t.rule({"ColorStrip", "", {}, "checker"}, {.background = p.surfaceRaised, .foreground = p.border});
    // A swatch button: Button's look with a small padding around the swatch.
    t.rule({"ColorButton"}, {.background = p.surfaceRaised,
                             .foreground = p.text,
                             .border = p.border,
                             .borderWidth = 1.f,
                             .radius = k.radiusSm,
                             .padding = Insets::all(3),
                             .shadow = k.elevation1,
                             .transitionSeconds = k.transitionSeconds});
    t.rule({"ColorButton", "", WidgetState::Hovered}, {.backgroundMix = hoverMix});
    t.rule({"ColorButton", "", WidgetState::Pressed}, {.backgroundMix = pressMix});
    t.rule({"ColorButton", "", WidgetState::Disabled}, {.foreground = p.textMuted, .clearShadow = true});
    t.rule({"ColorButton", "", WidgetState::Invalid}, {.border = p.danger});  // a refused value
    t.rule({"ColorButton", "", {}, "swatch"}, {.border = p.border, .borderWidth = 1.f, .radius = k.radiusSm});
    t.rule({"ColorButton", "", {}, "checker"}, {.background = p.surfaceRaised, .foreground = p.border});
    // The property grid: category headers on a raised strip, rows on the grid's background; the
    // chevrons and the element grip muted, the insertion line (2 units) primary.
    t.rule({"PropertyGrid"}, {.background = Color{0, 0, 0, 0}});
    t.rule({"PropertyCategory"}, {.background = p.surfaceRaised,
                                  .foreground = p.text,
                                  .padding = Insets{k.itemPadX, k.itemPadY, k.itemPadX, k.itemPadY},
                                  .focusRing = FocusRing{p.focusRing, 2.f, -2.f}});
    t.rule({"PropertyCategory", "", WidgetState::Hovered}, {.backgroundMix = hoverMix});
    t.rule({"PropertyCategory", "", {}, "arrow"}, {.foreground = p.textMuted});
    t.rule({"PropertyRow"}, {.background = Color{0, 0, 0, 0},
                             .padding = Insets{k.itemPadX, 2.f, k.itemPadX, 2.f},
                             .focusRing = FocusRing{p.focusRing, 1.f, -1.f}});
    t.rule({"PropertyRow", "", {}, "arrow"}, {.foreground = p.textMuted});
    t.rule({"PropertyRow", "", {}, "grip"}, {.foreground = p.textMuted});
    t.rule({"PropertyRow", "", {}, "insert"}, {.background = p.primary});
    // A row a drag it accepts is over.
    t.rule({"PropertyRow", "drop"}, {.background = highlight});
    // A property's read error, and its notes ("No editor for ...").
    t.rule({"Label", "property-error"}, {.foreground = p.danger});
    t.rule({"Label", "property-note"}, {.foreground = p.textMuted});
    // HUD (3f): an edge indicator's arrow (world_anchor.hpp).
    t.rule({"WorldAnchorLayer", "", {}, "arrow"}, {.background = p.primary});
    // HUD (3f): transient numbers and pop-ups (transients.hpp).
    t.rule({"TransientLayer"}, {.foreground = p.text, .fontSize = 16.f});
    // HUD (3f): the minimap (minimap.hpp): its Circle shape paints the background and border
    // round itself (ignoring the radius), Rect uses the ordinary corner radius; its player arrow
    // and marker dots.
    t.rule({"Minimap"}, {.background = p.surface,
                         .border = p.border,
                         .borderWidth = 1.f,
                         .radius = k.radiusMd,
                         .padding = Insets::all(4)});
    t.rule({"Minimap", "", {}, "player"}, {.background = p.primary});
    t.rule({"Minimap", "", {}, "marker"}, {.background = p.warning});
    // HUD (3f): the compass strip (minimap.hpp): a translucent surface; its ticks, labels,
    // marker dots and centre mark.
    Color compassBg = p.surface;
    compassBg.a = 0xCC;  // 80%
    t.rule({"Compass"}, {.background = compassBg, .padding = Insets{8, 4, 8, 4}});
    t.rule({"Compass", "", {}, "tick"}, {.foreground = p.textMuted});
    t.rule({"Compass", "", {}, "label"}, {.foreground = p.text, .fontSize = 11.f});
    t.rule({"Compass", "", {}, "center"}, {.foreground = p.primary});
    t.rule({"Compass", "", {}, "marker"}, {.background = p.warning});
    // HUD (3g): the crosshair (crosshair.hpp): its foreground, the X-shaped hit marker and the
    // 1 px outline drawn under the arms.
    t.rule({"Crosshair"}, {.foreground = p.text});
    t.rule({"Crosshair", "", {}, "hit"}, {.foreground = p.danger});
    t.rule({"Crosshair", "", {}, "outline"}, {.background = Color{0, 0, 0, 0x80}});
    // Code (widgetbox::code, 2f): the syntax classes' colours (TextSpan.<class>, the custom
    // syntax-* tokens in the theme files), and the embedded JetBrains Mono for code TextEdits
    // (tag "code") and code-only hover cards.
    struct Syntax { const char* cls; std::uint32_t dark, light; };
    for (const Syntax& s : {Syntax{"keyword", 0x569CD6FF, 0x0000FFFF}, Syntax{"type", 0x4EC9B0FF, 0x247A93FF},
                            Syntax{"builtin", 0xDCDCAAFF, 0x795E26FF}, Syntax{"constant", 0x569CD6FF, 0x0000FFFF},
                            Syntax{"function", 0xDCDCAAFF, 0x795E26FF}, Syntax{"number", 0xB5CEA8FF, 0x098155FF},
                            Syntax{"string", 0xCE9178FF, 0xA31515FF}, Syntax{"escape", 0xD7BA7DFF, 0xE40000FF},
                            Syntax{"comment", 0x6A9955FF, 0x008000FF},
                            Syntax{"preprocessor", 0xC586C0FF, 0xAF00DBFF},
                            Syntax{"decorator", 0xDCDCAAFF, 0x795E26FF}})
        t.rule({"TextSpan", s.cls}, {.foreground = Color::fromHex(k.isLight ? s.light : s.dark)});
    t.rule({"TextEdit", "code"}, {.fontFamily = "JetBrains Mono"});
    t.rule({"Label", "code-hover-code"}, {.fontFamily = "JetBrains Mono"});
    // The signature hint: the active parameter, and the signature's and parameter's documentation.
    t.rule({"Label", "active-parameter"}, {.foreground = p.primary, .fontWeight = 600});
    t.rule({"Label", "code-signature-doc"}, {.foreground = p.textMuted});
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
                 .danger = Color::fromHex(0xF2545BFF),
                 .success = Color::fromHex(0x3FB950FF),
                 .warning = Color::fromHex(0xD29922FF),
                 .scrim = Color::fromHex(0x00000080)};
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
    k.palette.success = Color::fromHex(0x1A7F37FF);
    k.palette.warning = Color::fromHex(0x9A6700FF);
    k.palette.scrim = Color::fromHex(0x0000004D);
    // Half of dark's shadow alpha (integer division: 0x59 -> 44, 0x66 -> 51).
    k.elevation1.color.a = static_cast<std::uint8_t>(k.elevation1.color.a / 2);
    k.elevation2.color.a = static_cast<std::uint8_t>(k.elevation2.color.a / 2);
    return k;
}

namespace {
void applyEditorDensity(ThemeTokens& k) {
    k.fontSize = 12; k.spacingUnit = 3;
    k.radiusSm = 3; k.radiusMd = 4; k.radiusLg = 6;
    k.controlPadX = 8; k.controlPadY = 3; k.itemPadX = 6; k.itemPadY = 2; k.panelPad = 6;
    k.transitionSeconds = 0.08f;
}
}  // namespace

ThemeTokens editorDarkTokens() {
    ThemeTokens k = darkTokens();
    applyEditorDensity(k);
    return k;
}

ThemeTokens editorLightTokens() {
    ThemeTokens k = lightTokens();
    applyEditorDensity(k);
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

std::shared_ptr<const Theme> editorDark() {
    static const std::shared_ptr<const Theme> t = fromTokens(editorDarkTokens());
    return t;
}

std::shared_ptr<const Theme> editorLight() {
    static const std::shared_ptr<const Theme> t = fromTokens(editorLightTokens());
    return t;
}

}  // namespace wb::themes
