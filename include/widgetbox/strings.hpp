#pragma once

/// @file
/// The library's own texts by id, so an app can show them in another language: Strings, its plural
/// forms and the strings file.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wb {

enum class LayoutDirection : std::uint8_t;  // widget.hpp

/// @cond WB_INTERNAL
namespace detail {
struct StringsInto;
}
/// @endcond

/// @addtogroup languages
/// @{

/// One of the library's own texts. Strings::key gives its name in a strings file. The numbers are
/// not stable between versions; the keys are. A 1.x release may add texts: a switch over them needs a
/// default.
enum class StringId : std::uint16_t {
    EditCut,                  ///< `edit.cut`
    EditCopy,                 ///< `edit.copy`
    EditPaste,                ///< `edit.paste`
    EditSelectAll,            ///< `edit.select_all`
    EditMore,                 ///< `edit.more`
    EditMenuUndo,             ///< `edit_menu.undo`
    EditMenuRedo,             ///< `edit_menu.redo`
    EditMenuCut,              ///< `edit_menu.cut`
    EditMenuCopy,             ///< `edit_menu.copy`
    EditMenuPaste,            ///< `edit_menu.paste`
    EditMenuSelectAll,        ///< `edit_menu.select_all`
    EditMenuFind,             ///< `edit_menu.find`
    FindName,                 ///< `find.name`
    FindPlaceholder,          ///< `find.placeholder`
    FindMatchCase,            ///< `find.match_case`
    FindMatchCaseTip,         ///< `find.match_case_tip`
    FindWholeWord,            ///< `find.whole_word`
    FindWholeWordTip,         ///< `find.whole_word_tip`
    FindRegexTip,             ///< `find.regex_tip`
    FindCloseTip,             ///< `find.close_tip`
    FindPreviousTip,          ///< `find.previous_tip`
    FindNextTip,              ///< `find.next_tip`
    FindReplacePlaceholder,   ///< `find.replace_placeholder`
    FindReplace,              ///< `find.replace`
    FindReplaceTip,           ///< `find.replace_tip`
    FindReplaceAll,           ///< `find.replace_all`
    FindReplaceAllTip,        ///< `find.replace_all_tip`
    FindResults,              ///< `find.results`, a counted text
    FindResultsSoFar,         ///< `find.results_so_far`, a counted text
    FindNoResults,            ///< `find.no_results`
    FindPosition,             ///< `find.position`
    FindPositionUnknown,      ///< `find.position_unknown`
    FindReplaced,             ///< `find.replaced`, a counted text
    FindReplacedStopped,      ///< `find.replaced_stopped`, a counted text
    FindErrorParenthesis,     ///< `find.error.parenthesis`
    FindErrorNothingToRepeat, ///< `find.error.nothing_to_repeat`
    FindErrorRepeatTooLarge,  ///< `find.error.repeat_too_large`
    FindErrorRepeatRange,     ///< `find.error.repeat_range`
    FindErrorTooDeep,         ///< `find.error.too_deep`
    FindErrorBackslash,       ///< `find.error.backslash`
    FindErrorEscape,          ///< `find.error.escape`
    FindErrorClass,           ///< `find.error.class`
    FindErrorRange,           ///< `find.error.range`
    FindErrorTooComplex,      ///< `find.error.too_complex`
    KeyCtrl,                  ///< `key.ctrl`
    KeyAlt,                   ///< `key.alt`
    KeyShift,                 ///< `key.shift`
    KeySuper,                 ///< `key.super`
    KeyEnter,                 ///< `key.enter`
    KeyEscape,                ///< `key.escape`
    KeyTab,                   ///< `key.tab`
    KeySpace,                 ///< `key.space`
    KeyBackspace,             ///< `key.backspace`
    KeyDelete,                ///< `key.delete`
    KeyInsert,                ///< `key.insert`
    KeyHome,                  ///< `key.home`
    KeyEnd,                   ///< `key.end`
    KeyPageUp,                ///< `key.page_up`
    KeyPageDown,              ///< `key.page_down`
    KeyLeft,                  ///< `key.left`
    KeyRight,                 ///< `key.right`
    KeyUp,                    ///< `key.up`
    KeyDown,                  ///< `key.down`
    KeyMenu,                  ///< `key.menu`
    KeyBack,                  ///< `key.back`
    KeyUnknown,               ///< `key.unknown`
    MenuName,                 ///< `menu.name`
    PromptXboxMenu,           ///< `prompt.xbox.menu`
    PromptXboxView,           ///< `prompt.xbox.view`
    PromptXboxGuide,          ///< `prompt.xbox.guide`
    PromptXboxShare,          ///< `prompt.xbox.share`
    PromptPlayStationOptions, ///< `prompt.playstation.options`
    PromptPlayStationShare,   ///< `prompt.playstation.share`
    PromptPlayStationMic,     ///< `prompt.playstation.mic`
    PromptNintendoHome,       ///< `prompt.nintendo.home`
    PromptNintendoCapture,    ///< `prompt.nintendo.capture`
    PromptTouchpad,           ///< `prompt.touchpad`
    PromptCross,              ///< `prompt.cross`
    PromptCircle,             ///< `prompt.circle`
    PromptSquare,             ///< `prompt.square`
    PromptTriangle,           ///< `prompt.triangle`
    PromptDpadUp,             ///< `prompt.dpad_up`
    PromptDpadDown,           ///< `prompt.dpad_down`
    PromptDpadLeft,           ///< `prompt.dpad_left`
    PromptDpadRight,          ///< `prompt.dpad_right`
    BindingCapturing,         ///< `binding.capturing`
    ToolbarMore,              ///< `toolbar.more`
    ToolbarTip,               ///< `toolbar.tip`
    DialogOk,                  ///< `dialog.ok`
    DialogCancel,              ///< `dialog.cancel`
    DialogNotANumber,          ///< `dialog.not_a_number`
    DialogNumberRange,         ///< `dialog.number_range`
    DialogNumberAtLeast,       ///< `dialog.number_at_least`
    DialogNumberAtMost,        ///< `dialog.number_at_most`
    FileOpenTitle,             ///< `file.open_title`
    FileOpen,                  ///< `file.open`
    FileSaveTitle,             ///< `file.save_title`
    FileSave,                  ///< `file.save`
    FileSelectFolderTitle,     ///< `file.select_folder_title`
    FileSelectFolder,          ///< `file.select_folder`
    FileBack,                  ///< `file.back`
    FileForward,               ///< `file.forward`
    FileUp,                    ///< `file.up`
    FileRefresh,               ///< `file.refresh`
    FileNewFolder,             ///< `file.new_folder`
    FileNewFolderName,         ///< `file.new_folder_name`
    FileNewFolderNameNumbered, ///< `file.new_folder_name_numbered`
    FileShowHidden,            ///< `file.show_hidden`
    FileLocationName,          ///< `file.location_name`
    FilePlacesName,            ///< `file.places_name`
    FileListName,              ///< `file.list_name`
    FileNameLabel,             ///< `file.name_label`
    FileNameName,              ///< `file.name_name`
    FileTypeName,              ///< `file.type_name`
    FileColumnName,            ///< `file.column.name`
    FileColumnSize,            ///< `file.column.size`
    FileColumnModified,        ///< `file.column.modified`
    FilePlaceHome,             ///< `file.place.home`
    FilePlaceDesktop,          ///< `file.place.desktop`
    FilePlaceDocuments,        ///< `file.place.documents`
    FilePlaceDownloads,        ///< `file.place.downloads`
    FilePlaceCache,            ///< `file.place.cache`
    FileSizeBytes,             ///< `file.size.bytes`
    FileSizeKilobytes,         ///< `file.size.kilobytes`
    FileSizeMegabytes,         ///< `file.size.megabytes`
    FileSizeGigabytes,         ///< `file.size.gigabytes`
    FileSizeTerabytes,         ///< `file.size.terabytes`
    FileSizePetabytes,         ///< `file.size.petabytes`
    FileSizeExabytes,          ///< `file.size.exabytes`
    FileErrorNoFolder,         ///< `file.error.no_folder`
    FileErrorNoAccess,         ///< `file.error.no_access`
    FileErrorCannotList,       ///< `file.error.cannot_list`
    FileErrorNoFile,           ///< `file.error.no_file`
    FileErrorCreateFolder,     ///< `file.error.create_folder`
    FileReplaceTitle,          ///< `file.replace.title`
    FileReplaceQuestion,       ///< `file.replace.question`
    FileReplaceAccept,         ///< `file.replace.accept`
    ItemNotEditable,           ///< `item.not_editable`
    ItemEditorName,            ///< `item.editor_name`
    PropertyName,            ///< `property.name`
    PropertySearch,          ///< `property.search`
    PropertyNone,            ///< `property.none`
    PropertyElement,         ///< `property.element`
    PropertyElements,        ///< `property.elements`, a counted text
    PropertyElementsMixed,   ///< `property.elements_mixed`
    PropertyArraysDiffer,    ///< `property.arrays_differ`
    PropertyShowMore,        ///< `property.show_more`, a counted text
    PropertyNoEditor,        ///< `property.no_editor`
    PropertyErrorMessage,    ///< `property.error.message`
    PropertyErrorUnknown,    ///< `property.error.unknown`
    PropertyErrorWrongType,  ///< `property.error.wrong_type`
    PropertyMenuCopy,        ///< `property_menu.copy`
    PropertyMenuPaste,       ///< `property_menu.paste`
    PropertyMenuCopyValue,   ///< `property_menu.copy_value`
    PropertyMenuPasteValue,  ///< `property_menu.paste_value`
    PropertyMenuReset,       ///< `property_menu.reset`
    PropertyMenuInsertAbove, ///< `property_menu.insert_above`
    PropertyMenuRemove,      ///< `property_menu.remove`
    PropertyMenuMoveUp,      ///< `property_menu.move_up`
    PropertyMenuMoveDown,    ///< `property_menu.move_down`
    PropertyMenuAdd,         ///< `property_menu.add`
    PropertyUndoEdit,        ///< `property_undo.edit`
    PropertyUndoDrop,        ///< `property_undo.drop`
    PropertyUndoPaste,       ///< `property_undo.paste`
    PropertyUndoReset,       ///< `property_undo.reset`
    PropertyUndoAdd,         ///< `property_undo.add`
    PropertyUndoRemove,      ///< `property_undo.remove`
    PropertyUndoMove,        ///< `property_undo.move`
    DockEmpty,               ///< `dock.empty`
    DockMenuMaximize,        ///< `dock_menu.maximize`
    DockMenuRestore,         ///< `dock_menu.restore`
    DockMenuFloat,           ///< `dock_menu.float`
    DockMenuDockBack,        ///< `dock_menu.dock_back`
    DockMenuDockTo,          ///< `dock_menu.dock_to`
    DockMenuClose,           ///< `dock_menu.close`
    ColorPickerName,         ///< `color.picker_name`
    ColorAreaName,           ///< `color.area_name`
    ColorAreaValue,          ///< `color.area_value`
    ColorHueDegrees,         ///< `color.hue_degrees`, a counted text
    ColorHex,                ///< `color.hex`
    ColorModel,              ///< `color.model`
    ColorModelRgb,           ///< `color.model_rgb`
    ColorModelHsv,           ///< `color.model_hsv`
    ColorRed,                ///< `color.red`
    ColorGreen,              ///< `color.green`
    ColorBlue,               ///< `color.blue`
    ColorHue,                ///< `color.hue`
    ColorSaturation,         ///< `color.saturation`
    ColorValue,              ///< `color.value`
    ColorAlpha,              ///< `color.alpha`
    ColorIntensity,          ///< `color.intensity`
    ColorLetterRed,          ///< `color.letter.red`
    ColorLetterGreen,        ///< `color.letter.green`
    ColorLetterBlue,         ///< `color.letter.blue`
    ColorLetterHue,          ///< `color.letter.hue`
    ColorLetterSaturation,   ///< `color.letter.saturation`
    ColorLetterValue,        ///< `color.letter.value`
    ColorLetterAlpha,        ///< `color.letter.alpha`
    ColorIntensityLabel,     ///< `color.intensity_label`
    ColorSwatch,             ///< `color.swatch`
    ColorOriginal,           ///< `color.original`
    ColorCurrent,            ///< `color.current`
    CompassName,             ///< `compass.name`
    CompassHeading,          ///< `compass.heading`, a counted text
    CompassNorth,            ///< `compass.north`
    CompassNorthEast,        ///< `compass.north_east`
    CompassEast,             ///< `compass.east`
    CompassSouthEast,        ///< `compass.south_east`
    CompassSouth,            ///< `compass.south`
    CompassSouthWest,        ///< `compass.south_west`
    CompassWest,             ///< `compass.west`
    CompassNorthWest,        ///< `compass.north_west`
    MapName,                 ///< `map.name`
    StickName,               ///< `stick.name`
    ScreensName,             ///< `screens.name`
    TabsName,                ///< `tabs.name`
    SplitterHandle,          ///< `splitter.handle`
    TableAscending,          ///< `table.ascending`
    TableDescending,         ///< `table.descending`
    ProgressBusy,            ///< `progress.busy`
    ValuePercent,            ///< `value.percent`
    CalendarName,            ///< `calendar.name`
    CalendarPreviousMonth,   ///< `calendar.previous_month`
    CalendarNextMonth,       ///< `calendar.next_month`
    CalendarTitle,           ///< `calendar.title`
    CalendarDay,             ///< `calendar.day`
    DateName,                ///< `date.name`
    DateChoose,              ///< `date.choose`
    DateErrorNotADate,       ///< `date.error.not_a_date`
    DateErrorTooEarly,       ///< `date.error.too_early`
    DateErrorTooLate,        ///< `date.error.too_late`
    TimeName,                ///< `time.name`
    TimeHours,               ///< `time.hours`
    TimeMinutes,             ///< `time.minutes`
    TimeSeconds,             ///< `time.seconds`
    TimeAmPm,                ///< `time.am_pm`
    AccessActionExpand,              ///< `access.action.expand`
    AccessActionCollapse,            ///< `access.action.collapse`
    AccessActionMenu,                ///< `access.action.menu`
    AccessActionRefresh,             ///< `access.action.refresh`
    AccessActionEdit,                ///< `access.action.edit`
    AccessActionOf,                  ///< `access.action_of`
    AccessInvalid,                   ///< `access.invalid`
    AccessDescriptionInvalid,        ///< `access.description_invalid`
    AccessNameAndDescription,        ///< `access.name_and_description`
    AccessTypeCell,                  ///< `access.type.cell`
    AccessTypeSplitter,              ///< `access.type.splitter`
    AccessTypeStatus,                ///< `access.type.status`
    AccessTypeAlert,                 ///< `access.type.alert`
    AccessTypeSwitch,                ///< `access.type.switch`
    AccessRoleApplication,           ///< `access.role.application`
    AccessRolePanel,                 ///< `access.role.panel`
    AccessRoleLabel,                 ///< `access.role.label`
    AccessRolePushButton,            ///< `access.role.push_button`
    AccessRoleToggleButton,          ///< `access.role.toggle_button`
    AccessRoleCheckBox,              ///< `access.role.check_box`
    AccessRoleRadioButton,           ///< `access.role.radio_button`
    AccessRoleSlider,                ///< `access.role.slider`
    AccessRoleSpinButton,            ///< `access.role.spin_button`
    AccessRoleProgressBar,           ///< `access.role.progress_bar`
    AccessRoleEntry,                 ///< `access.role.entry`
    AccessRolePasswordText,          ///< `access.role.password_text`
    AccessRoleText,                  ///< `access.role.text`
    AccessRoleComboBox,              ///< `access.role.combo_box`
    AccessRoleList,                  ///< `access.role.list`
    AccessRoleListItem,              ///< `access.role.list_item`
    AccessRoleTree,                  ///< `access.role.tree`
    AccessRoleTreeItem,              ///< `access.role.tree_item`
    AccessRoleTable,                 ///< `access.role.table`
    AccessRoleTableRow,              ///< `access.role.table_row`
    AccessRoleTableCell,             ///< `access.role.table_cell`
    AccessRoleColumnHeader,          ///< `access.role.column_header`
    AccessRolePageTabList,           ///< `access.role.page_tab_list`
    AccessRolePageTab,               ///< `access.role.page_tab`
    AccessRoleMenu,                  ///< `access.role.menu`
    AccessRoleMenuBar,               ///< `access.role.menu_bar`
    AccessRoleMenuItem,              ///< `access.role.menu_item`
    AccessRoleToolBar,               ///< `access.role.tool_bar`
    AccessRoleSeparator,             ///< `access.role.separator`
    AccessRoleImage,                 ///< `access.role.image`
    AccessRoleDialog,                ///< `access.role.dialog`
    AccessRoleAlert,                 ///< `access.role.alert`
    AccessRoleStatusBar,             ///< `access.role.status_bar`
    AccessRoleScrollPane,            ///< `access.role.scroll_pane`
    AccessRoleSplitPane,             ///< `access.role.split_pane`
    AccessRoleFrame,                 ///< `access.role.frame`
    AccessRoleToolTip,               ///< `access.role.tool_tip`
    AccessLinuxActionClick,          ///< `access.linux_action.click`
    AccessLinuxActionFocus,          ///< `access.linux_action.focus`
    AccessLinuxActionIncrement,      ///< `access.linux_action.increment`
    AccessLinuxActionDecrement,      ///< `access.linux_action.decrement`
    AccessLinuxActionExpand,         ///< `access.linux_action.expand`
    AccessLinuxActionCollapse,       ///< `access.linux_action.collapse`
    AccessLinuxActionShowMenu,       ///< `access.linux_action.show_menu`
    AccessLinuxActionScrollForward,  ///< `access.linux_action.scroll_forward`
    AccessLinuxActionScrollBackward, ///< `access.linux_action.scroll_backward`
    AccessLinuxActionDismiss,        ///< `access.linux_action.dismiss`
    AccessLinuxActionRefresh,        ///< `access.linux_action.refresh`
    AccessLinuxActionEdit,           ///< `access.linux_action.edit`
    CodeMenuGoToDefinition,          ///< `code_menu.go_to_definition`
    CodeCompletionsName,             ///< `code.completions_name`
    CodeHoverName,                   ///< `code.hover_name`
    CodeSignatureName,               ///< `code.signature_name`
    KeyLeftShift,            ///< `key.left_shift`
    KeyRightShift,           ///< `key.right_shift`
    KeyLeftCtrl,             ///< `key.left_ctrl`
    KeyRightCtrl,            ///< `key.right_ctrl`
    KeyLeftAlt,              ///< `key.left_alt`
    KeyRightAlt,             ///< `key.right_alt`
    KeyLeftSuper,            ///< `key.left_super`
    KeyRightSuper,           ///< `key.right_super`
    KeyCapsLock,             ///< `key.caps_lock`
    KeyKeypad,               ///< `key.keypad`
    KeyNumLock,              ///< `key.num_lock`
    KeyNonUsBackslash,       ///< `key.non_us_backslash`
    KeyPrintScreen,          ///< `key.print_screen`
    KeyScrollLock,           ///< `key.scroll_lock`
    KeyPause,                ///< `key.pause`
    KeyBindingCapturing,     ///< `key_binding.capturing`
    MousePrimary,            ///< `mouse.primary`
    MouseMiddle,             ///< `mouse.middle`
    MouseSecondary,          ///< `mouse.secondary`
    MouseBack,               ///< `mouse.back`
    MouseForward,            ///< `mouse.forward`
    WheelUp,                 ///< `wheel.up`
    WheelDown,               ///< `wheel.down`
    WheelLeft,               ///< `wheel.left`
    WheelRight,              ///< `wheel.right`
    AccessRoleHeading,       ///< `access.role.heading`
    AccessRoleLink,          ///< `access.role.link`, on Android too
    TimeErrorTooEarly,       ///< `time.error.too_early`
    TimeErrorTooLate,        ///< `time.error.too_late`
    TimeErrorOutside,        ///< `time.error.outside`
    TimeInvalid,             ///< `time.invalid`
    BindingNone,             ///< `binding.none`
    AccessMaxLength,         ///< `access.max_length`, a counted text
    // A new id goes above Count, and its row in the same place of the table in strings.cpp (a
    // static_assert there compares the two).
    Count           ///< Not a text: how many there are.
};

/// The forms a counted text can have, as Unicode's CLDR names them. A language uses some of them:
/// English One and Other, Polish One, Few and Many (Other for fractions only).
enum class PluralForm : std::uint8_t {
    Zero,  ///< `zero`
    One,   ///< `one`: not only 1 in every language (Russian uses it for 21 too)
    Two,   ///< `two`
    Few,   ///< `few`
    Many,  ///< `many`
    Other  ///< `other`: every count without a form of its own
};

/// What replaces the placeholder `{name}` in a text.
struct StringArg {
    std::string_view name;  ///< The placeholder's name, without braces.
    std::string_view text;  ///< Put in as it is: braces in it mean nothing.
};

/// The library's own texts in one language. A value: it starts as English, and what is not set
/// stays English.
///
/// In a text given to set() `{name}` is a placeholder, and `{{` and `}}` are braces. Each text has
/// its own placeholders, many have none; a translation can move, repeat or leave them out.
///
/// A counted text ("1 result", "5 results") has a text for each PluralForm its language uses.
/// The language picks the form by CLDR's rules for whole numbers.
class Strings {
public:
    /// The text that was set, or the English; the Other form of a counted text. A text whose id has
    /// no placeholders is ready to show, its doubled braces made single. One with placeholders still
    /// has them, and its doubled braces: format() or plural() fills it in. Don't pass a text that
    /// shows a brace back to set(), which reads a single one as a placeholder or a mistake: double
    /// it again. The reference is good
    /// until this object is changed or destroyed. Reading allocates nothing after the first call in
    /// the process.
    const std::string& get(StringId id) const;
    /// One form of a counted text; Other when that form was not set. English when neither was.
    const std::string& get(StringId id, PluralForm form) const;

    /// Sets a text; for a counted text, its Other form. Returns what is wrong with `text` (an
    /// unknown placeholder, a lone brace) and then keeps the old one; nullopt when it was set. An
    /// empty text is allowed.
    std::optional<std::string> set(StringId id, std::string text);
    /// Sets one form of a counted text. An error for a text that has no forms.
    std::optional<std::string> set(StringId id, PluralForm form, std::string text);

    /// The text with its placeholders filled in. A placeholder without an argument stays as it is
    /// written.
    std::string format(StringId id, std::initializer_list<StringArg> args) const;
    /// The form for `count`, filled in. `{count}` is `count` in plain digits, unless `args` has a
    /// "count" of its own ("1000+").
    std::string plural(StringId id, std::uint64_t count, std::initializer_list<StringArg> args) const;

    /// The language of the texts as a tag such as "pl", "pt-BR" or "pt_BR", in any case. It picks
    /// the plural rule, replacing one set by setPluralRule. A language without a rule in CLDR gets
    /// the English one.
    void setLanguage(std::string_view tag);
    /// The tag as it was given; "en" at the start.
    const std::string& language() const { return language_; }
    /// The app's own plural rule, until the next setLanguage. An empty function goes back to the
    /// language's rule. plural() and missing() call it, on whichever thread they are called, and a
    /// copy of this object shares what the rule refers to: it must be safe to call from every
    /// thread that has one, also at the same time. The last copy also destroys the rule, and that may
    /// be on another thread than the one that set it (a screen reader's bridge keeps a copy).
    void setPluralRule(std::function<PluralForm(std::uint64_t)> rule);

    /// The texts that are still English. A counted text is one of them when some whole number would
    /// show its English: its Other form was not set, nor every form the plural rule uses. The rule
    /// is asked about 0 to 200, 1000, 100000 and 1000000, which is enough for every language's
    /// rule; a form that an app's own rule uses only for other numbers is not noticed.
    std::vector<StringId> missing() const;

    /// Every id, in order.
    static std::span<const StringId> all();
    /// The id's name in a strings file, such as `edit.select_all`. It does not change between
    /// versions.
    static std::string_view key(StringId id);
    /// The id whose key is `name`.
    static std::optional<StringId> find(std::string_view name);
    /// The English text; the Other form of a counted text.
    static std::string_view english(StringId id);
    /// Where the text is shown, for the translator.
    static std::string_view note(StringId id);

private:
    /// @cond WB_INTERNAL
    friend struct detail::StringsInto;
    /// @endcond
    struct Entry {
        StringId id;
        PluralForm form;
        std::string text;
        std::pair<StringId, PluralForm> place() const { return {id, form}; }
    };
    PluralForm formFor(std::uint64_t count) const;
    const std::string* findSet(StringId id, PluralForm form) const;
    const std::string& pluralText(StringId id, std::uint64_t count) const;
    std::optional<std::string> store(StringId id, PluralForm form, std::string text);

    std::vector<Entry> set_;  // only what was set, sorted by id and form
    std::string language_ = "en";
    std::uint8_t ruleGroup_ = 0;  // a detail::PluralGroup; 0 is English's
    std::function<PluralForm(std::uint64_t)> rule_;
};

/// The direction a language is written in, for Context::setLayoutDirection: RightToLeft for Arabic,
/// Hebrew, Persian, Urdu and the like. `language` is a tag such as "ar-EG", "he" or "fa_IR.UTF-8",
/// in any case. A script in it decides first: "az-Arab" is RightToLeft and "ks-Deva" is not. Any
/// other language, and what is no tag, is LeftToRight. LayoutDirection's values are in
/// widgetbox/widget.hpp.
LayoutDirection languageDirection(std::string_view language);

/// One problem in a strings file.
struct StringsDiagnostic {
    std::string file;     ///< The name given to parseStrings.
    int line = 0;         ///< From 1.
    std::string message;  ///< What is wrong, in English.
    /// "<file>:<line>: error: <message>"; "<file>: error: <message>" when line is 0.
    std::string format() const;
};

/// What parseStrings read.
struct StringsParseResult {
    Strings strings;                             ///< Every good line, also when others are bad.
    std::vector<StringsDiagnostic> diagnostics;  ///< One for each bad line, in order.
};

/// Reads a strings file: UTF-8 text with one `key = "text"` on a line.
///
///     # A comment, also allowed after a text.
///     language = "pl"
///     edit.cut = "Wytnij"
///     find.results.one = "{count} wynik"
///     find.results.few = "{count} wyniki"
///     find.results.many = "{count} wynik\u{f3}w"
///
/// `key.one` and so on set one form of a counted text; its plain key sets Other. The escapes in a
/// text are `\"`, `\\`, `\n` and `\u{1F600}` (a code point in hex). `language` can stand anywhere in
/// the file. A line with a mistake is reported and skipped; of a key given twice the last one wins,
/// and that is reported too. After 50 problems one more says that the rest is not listed. `file` is
/// only used in the diagnostics.
StringsParseResult parseStrings(std::string_view text, std::string_view file = "<memory>");

/// A strings file to translate: every key with its note and its English. The lines of notes start
/// with "# "; a text's line is commented out by a single '#', to be removed when it is translated.
std::string stringsTemplate();

/// @}

}  // namespace wb
