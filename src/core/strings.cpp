#include "widgetbox/strings.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

#include "strings_detail.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

namespace {

// One text. To add one: its id in StringId (strings.hpp), and its row here in the same place.
struct Row {
    StringId id;
    std::string_view key;
    std::string_view english;       // the Other form of a counted text
    std::string_view one;           // the One form; empty for a text without forms
    std::string_view placeholders;  // the names a translation may use, separated by spaces
    std::string_view note;          // for the translator: where it is shown; one line
};

constexpr std::array<Row, static_cast<std::size_t>(StringId::Count)> kTable{{
    {StringId::EditCut, "edit.cut", "Cut", "", "",
     "Button of the bar over touch-selected text: moves the text to the clipboard. Keep it short."},
    {StringId::EditCopy, "edit.copy", "Copy", "", "",
     "Button of the bar over touch-selected text: copies the text. Keep it short."},
    {StringId::EditPaste, "edit.paste", "Paste", "", "",
     "Button of the bar over touch-selected text: inserts the clipboard's text. Keep it short."},
    {StringId::EditSelectAll, "edit.select_all", "Select All", "", "",
     "Button of the bar over touch-selected text: selects the whole text. Keep it short."},
    {StringId::EditMore, "edit.more", "More", "", "",
     "Button of the bar over touch-selected text: opens the text's menu. Keep it short."},
    {StringId::EditMenuUndo, "edit_menu.undo", "&Undo", "", "",
     "Text editor's menu. '&' stands before the letter that picks the item; '&&' is an ampersand."},
    {StringId::EditMenuRedo, "edit_menu.redo", "&Redo", "", "",
     "Text editor's menu, with '&' before the item's letter."},
    {StringId::EditMenuCut, "edit_menu.cut", "Cu&t", "", "", "Text editor's menu, with '&' before the item's letter."},
    {StringId::EditMenuCopy, "edit_menu.copy", "&Copy", "", "",
     "Text editor's menu, with '&' before the item's letter."},
    {StringId::EditMenuPaste, "edit_menu.paste", "&Paste", "", "",
     "Text editor's menu, with '&' before the item's letter."},
    {StringId::EditMenuSelectAll, "edit_menu.select_all", "Select &All", "", "",
     "Text editor's menu, with '&' before the item's letter."},
    {StringId::EditMenuFind, "edit_menu.find", "&Find...", "", "",
     "Text editor's menu, with '&' before the item's letter: opens the find bar."},
    {StringId::FindName, "find.name", "Find", "", "", "The find bar's name, read by a screen reader."},
    {StringId::FindPlaceholder, "find.placeholder", "Find", "", "",
     "Find bar: shown in the empty field for the text to find."},
    {StringId::FindMatchCase, "find.match_case", "Aa", "", "",
     "Find bar: the button for matching upper and lower case. Two or three letters."},
    {StringId::FindMatchCaseTip, "find.match_case_tip", "Match case ({shortcut})", "", "shortcut",
     "Find bar: tooltip of the button for matching upper and lower case."},
    {StringId::FindWholeWord, "find.whole_word", "W", "", "",
     "Find bar: the button for finding whole words only. One or two letters."},
    {StringId::FindWholeWordTip, "find.whole_word_tip", "Whole word ({shortcut})", "", "shortcut",
     "Find bar: tooltip of the button for finding whole words only."},
    {StringId::FindRegexTip, "find.regex_tip", "Regular expression ({shortcut})", "", "shortcut",
     "Find bar: tooltip of the button that reads the text to find as a regular expression."},
    {StringId::FindCloseTip, "find.close_tip", "Close (Escape)", "", "shortcut",
     "Find bar: tooltip of the close button. {shortcut} can stand for the key's name, here \"Esc\"."},
    {StringId::FindPreviousTip, "find.previous_tip", "Previous match ({shortcut})", "", "shortcut",
     "Find bar: tooltip of the button that goes to the match before."},
    {StringId::FindNextTip, "find.next_tip", "Next match ({shortcut})", "", "shortcut",
     "Find bar: tooltip of the button that goes to the match after."},
    {StringId::FindReplacePlaceholder, "find.replace_placeholder", "Replace", "", "",
     "Find bar: shown in the empty field for the new text."},
    {StringId::FindReplace, "find.replace", "Replace", "", "", "Find bar: button that replaces the current match."},
    {StringId::FindReplaceTip, "find.replace_tip", "Replace ({shortcut})", "", "shortcut",
     "Find bar: tooltip of the button that replaces the current match."},
    {StringId::FindReplaceAll, "find.replace_all", "Replace All", "", "",
     "Find bar: button that replaces every match."},
    {StringId::FindReplaceAllTip, "find.replace_all_tip", "Replace all ({shortcut})", "", "shortcut",
     "Find bar: tooltip of the button that replaces every match."},
    {StringId::FindResults, "find.results", "{count} results", "{count} result", "count",
     "Find bar: how many matches were found."},
    {StringId::FindResultsSoFar, "find.results_so_far", "{count} results", "{count} results", "count",
     "Find bar: at least this many matches; {count} ends in '+', as in 20000+."},
    {StringId::FindNoResults, "find.no_results", "No results", "", "", "Find bar: nothing was found."},
    {StringId::FindPosition, "find.position", "{current} of {count}", "", "current count",
     "Find bar: which match is selected, as in 2 of 5. {count} can end in '+'."},
    {StringId::FindPositionUnknown, "find.position_unknown", "? of {count}", "", "count",
     "Find bar: a match is selected, but not which one is known."},
    {StringId::FindReplaced, "find.replaced", "Replaced {count}", "Replaced {count}", "count",
     "Find bar: how many matches were replaced."},
    {StringId::FindReplacedStopped, "find.replaced_stopped", "Replaced {count} (search stopped early)",
     "Replaced {count} (search stopped early)", "count",
     "Find bar: how many matches were replaced before the search gave up on a long text."},
    {StringId::FindErrorParenthesis, "find.error.parenthesis", "Unbalanced parenthesis at {position}", "", "position",
     "Find bar, a mistake in a regular expression. {position} counts bytes from 0."},
    {StringId::FindErrorNothingToRepeat, "find.error.nothing_to_repeat",
     "Nothing to repeat at {position}", "", "position",
     "Find bar, a mistake in a regular expression: a '*' or '+' with nothing before it."},
    {StringId::FindErrorRepeatTooLarge, "find.error.repeat_too_large",
     "Repeat count too large at {position}", "", "position",
     "Find bar, a mistake in a regular expression, as in a{99999}."},
    {StringId::FindErrorRepeatRange, "find.error.repeat_range", "Invalid repeat range at {position}", "", "position",
     "Find bar, a mistake in a regular expression, as in a{5,2}."},
    {StringId::FindErrorTooDeep, "find.error.too_deep", "Pattern nested too deeply at {position}", "", "position",
     "Find bar, a mistake in a regular expression: too many groups inside each other."},
    {StringId::FindErrorBackslash, "find.error.backslash", "Trailing backslash at {position}", "", "position",
     "Find bar, a mistake in a regular expression: it ends in a backslash."},
    {StringId::FindErrorEscape, "find.error.escape", "Invalid escape at {position}", "", "position",
     "Find bar, a mistake in a regular expression: an unknown letter after a backslash."},
    {StringId::FindErrorClass, "find.error.class", "Unterminated character class at {position}", "", "position",
     "Find bar, a mistake in a regular expression: a '[' without its ']'."},
    {StringId::FindErrorRange, "find.error.range", "Invalid range at {position}", "", "position",
     "Find bar, a mistake in a regular expression, as in [z-a]."},
    {StringId::FindErrorTooComplex, "find.error.too_complex", "Pattern too complex", "", "",
     "Find bar: the regular expression is too long to run."},
    {StringId::KeyCtrl, "key.ctrl", "Ctrl", "", "", "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyAlt, "key.alt", "Alt", "", "", "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyShift, "key.shift", "Shift", "", "", "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeySuper, "key.super", "Super", "", "", "Name of a modifier in a shortcut: the Windows or Super key."},
    {StringId::KeyEnter, "key.enter", "Enter", "", "", "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyEscape, "key.escape", "Esc", "", "", "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyTab, "key.tab", "Tab", "", "", "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeySpace, "key.space", "Space", "", "", "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyBackspace, "key.backspace", "Backspace", "", "",
     "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyDelete, "key.delete", "Del", "", "", "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyInsert, "key.insert", "Ins", "", "", "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyHome, "key.home", "Home", "", "", "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyEnd, "key.end", "End", "", "", "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyPageUp, "key.page_up", "PgUp", "", "",
     "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyPageDown, "key.page_down", "PgDn", "", "",
     "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyLeft, "key.left", "Left", "", "", "Name of an arrow key in a shortcut."},
    {StringId::KeyRight, "key.right", "Right", "", "", "Name of an arrow key in a shortcut."},
    {StringId::KeyUp, "key.up", "Up", "", "", "Name of an arrow key in a shortcut."},
    {StringId::KeyDown, "key.down", "Down", "", "", "Name of an arrow key in a shortcut."},
    {StringId::KeyMenu, "key.menu", "Menu", "", "", "Name of the context menu key in a shortcut."},
    {StringId::KeyBack, "key.back", "Back", "", "", "Name of a phone's Back button in a shortcut."},
    {StringId::KeyUnknown, "key.unknown", "Unknown", "", "", "Shown in a shortcut for a key without a name."},
    {StringId::MenuName, "menu.name", "Menu", "", "", "Read by a screen reader for a menu that nothing else names."},
    {StringId::PromptXboxMenu, "prompt.xbox.menu", "Menu", "", "",
     "Name of a button printed on an Xbox controller, in button hints. Keep it short."},
    {StringId::PromptXboxView, "prompt.xbox.view", "View", "", "",
     "Name of a button printed on an Xbox controller, in button hints. Keep it short."},
    {StringId::PromptXboxGuide, "prompt.xbox.guide", "Guide", "", "",
     "The middle button of an Xbox or unknown controller, in button hints. Keep it short."},
    {StringId::PromptXboxShare, "prompt.xbox.share", "Share", "", "",
     "Name of a button printed on an Xbox controller, in button hints. Keep it short."},
    {StringId::PromptPlayStationOptions, "prompt.playstation.options", "Options", "", "",
     "Name of a button printed on a PlayStation controller, in button hints. Keep it short."},
    {StringId::PromptPlayStationShare, "prompt.playstation.share", "Share", "", "",
     "Name of a button printed on a PlayStation controller, in button hints. Keep it short."},
    {StringId::PromptPlayStationMic, "prompt.playstation.mic", "Mic", "", "",
     "The microphone button of a PlayStation controller, in button hints. Keep it short."},
    {StringId::PromptNintendoHome, "prompt.nintendo.home", "Home", "", "",
     "Name of a button printed on a Nintendo controller, in button hints. Keep it short."},
    {StringId::PromptNintendoCapture, "prompt.nintendo.capture", "Capture", "", "",
     "The screenshot button of a Nintendo controller, in button hints. Keep it short."},
    {StringId::PromptTouchpad, "prompt.touchpad", "Pad", "", "",
     "A controller's touchpad, in button hints. Keep it short."},
    {StringId::PromptCross, "prompt.cross", "Cross", "", "",
     "Read by a screen reader for a PlayStation controller's button."},
    {StringId::PromptCircle, "prompt.circle", "Circle", "", "",
     "Read by a screen reader for a PlayStation controller's button."},
    {StringId::PromptSquare, "prompt.square", "Square", "", "",
     "Read by a screen reader for a PlayStation controller's button."},
    {StringId::PromptTriangle, "prompt.triangle", "Triangle", "", "",
     "Read by a screen reader for a PlayStation controller's button."},
    {StringId::PromptDpadUp, "prompt.dpad_up", "D-pad Up", "", "",
     "Read by a screen reader for a controller's direction pad."},
    {StringId::PromptDpadDown, "prompt.dpad_down", "D-pad Down", "", "",
     "Read by a screen reader for a controller's direction pad."},
    {StringId::PromptDpadLeft, "prompt.dpad_left", "D-pad Left", "", "",
     "Read by a screen reader for a controller's direction pad."},
    {StringId::PromptDpadRight, "prompt.dpad_right", "D-pad Right", "", "",
     "Read by a screen reader for a controller's direction pad."},
    {StringId::BindingCapturing, "binding.capturing", "Press a button\u2026", "", "",
     "A button that waits for a controller's button, on a page for changing controls."},
    {StringId::ToolbarMore, "toolbar.more", "More", "", "",
     "Tooltip and spoken name of the button for the toolbar's items that have no room."},
    {StringId::ToolbarTip, "toolbar.tip", "{name} ({shortcut})", "", "name shortcut",
     "Tooltip of a toolbar button: the app's name for it and its shortcut, as in Save (Ctrl+S)."},
    {StringId::DialogOk, "dialog.ok", "OK", "", "", "Button that accepts a message, a question or an input dialog."},
    {StringId::DialogCancel, "dialog.cancel", "Cancel", "", "",
     "Button that closes a question, an input dialog or the file dialog without doing anything."},
    {StringId::DialogNotANumber, "dialog.not_a_number", "Enter a number", "", "",
     "Under the field of a dialog that asks for a number: the text is not one."},
    {StringId::DialogNumberRange, "dialog.number_range", "Enter a number from {min} to {max}", "", "min max",
     "Under the field of a dialog that asks for a number: it is outside the range."},
    {StringId::DialogNumberAtLeast, "dialog.number_at_least", "Enter a number of at least {min}", "", "min",
     "Under the field of a dialog that asks for a number: it is too small."},
    {StringId::DialogNumberAtMost, "dialog.number_at_most", "Enter a number of at most {max}", "", "max",
     "Under the field of a dialog that asks for a number: it is too large."},
    {StringId::FileOpenTitle, "file.open_title", "Open", "", "", "The file dialog's title when it opens files."},
    {StringId::FileOpen, "file.open", "Open", "", "", "File dialog: button that opens the chosen files."},
    {StringId::FileSaveTitle, "file.save_title", "Save", "", "", "The file dialog's title when it saves a file."},
    {StringId::FileSave, "file.save", "Save", "", "", "File dialog: button that saves under the name given."},
    {StringId::FileSelectFolderTitle, "file.select_folder_title", "Select Folder", "", "",
     "The file dialog's title when it asks for a folder."},
    {StringId::FileSelectFolder, "file.select_folder", "Select Folder", "", "",
     "File dialog: button that takes the chosen folder."},
    {StringId::FileBack, "file.back", "Back", "", "",
     "File dialog: button that goes to the folder shown before. Keep it short."},
    {StringId::FileForward, "file.forward", "Forward", "", "", "File dialog: button that undoes Back. Keep it short."},
    {StringId::FileUp, "file.up", "Up", "", "",
     "File dialog: button that goes to the folder holding this one. Keep it short."},
    {StringId::FileRefresh, "file.refresh", "Refresh", "", "",
     "File dialog: button that lists the folder again. Keep it short."},
    {StringId::FileNewFolder, "file.new_folder", "New Folder", "", "",
     "File dialog: button that makes a folder. Keep it short."},
    {StringId::FileNewFolderName, "file.new_folder_name", "New Folder", "", "",
     "Name on disk of a folder made in the file dialog. A text that can't be a folder's name is not used."},
    {StringId::FileNewFolderNameNumbered, "file.new_folder_name_numbered", "New Folder {number}", "", "number",
     "Name on disk of a new folder when the plain name is taken; {number} counts from 2 and must be there."},
    {StringId::FileShowHidden, "file.show_hidden", "Show hidden", "", "",
     "File dialog: checkbox that shows hidden files. Keep it short."},
    {StringId::FileLocationName, "file.location_name", "Location", "", "",
     "File dialog: the field with the folder's path, read by a screen reader."},
    {StringId::FilePlacesName, "file.places_name", "Places", "", "",
     "File dialog: the list of common folders, read by a screen reader."},
    {StringId::FileListName, "file.list_name", "Files", "", "",
     "File dialog: the table of files and folders, read by a screen reader."},
    {StringId::FileNameLabel, "file.name_label", "Name:", "", "",
     "File dialog: stands before the field for the file's name."},
    {StringId::FileNameName, "file.name_name", "Name", "", "",
     "File dialog: the field for the file's name, read by a screen reader."},
    {StringId::FileTypeName, "file.type_name", "File type", "", "",
     "File dialog: the choice of which files are listed, read by a screen reader."},
    {StringId::FileColumnName, "file.column.name", "Name", "", "", "File dialog: title of the column with the names."},
    {StringId::FileColumnSize, "file.column.size", "Size", "", "",
     "File dialog: title of the column with the files' sizes."},
    {StringId::FileColumnModified, "file.column.modified", "Modified", "", "",
     "File dialog: title of the column that says when a file was last changed."},
    {StringId::FilePlaceHome, "file.place.home", "Home", "", "",
     "File dialog: the user's own folder, in the list of common folders."},
    {StringId::FilePlaceDesktop, "file.place.desktop", "Desktop", "", "",
     "File dialog: the desktop's folder, in the list of common folders."},
    {StringId::FilePlaceDocuments, "file.place.documents", "Documents", "", "",
     "File dialog: the documents folder, in the list of common folders."},
    {StringId::FilePlaceDownloads, "file.place.downloads", "Downloads", "", "",
     "File dialog: the downloads folder, in the list of common folders."},
    {StringId::FilePlaceCache, "file.place.cache", "Cache", "", "",
     "File dialog: the app's folder for temporary files, in the list of common folders."},
    {StringId::FileSizeBytes, "file.size.bytes", "{size} B", "", "size",
     "File dialog: a file's size in bytes. Keep it short."},
    {StringId::FileSizeKilobytes, "file.size.kilobytes", "{size} KB", "", "size",
     "File dialog: a file's size in units of 1024 bytes. Keep it short."},
    {StringId::FileSizeMegabytes, "file.size.megabytes", "{size} MB", "", "size",
     "File dialog: a file's size in units of 1024 KB. Keep it short."},
    {StringId::FileSizeGigabytes, "file.size.gigabytes", "{size} GB", "", "size",
     "File dialog: a file's size in units of 1024 MB. Keep it short."},
    {StringId::FileSizeTerabytes, "file.size.terabytes", "{size} TB", "", "size",
     "File dialog: a file's size in units of 1024 GB. Keep it short."},
    {StringId::FileSizePetabytes, "file.size.petabytes", "{size} PB", "", "size",
     "File dialog: a file's size in units of 1024 TB. Keep it short."},
    {StringId::FileSizeExabytes, "file.size.exabytes", "{size} EB", "", "size",
     "File dialog: a file's size in units of 1024 PB. Keep it short."},
    {StringId::FileErrorNoFolder, "file.error.no_folder", "No such folder: {path}", "", "path",
     "File dialog: the folder to show is not there."},
    {StringId::FileErrorNoAccess, "file.error.no_access", "No access to the folder: {path}", "", "path",
     "File dialog: the user may not see what is in the folder."},
    {StringId::FileErrorCannotList, "file.error.cannot_list", "Cannot list {path}", "", "path",
     "File dialog: the folder could not be read for another reason."},
    {StringId::FileErrorNoFile, "file.error.no_file", "No such file: {name}", "", "name",
     "File dialog: the file to open is not there."},
    {StringId::FileErrorCreateFolder, "file.error.create_folder", "Cannot create folder", "", "",
     "File dialog: making a new folder failed."},
    {StringId::FileReplaceTitle, "file.replace.title", "Replace File", "", "",
     "Title of the question before a file is overwritten."},
    {StringId::FileReplaceQuestion, "file.replace.question",
     "\"{name}\" already exists. Do you want to replace it?", "", "name",
     "The question before a file is overwritten; {name} is the file's name."},
    {StringId::FileReplaceAccept, "file.replace.accept", "Replace", "", "", "Button that overwrites the file."},
    {StringId::ItemNotEditable, "item.not_editable", "This item cannot be edited.", "", "",
     "Shown over a row or cell in a list whose new text was refused."},
    {StringId::ItemEditorName, "item.editor_name", "Text", "", "",
     "Read by a screen reader for the field over a row or cell that nothing else names."},
    {StringId::PropertyName, "property.name", "Properties", "", "",
     "The property grid and its scrolling part, read by a screen reader."},
    {StringId::PropertySearch, "property.search", "Search", "", "",
     "Property grid: shown in the empty search field."},
    {StringId::PropertyNone, "property.none", "(none)", "", "",
     "Property grid: no option of a set of options is chosen."},
    {StringId::PropertyElement, "property.element", "Element {index}", "", "index",
     "Property grid: name of a list's element that has no name; {index} counts from 0."},
    {StringId::PropertyElements, "property.elements", "{count} elements", "{count} element", "count",
     "Property grid: how many elements a list has."},
    {StringId::PropertyElementsMixed, "property.elements_mixed", "\u2014 elements", "", "",
     "Property grid: several objects are chosen, and their lists have different numbers of elements."},
    {StringId::PropertyArraysDiffer, "property.arrays_differ", "Arrays differ in size", "", "",
     "Property grid: under such a list, in place of its elements."},
    {StringId::PropertyShowMore, "property.show_more", "Show {count} more", "Show {count} more", "count",
     "Property grid: button under a long list that shows this many more elements."},
    {StringId::PropertyNoEditor, "property.no_editor", "No editor for '{editor}'", "", "editor",
     "Property grid: the app has no field for this kind of value; {editor} is the kind's name in the app."},
    {StringId::PropertyErrorMessage, "property.error.message", "Error: {message}", "", "message",
     "Property grid: a value could not be read; {message} comes from the app."},
    {StringId::PropertyErrorUnknown, "property.error.unknown", "Error: unknown exception", "", "",
     "Property grid: a value could not be read, and the app does not say why."},
    {StringId::PropertyErrorWrongType, "property.error.wrong_type",
     "Error: the getter answered a value of another type", "", "",
     "Property grid: the app gave a value of the wrong kind, a mistake in the app."},
    {StringId::PropertyMenuCopy, "property_menu.copy", "Copy", "", "",
     "Property grid's row menu. '&' may mark the item's letter."},
    {StringId::PropertyMenuPaste, "property_menu.paste", "Paste", "", "",
     "Property grid's row menu. '&' may mark the item's letter."},
    {StringId::PropertyMenuCopyValue, "property_menu.copy_value", "Copy Value", "", "",
     "Property grid's row menu over a long text: copies all of it. '&' may mark the item's letter."},
    {StringId::PropertyMenuPasteValue, "property_menu.paste_value", "Paste Value", "", "",
     "Property grid's row menu over a long text: replaces all of it. '&' may mark the item's letter."},
    {StringId::PropertyMenuReset, "property_menu.reset", "Reset to Default", "", "",
     "Property grid's row menu. '&' may mark the item's letter."},
    {StringId::PropertyMenuInsertAbove, "property_menu.insert_above", "Insert Element Above", "", "",
     "Property grid's row menu on an element of a list. '&' may mark the item's letter."},
    {StringId::PropertyMenuRemove, "property_menu.remove", "Remove Element", "", "",
     "Property grid's row menu on an element of a list. '&' may mark the item's letter."},
    {StringId::PropertyMenuMoveUp, "property_menu.move_up", "Move Up", "", "",
     "Property grid's row menu on an element of a list. '&' may mark the item's letter."},
    {StringId::PropertyMenuMoveDown, "property_menu.move_down", "Move Down", "", "",
     "Property grid's row menu on an element of a list. '&' may mark the item's letter."},
    {StringId::PropertyMenuAdd, "property_menu.add", "Add Element", "", "",
     "Property grid's row menu on a list: adds one at its end. '&' may mark the item's letter."},
    {StringId::PropertyUndoEdit, "property_undo.edit", "Edit {property}", "", "property",
     "Undo name of a change in the property grid, as in Edit Color. {property} is the app's name for it."},
    {StringId::PropertyUndoDrop, "property_undo.drop", "Drop on {property}", "", "property",
     "Undo name of a change in the property grid, as in Drop on Texture. {property} is the app's name for it."},
    {StringId::PropertyUndoPaste, "property_undo.paste", "Paste {property}", "", "property",
     "Undo name of a change in the property grid, as in Paste Color. {property} is the app's name for it."},
    {StringId::PropertyUndoReset, "property_undo.reset", "Reset {property}", "", "property",
     "Undo name of a change in the property grid, as in Reset Color. {property} is the app's name for it."},
    {StringId::PropertyUndoAdd, "property_undo.add", "Add {property} Element", "", "property",
     "Undo name of a change in the property grid, as in Add Tags Element. {property} is the app's name for it."},
    {StringId::PropertyUndoRemove, "property_undo.remove", "Remove {property} Element", "", "property",
     "Undo name of a change in the property grid, as in Remove Tags Element. {property} is the app's name for it."},
    {StringId::PropertyUndoMove, "property_undo.move", "Move {property} Element", "", "property",
     "Undo name of a change in the property grid, as in Move Tags Element. {property} is the app's name for it."},
    {StringId::DockEmpty, "dock.empty", "Drop panels here", "", "",
     "Shown in the empty main area of a window with docked panels."},
    {StringId::DockMenuMaximize, "dock_menu.maximize", "Maximize", "", "",
     "Menu of a docked panel's tab. '&' may mark the item's letter."},
    {StringId::DockMenuRestore, "dock_menu.restore", "Restore", "", "",
     "Menu of a docked panel's tab: undoes Maximize. '&' may mark the item's letter."},
    {StringId::DockMenuFloat, "dock_menu.float", "Float", "", "",
     "Menu of a docked panel's tab: takes the panel out into a window of its own. '&' may mark the item's letter."},
    {StringId::DockMenuDockBack, "dock_menu.dock_back", "Dock Back", "", "",
     "Menu of a docked panel's tab: undoes Float. '&' may mark the item's letter."},
    {StringId::DockMenuDockTo, "dock_menu.dock_to", "Dock To...", "", "",
     "Menu of a docked panel's tab: asks for the panel's new place. '&' may mark the item's letter."},
    {StringId::DockMenuClose, "dock_menu.close", "Close", "", "",
     "Menu of a docked panel's tab. '&' may mark the item's letter."},
    {StringId::ColorPickerName, "color.picker_name", "Color picker", "", "",
     "Color picker: read by a screen reader for the window that picks a color."},
    {StringId::ColorAreaName, "color.area_name", "Saturation and value", "", "",
     "Color picker: read by a screen reader for the square that sets both; value is the brightness."},
    {StringId::ColorAreaValue, "color.area_value", "S {s}%, V {v}%", "", "s v",
     "Color picker: read by a screen reader for what the square is set to; {s} is the saturation, {v} the brightness."},
    {StringId::ColorHueDegrees, "color.hue_degrees", "{degrees} degrees", "{degrees} degrees", "degrees",
     "Color picker: read by a screen reader for the hue strip's position, 0 to 360."},
    {StringId::ColorHex, "color.hex", "Hex", "", "",
     "Color picker: read by a screen reader for the field with the color's code, as in #FF8800."},
    {StringId::ColorModel, "color.model", "Color model", "", "",
     "Color picker: read by a screen reader for the choice between RGB and HSV."},
    {StringId::ColorModelRgb, "color.model_rgb", "RGB", "", "", "Color picker: the choice of red, green and blue."},
    {StringId::ColorModelHsv, "color.model_hsv", "HSV", "", "",
     "Color picker: the choice of hue, saturation and value."},
    {StringId::ColorRed, "color.red", "Red", "", "", "Color picker: read by a screen reader for a field."},
    {StringId::ColorGreen, "color.green", "Green", "", "", "Color picker: read by a screen reader for a field."},
    {StringId::ColorBlue, "color.blue", "Blue", "", "", "Color picker: read by a screen reader for a field."},
    {StringId::ColorHue, "color.hue", "Hue", "", "",
     "Color picker: read by a screen reader for a field and a strip."},
    {StringId::ColorSaturation, "color.saturation", "Saturation", "", "",
     "Color picker: read by a screen reader for a field."},
    {StringId::ColorValue, "color.value", "Value", "", "",
     "Color picker: read by a screen reader for a field: the brightness."},
    {StringId::ColorAlpha, "color.alpha", "Alpha", "", "",
     "Color picker: read by a screen reader for a field and a strip: how opaque the color is."},
    {StringId::ColorIntensity, "color.intensity", "Intensity", "", "",
     "Color picker: read by a screen reader for a field: how much brighter than white."},
    {StringId::ColorLetterRed, "color.letter.red", "R", "", "",
     "Color picker: stands before the red field. One or two letters."},
    {StringId::ColorLetterGreen, "color.letter.green", "G", "", "",
     "Color picker: stands before the green field. One or two letters."},
    {StringId::ColorLetterBlue, "color.letter.blue", "B", "", "",
     "Color picker: stands before the blue field. One or two letters."},
    {StringId::ColorLetterHue, "color.letter.hue", "H", "", "",
     "Color picker: stands before the hue field. One or two letters."},
    {StringId::ColorLetterSaturation, "color.letter.saturation", "S", "", "",
     "Color picker: stands before the saturation field. One or two letters."},
    {StringId::ColorLetterValue, "color.letter.value", "V", "", "",
     "Color picker: stands before the value (brightness) field. One or two letters."},
    {StringId::ColorLetterAlpha, "color.letter.alpha", "A", "", "",
     "Color picker: stands before the alpha (opacity) field. One or two letters."},
    {StringId::ColorIntensityLabel, "color.intensity_label", "Intensity", "", "",
     "Color picker: stands before the field that says how much brighter than white the color is."},
    {StringId::ColorSwatch, "color.swatch", "Swatch", "", "",
     "Color picker: read by a screen reader for a button with a color to choose."},
    {StringId::ColorOriginal, "color.original", "Original", "", "",
     "Color picker: read by a screen reader for the button with the color before the change."},
    {StringId::ColorCurrent, "color.current", "Current", "", "",
     "Color picker: read by a screen reader for the box with the color chosen now."},
    {StringId::CompassName, "compass.name", "Compass", "", "", "A game's compass, read by a screen reader."},
    {StringId::CompassHeading, "compass.heading", "heading {degrees} degrees", "heading {degrees} degrees", "degrees",
     "Read by a screen reader for a game's compass and map: where the player looks, 0 to 359, north is 0."},
    {StringId::CompassNorth, "compass.north", "N", "", "",
     "Shown on a game's compass for north. One to three letters."},
    {StringId::CompassNorthEast, "compass.north_east", "NE", "", "",
     "Shown on a game's compass for north-east. One to three letters."},
    {StringId::CompassEast, "compass.east", "E", "", "", "Shown on a game's compass for east. One to three letters."},
    {StringId::CompassSouthEast, "compass.south_east", "SE", "", "",
     "Shown on a game's compass for south-east. One to three letters."},
    {StringId::CompassSouth, "compass.south", "S", "", "",
     "Shown on a game's compass for south. One to three letters."},
    {StringId::CompassSouthWest, "compass.south_west", "SW", "", "",
     "Shown on a game's compass for south-west. One to three letters."},
    {StringId::CompassWest, "compass.west", "W", "", "", "Shown on a game's compass for west. One to three letters."},
    {StringId::CompassNorthWest, "compass.north_west", "NW", "", "",
     "Shown on a game's compass for north-west. One to three letters."},
    {StringId::MapName, "map.name", "Map", "", "", "A game's small map, read by a screen reader."},
    {StringId::StickName, "stick.name", "Movement stick", "", "",
     "The stick on a touch screen that moves the player, read by a screen reader."},
    {StringId::ScreensName, "screens.name", "Screens", "", "",
     "A game's menu screens, read by a screen reader when the screen itself has no name."},
    {StringId::TabsName, "tabs.name", "Tabs", "", "",
     "A row of tabs that the app gave no name, read by a screen reader."},
    {StringId::SplitterHandle, "splitter.handle", "Splitter handle {n}", "", "n",
     "The bar between two areas that changes their sizes, read by a screen reader; {n} counts from 1."},
    {StringId::TableAscending, "table.ascending", "ascending", "", "",
     "Read by a screen reader for a table's column: its rows are sorted by it, smallest first."},
    {StringId::TableDescending, "table.descending", "descending", "", "",
     "Read by a screen reader for a table's column: its rows are sorted by it, largest first."},
    {StringId::ProgressBusy, "progress.busy", "busy", "", "",
     "Read by a screen reader for a progress bar that does not know how far it is."},
    {StringId::ValuePercent, "value.percent", "{number}%", "", "number",
     "Read by a screen reader for a bar, a slider or a splitter; {number} is a whole number."},
    {StringId::CalendarName, "calendar.name", "Calendar", "", "",
     "Read by a screen reader for a calendar without a name of its own."},
    {StringId::CalendarPreviousMonth, "calendar.previous_month", "Previous month", "", "",
     "Calendar: read by a screen reader for the button that shows the month before."},
    {StringId::CalendarNextMonth, "calendar.next_month", "Next month", "", "",
     "Calendar: read by a screen reader for the button that shows the month after."},
    {StringId::CalendarTitle, "calendar.title", "{month} {year}", "", "month year",
     "Calendar: the title over the days; {month} is the month's full name, as it stands alone."},
    {StringId::CalendarDay, "calendar.day", "{weekday} {day} {month} {year}", "", "weekday day month year",
     "Calendar: read by a screen reader for a day; {month} is the month's full name, as it stands in a date."},
    {StringId::DateName, "date.name", "Date", "", "",
     "Read by a screen reader for a date field without a name of its own."},
    {StringId::DateChoose, "date.choose", "Choose date", "", "",
     "Date field: read by a screen reader for the button that opens the calendar."},
    {StringId::DateErrorNotADate, "date.error.not_a_date", "Not a date (expected {date})", "", "date",
     "Date field: why the typed text is refused; {date} is an example of how to write one."},
    {StringId::DateErrorTooEarly, "date.error.too_early", "Before the earliest date {date}", "", "date",
     "Date field: why the typed date is refused; {date} is the first one allowed."},
    {StringId::DateErrorTooLate, "date.error.too_late", "After the latest date {date}", "", "date",
     "Date field: why the typed date is refused; {date} is the last one allowed."},
    {StringId::TimeName, "time.name", "Time", "", "",
     "Read by a screen reader for a time field without a name of its own."},
    {StringId::TimeHours, "time.hours", "Hours", "", "",
     "Time field: read by a screen reader for the part being set."},
    {StringId::TimeMinutes, "time.minutes", "Minutes", "", "",
     "Time field: read by a screen reader for the part being set."},
    {StringId::TimeSeconds, "time.seconds", "Seconds", "", "",
     "Time field: read by a screen reader for the part being set."},
    {StringId::TimeAmPm, "time.am_pm", "AM/PM", "", "",
     "Time field: read by a screen reader for the part being set, the half of the day."},
    {StringId::AccessActionExpand, "access.action.expand", "Expand", "", "",
     "Read by a screen reader as the name of an action, in its list of what a control can do: opens it to show "
     "what is inside."},
    {StringId::AccessActionCollapse, "access.action.collapse", "Collapse", "", "",
     "Read by a screen reader as the name of an action, in its list of what a control can do: closes it to "
     "hide what is inside."},
    {StringId::AccessActionMenu, "access.action.menu", "Menu", "", "",
     "Read by a screen reader as the name of an action, in its list of what a control can do: opens its menu."},
    {StringId::AccessActionRefresh, "access.action.refresh", "Refresh", "", "",
     "Read by a screen reader as the name of an action, in its list of what a control can do: loads a list's "
     "content again."},
    {StringId::AccessActionEdit, "access.action.edit", "Edit", "", "",
     "Read by a screen reader as the name of an action, in its list of what a control can do: starts editing a "
     "row or a cell."},
    {StringId::AccessActionOf, "access.action_of", "{name}: {action}", "", "name action",
     "Read by a screen reader for an action of what a control is in, as in \"Files: Menu\"; {name} is what it "
     "belongs to."},
    {StringId::AccessInvalid, "access.invalid", "invalid", "", "",
     "Read by a screen reader for a field whose value can't be accepted, when no reason is known."},
    {StringId::AccessDescriptionInvalid, "access.description_invalid", "{description}, invalid", "", "description",
     "Read by a screen reader for a field whose value can't be accepted; {description} is its description or "
     "the reason."},
    {StringId::AccessNameAndDescription, "access.name_and_description", "{name}, {description}", "", "name description",
     "Read by a screen reader for a text field: two texts after each other. On Android its name and its description, "
     "elsewhere its description and how long it may be."},
    {StringId::AccessTypeCell, "access.type.cell", "cell", "", "",
     "Windows, read by a screen reader: what kind of control it is, a cell of a table."},
    {StringId::AccessTypeSplitter, "access.type.splitter", "splitter", "", "",
     "Windows, read by a screen reader: what kind of control it is, the bar between two panes."},
    {StringId::AccessTypeStatus, "access.type.status", "status", "", "",
     "Windows, read by a screen reader: what kind of control it is, a line that says how things stand."},
    {StringId::AccessTypeAlert, "access.type.alert", "alert", "", "",
     "Windows, read by a screen reader: what kind of control it is, an urgent message."},
    {StringId::AccessTypeSwitch, "access.type.switch", "toggle switch", "", "",
     "Windows, read by a screen reader: what kind of control it is, an on/off switch."},
    {StringId::AccessRoleApplication, "access.role.application", "application", "", "",
     "Linux, read by a screen reader: what kind of control it is, the app itself."},
    {StringId::AccessRolePanel, "access.role.panel", "panel", "", "",
     "Linux, read by a screen reader: what kind of control it is, a group of controls."},
    {StringId::AccessRoleLabel, "access.role.label", "label", "", "",
     "Linux, read by a screen reader: what kind of control it is, a text."},
    {StringId::AccessRolePushButton, "access.role.push_button", "push button", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleToggleButton, "access.role.toggle_button", "toggle button", "", "",
     "Linux, read by a screen reader: what kind of control it is, a button or switch that stays on or off."},
    {StringId::AccessRoleCheckBox, "access.role.check_box", "check box", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleRadioButton, "access.role.radio_button", "radio button", "", "",
     "Linux, read by a screen reader: what kind of control it is, one of a group of choices."},
    {StringId::AccessRoleSlider, "access.role.slider", "slider", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleSpinButton, "access.role.spin_button", "spin button", "", "",
     "Linux, read by a screen reader: what kind of control it is, a number field with buttons for up and down."},
    {StringId::AccessRoleProgressBar, "access.role.progress_bar", "progress bar", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleEntry, "access.role.entry", "entry", "", "",
     "Linux, read by a screen reader: what kind of control it is, a text field of one line."},
    {StringId::AccessRolePasswordText, "access.role.password_text", "password text", "", "",
     "Linux, read by a screen reader: what kind of control it is, a text field for a password."},
    {StringId::AccessRoleText, "access.role.text", "text", "", "",
     "Linux, read by a screen reader: what kind of control it is, a text field of many lines."},
    {StringId::AccessRoleComboBox, "access.role.combo_box", "combo box", "", "",
     "Linux, read by a screen reader: what kind of control it is, a field that opens a list of choices."},
    {StringId::AccessRoleList, "access.role.list", "list", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleListItem, "access.role.list_item", "list item", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleTree, "access.role.tree", "tree", "", "",
     "Linux, read by a screen reader: what kind of control it is, a list whose items hold others."},
    {StringId::AccessRoleTreeItem, "access.role.tree_item", "tree item", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleTable, "access.role.table", "table", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleTableRow, "access.role.table_row", "table row", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleTableCell, "access.role.table_cell", "table cell", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleColumnHeader, "access.role.column_header", "column header", "", "",
     "Linux, read by a screen reader: what kind of control it is, the title of a table's column."},
    {StringId::AccessRolePageTabList, "access.role.page_tab_list", "page tab list", "", "",
     "Linux, read by a screen reader: what kind of control it is, the row of tabs."},
    {StringId::AccessRolePageTab, "access.role.page_tab", "page tab", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleMenu, "access.role.menu", "menu", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleMenuBar, "access.role.menu_bar", "menu bar", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleMenuItem, "access.role.menu_item", "menu item", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleToolBar, "access.role.tool_bar", "tool bar", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleSeparator, "access.role.separator", "separator", "", "",
     "Linux, read by a screen reader: what kind of control it is, a line between two groups."},
    {StringId::AccessRoleImage, "access.role.image", "image", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleDialog, "access.role.dialog", "dialog", "", "",
     "Linux, read by a screen reader: what kind of control it is, a window that asks something."},
    {StringId::AccessRoleAlert, "access.role.alert", "alert", "", "",
     "Linux, read by a screen reader: what kind of control it is, an urgent message."},
    {StringId::AccessRoleStatusBar, "access.role.status_bar", "status bar", "", "",
     "Linux, read by a screen reader: what kind of control it is."},
    {StringId::AccessRoleScrollPane, "access.role.scroll_pane", "scroll pane", "", "",
     "Linux, read by a screen reader: what kind of control it is, an area that scrolls."},
    {StringId::AccessRoleSplitPane, "access.role.split_pane", "split pane", "", "",
     "Linux, read by a screen reader: what kind of control it is, the bar between two panes."},
    {StringId::AccessRoleFrame, "access.role.frame", "frame", "", "",
     "Linux, read by a screen reader: what kind of control it is, a window."},
    {StringId::AccessRoleToolTip, "access.role.tool_tip", "tool tip", "", "",
     "Linux, read by a screen reader: what kind of control it is, the small text shown beside the pointer."},
    {StringId::AccessLinuxActionClick, "access.linux_action.click", "click", "", "",
     "Linux, read by a screen reader: the name of an action of a control, which presses it."},
    {StringId::AccessLinuxActionFocus, "access.linux_action.focus", "focus", "", "",
     "Linux, read by a screen reader: the name of an action of a control, which moves the keyboard focus to it."},
    {StringId::AccessLinuxActionIncrement, "access.linux_action.increment", "increment", "", "",
     "Linux, read by a screen reader: the name of an action of a control, which makes its value larger."},
    {StringId::AccessLinuxActionDecrement, "access.linux_action.decrement", "decrement", "", "",
     "Linux, read by a screen reader: the name of an action of a control, which makes its value smaller."},
    {StringId::AccessLinuxActionExpand, "access.linux_action.expand", "expand", "", "",
     "Linux, read by a screen reader: the name of an action of a control, which opens it to show what is inside."},
    {StringId::AccessLinuxActionCollapse, "access.linux_action.collapse", "collapse", "", "",
     "Linux, read by a screen reader: the name of an action of a control, which closes it to hide what is inside."},
    {StringId::AccessLinuxActionShowMenu, "access.linux_action.show_menu", "showmenu", "", "",
     "Linux, read by a screen reader: the name of an action of a control, which opens its menu."},
    {StringId::AccessLinuxActionScrollForward, "access.linux_action.scroll_forward", "scroll forward", "", "",
     "Linux, read by a screen reader: the name of an action of a control, which shows what comes after."},
    {StringId::AccessLinuxActionScrollBackward, "access.linux_action.scroll_backward", "scroll backward", "", "",
     "Linux, read by a screen reader: the name of an action of a control, which shows what comes before."},
    {StringId::AccessLinuxActionDismiss, "access.linux_action.dismiss", "dismiss", "", "",
     "Linux, read by a screen reader: the name of an action of a control, which closes it, as Escape does."},
    {StringId::AccessLinuxActionRefresh, "access.linux_action.refresh", "refresh", "", "",
     "Linux, read by a screen reader: the name of an action of a control, which loads a list's content again."},
    {StringId::AccessLinuxActionEdit, "access.linux_action.edit", "edit", "", "",
     "Linux, read by a screen reader: the name of an action of a control, which starts editing a row or a cell."},
    {StringId::CodeMenuGoToDefinition, "code_menu.go_to_definition", "Go to Definition", "", "",
     "Code editor's menu: jumps to where the name under the cursor is defined. '&' may stand before the letter "
     "that picks the item."},
    {StringId::CodeCompletionsName, "code.completions_name", "Completions", "", "",
     "Code editor: read by a screen reader for the list of words that can finish the one being typed."},
    {StringId::CodeHoverName, "code.hover_name", "Hover", "", "",
     "Code editor: read by a screen reader for the card about the code under the pointer: its type, its "
     "documentation and its errors."},
    {StringId::CodeSignatureName, "code.signature_name", "Signature", "", "",
     "Code editor: read by a screen reader for the hint that shows the parameters of the function being called."},
    {StringId::KeyLeftShift, "key.left_shift", "Left Shift", "", "",
     "Name of the left Shift key in a shortcut."},
    {StringId::KeyRightShift, "key.right_shift", "Right Shift", "", "",
     "Name of the right Shift key in a shortcut."},
    {StringId::KeyLeftCtrl, "key.left_ctrl", "Left Ctrl", "", "",
     "Name of the left Ctrl key in a shortcut."},
    {StringId::KeyRightCtrl, "key.right_ctrl", "Right Ctrl", "", "",
     "Name of the right Ctrl key in a shortcut."},
    {StringId::KeyLeftAlt, "key.left_alt", "Left Alt", "", "",
     "Name of the left Alt key in a shortcut."},
    {StringId::KeyRightAlt, "key.right_alt", "Right Alt", "", "",
     "Name of the right Alt key in a shortcut."},
    {StringId::KeyLeftSuper, "key.left_super", "Left Super", "", "",
     "Name of the left Windows, Super or Cmd key in a shortcut."},
    {StringId::KeyRightSuper, "key.right_super", "Right Super", "", "",
     "Name of the right Windows, Super or Cmd key in a shortcut."},
    {StringId::KeyCapsLock, "key.caps_lock", "Caps Lock", "", "",
     "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyKeypad, "key.keypad", "Keypad {key}", "", "key",
     "A key of the numeric keypad in a shortcut: {key} is a digit or one of . / * - +"},
    {StringId::KeyNumLock, "key.num_lock", "Num Lock", "", "",
     "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyNonUsBackslash, "key.non_us_backslash", "Key Beside Left Shift", "", "",
     "Name of the extra key beside the left Shift of European keyboards, in a shortcut."},
    {StringId::KeyPrintScreen, "key.print_screen", "Print Screen", "", "",
     "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyScrollLock, "key.scroll_lock", "Scroll Lock", "", "",
     "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyPause, "key.pause", "Pause", "", "",
     "Name of a key or modifier in a shortcut, as on the keyboard."},
    {StringId::KeyBindingCapturing, "key_binding.capturing", "Press a key or button\u2026", "", "",
     "A button that waits for a key, a mouse button or the wheel, on a page for changing controls."},
    {StringId::MousePrimary, "mouse.primary", "Left Click", "", "",
     "The mouse's main button, as a control of a game. May follow a modifier: \"Ctrl+Left Click\"."},
    {StringId::MouseMiddle, "mouse.middle", "Middle Click", "", "",
     "The button under the mouse's wheel, as a control of a game."},
    {StringId::MouseSecondary, "mouse.secondary", "Right Click", "", "",
     "The mouse's other button, as a control of a game."},
    {StringId::MouseBack, "mouse.back", "Mouse Back", "", "",
     "The mouse's side button that goes back, as a control of a game."},
    {StringId::MouseForward, "mouse.forward", "Mouse Forward", "", "",
     "The mouse's side button that goes forward, as a control of a game."},
    {StringId::WheelUp, "wheel.up", "Wheel Up", "", "",
     "The mouse's wheel turned away from the user, as a control of a game."},
    {StringId::WheelDown, "wheel.down", "Wheel Down", "", "",
     "The mouse's wheel turned towards the user, as a control of a game."},
    {StringId::WheelLeft, "wheel.left", "Wheel Left", "", "",
     "The mouse's wheel tilted to the left, as a control of a game."},
    {StringId::WheelRight, "wheel.right", "Wheel Right", "", "",
     "The mouse's wheel tilted to the right, as a control of a game."},
    {StringId::AccessRoleHeading, "access.role.heading", "heading", "", "",
     "Linux, read by a screen reader: what kind of text it is, the title of what follows."},
    {StringId::AccessRoleLink, "access.role.link", "link", "", "",
     "Linux and Android, read by a screen reader: what kind of control it is, a text that leads to another place."},
    {StringId::TimeErrorTooEarly, "time.error.too_early", "Before the earliest time {time}", "", "time",
     "Time field: why the time set is refused; {time} is the first one allowed."},
    {StringId::TimeErrorTooLate, "time.error.too_late", "After the latest time {time}", "", "time",
     "Time field: why the time set is refused; {time} is the last one allowed."},
    {StringId::TimeErrorOutside, "time.error.outside", "Not between {earliest} and {latest}", "", "earliest latest",
     "Time field: why the time set is refused; the allowed times go over midnight, from {earliest} in the evening to "
     "{latest} in the morning."},
    {StringId::TimeInvalid, "time.invalid", "{segment}. {reason}", "", "segment reason",
     "Time field: read by a screen reader while the time is refused; {segment} is the part being set, such as "
     "\"Hours\", and {reason} a sentence that says why."},
    {StringId::BindingNone, "binding.none", "Not set", "", "",
     "A button for a control that has no key or controller button, on a page for changing controls."},
    {StringId::AccessMaxLength, "access.max_length", "At most {count} characters", "At most {count} character", "count",
     "Read by a screen reader at the end of a text field's description: how long its text may be."},
}};

// Every row is there, in the order of the ids.
static_assert([] {
    for (std::size_t i = 0; i < kTable.size(); ++i)
        if (static_cast<std::size_t>(kTable[i].id) != i || kTable[i].key.empty()) return false;
    return true;
}(), "the table has a row for each StringId, in the same order");

// Such a text is shown as it stands (see Strings::store), so its English must have no doubled braces.
static_assert(std::ranges::all_of(kTable, [](const Row& r) {
    return !r.placeholders.empty() || (r.english.find_first_of("{}") == std::string_view::npos &&
                                       r.one.find_first_of("{}") == std::string_view::npos);
}), "the English of a text without placeholders holds no braces");

constexpr auto kIds = [] {
    std::array<StringId, kTable.size()> ids{};
    for (std::size_t i = 0; i < ids.size(); ++i) ids[i] = kTable[i].id;
    return ids;
}();

// An empty row for a value that is not an id.
const Row& row(StringId id) {
    static constexpr Row none{};
    const auto i = static_cast<std::size_t>(id);
    return i < kTable.size() ? kTable[i] : none;
}

// The English as strings, because get() returns a reference to one. Built at the first call.
const std::string& englishString(StringId id, PluralForm form) {
    struct Forms {
        std::string other, one;
    };
    static const std::vector<Forms> texts = [] {
        std::vector<Forms> out;
        out.reserve(kTable.size() + 1);
        for (const Row& r : kTable) out.push_back({std::string(r.english), std::string(r.one)});
        out.emplace_back();  // for a value that is not an id
        return out;
    }();
    const Forms& t = texts[std::min(static_cast<std::size_t>(id), kTable.size())];
    return form == PluralForm::One && !t.one.empty() ? t.one : t.other;
}

bool takes(const Row& r, std::string_view name) {
    std::string_view rest = r.placeholders;
    while (!rest.empty()) {
        const std::size_t end = std::min(rest.find(' '), rest.size());
        if (rest.substr(0, end) == name) return true;
        rest.remove_prefix(std::min(end + 1, rest.size()));
    }
    return false;
}

// What is wrong with a text for this row.
std::optional<std::string> check(const Row& r, std::string_view text) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c != '{' && c != '}') continue;
        if (i + 1 < text.size() && text[i + 1] == c) {
            ++i;
            continue;
        }
        const std::size_t end = c == '{' ? text.find_first_of("{}", i + 1) : std::string_view::npos;
        if (end == std::string_view::npos || text[end] == '{')
            return std::string("a '") + c + "' on its own in '" + std::string(r.key) + "' (write " + c + c +
                   " for a brace)";
        const std::string_view name = text.substr(i + 1, end - i - 1);
        if (!takes(r, name)) {
            std::string known;
            for (const char p : r.placeholders) known += p == ' ' ? std::string("}, {") : std::string(1, p);
            return "unknown placeholder '{" + detail::clip(name) + "}' in '" + std::string(r.key) + "' (" +
                   (known.empty() ? "it takes none" : "it takes {" + known + "}") + ")";
        }
        i = end;
    }
    return std::nullopt;
}

// Fills in a text that passed check(), and makes its doubled braces single. The arguments are not
// looked at again.
void fillInto(std::string& out, std::string_view text, std::initializer_list<StringArg> args,
              const StringArg* last = nullptr) {
    out.clear();
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c != '{' && c != '}') {
            out += c;
            continue;
        }
        if (i + 1 < text.size() && text[i + 1] == c) {
            out += c;
            ++i;
            continue;
        }
        const std::size_t end = std::min(text.find('}', i), text.size() - 1);
        const std::string_view name = text.substr(i + 1, end - i - 1);
        const StringArg* arg = std::ranges::find(args, name, &StringArg::name);
        if (arg == args.end()) arg = last && last->name == name ? last : nullptr;
        out += arg ? arg->text : text.substr(i, end - i + 1);
        i = end;
    }
}

std::string fill(std::string_view text, std::initializer_list<StringArg> args, const StringArg* last = nullptr) {
    std::string out;
    fillInto(out, text, args, last);
    return out;
}

}  // namespace

std::string detail::clip(std::string_view s) {
    constexpr std::size_t kMax = 64;
    if (s.size() <= kMax) return std::string(s);
    std::size_t n = kMax;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0u) == 0x80u) --n;  // not inside a character
    return std::string(s.substr(0, n)) + "...";
}

bool detail::isCounted(StringId id) { return !row(id).one.empty(); }

const std::string* Strings::findSet(StringId id, PluralForm form) const {
    const auto it = std::ranges::lower_bound(set_, std::pair(id, form), {}, &Entry::place);
    return it != set_.end() && it->place() == std::pair(id, form) ? &it->text : nullptr;
}

const std::string& Strings::get(StringId id) const { return get(id, PluralForm::Other); }

const std::string& Strings::get(StringId id, PluralForm form) const {
    if (const std::string* s = findSet(id, form)) return *s;
    if (const std::string* s = findSet(id, PluralForm::Other)) return *s;
    return englishString(id, form);
}

std::optional<std::string> Strings::set(StringId id, std::string text) {
    return store(id, PluralForm::Other, std::move(text));
}

std::optional<std::string> Strings::set(StringId id, PluralForm form, std::string text) {
    const Row& r = row(id);
    if (!r.key.empty() && r.one.empty()) return "'" + std::string(r.key) + "' has no plural forms";
    return store(id, form, std::move(text));
}

std::optional<std::string> Strings::store(StringId id, PluralForm form, std::string text) {
    const Row& r = row(id);
    if (r.key.empty()) return "not a string id";
    if (std::optional<std::string> error = check(r, text)) return error;
    // Without placeholders there is nothing to fill in later: get() can give the text to show.
    if (r.placeholders.empty()) text = fill(text, {});
    const auto it = std::ranges::lower_bound(set_, std::pair(id, form), {}, &Entry::place);
    if (it != set_.end() && it->place() == std::pair(id, form)) it->text = std::move(text);
    else set_.insert(it, Entry{id, form, std::move(text)});
    return std::nullopt;
}

std::string Strings::format(StringId id, std::initializer_list<StringArg> args) const {
    return row(id).placeholders.empty() ? get(id) : fill(get(id), args);
}

std::string Strings::plural(StringId id, std::uint64_t count, std::initializer_list<StringArg> args) const {
    const std::string digits = std::to_string(count);
    const StringArg own{"count", digits};
    const std::string& text = pluralText(id, count);
    return row(id).placeholders.empty() ? text : fill(text, args, &own);
}

const std::string& Strings::pluralText(StringId id, std::uint64_t count) const {
    if (const std::string* text = findSet(id, formFor(count))) return *text;
    if (const std::string* text = findSet(id, PluralForm::Other)) return *text;
    // English needs its own rule: French counts 0 as One, and "0 result" is wrong.
    return englishString(id, detail::pluralFormFor(detail::PluralGroup::One, count));
}

void detail::StringsInto::format(std::string& out, const Strings& s, StringId id,
                                 std::initializer_list<StringArg> args) {
    fillInto(out, s.get(id), args);
}

void detail::StringsInto::plural(std::string& out, const Strings& s, StringId id, std::uint64_t count,
                                 std::initializer_list<StringArg> args) {
    fillInto(out, s.pluralText(id, count), args);
}

PluralForm Strings::formFor(std::uint64_t count) const {
    if (rule_) return rule_(count);
    return detail::pluralFormFor(static_cast<detail::PluralGroup>(ruleGroup_), count);
}

LayoutDirection languageDirection(std::string_view language) {
    // Written from the right unless the tag names another script.
    static constexpr std::string_view kLanguages[] = {
        "ar", "arz", "azb", "ckb", "dv", "fa", "he", "iw", "ji", "ks", "lrc",
        "mzn", "nqo", "pnb", "prs", "ps", "sd", "syr", "ug", "ur", "yi"};
    static constexpr std::string_view kScripts[] = {"adlm", "arab", "aran", "hebr", "mand", "nkoo",
                                                    "rohg", "samr", "syrc", "thaa", "yezi"};
    // The next part in lower case; false at the tag's end. ".UTF-8" and "@..." end a tag.
    std::string_view rest = language.substr(0, language.find_first_of(".@"));
    std::string part;
    const auto next = [&] {
        if (rest.empty()) return false;
        const std::size_t n = std::min(rest.find_first_of("-_"), rest.size());
        part.clear();
        for (const char c : rest.substr(0, n)) part += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        rest.remove_prefix(std::min(n + 1, rest.size()));
        return true;
    };
    if (!next() || part.empty()) return LayoutDirection::LeftToRight;
    bool rightToLeft = std::ranges::find(kLanguages, part) != std::end(kLanguages);
    // The script has four letters and follows the language, or its extensions of three letters
    // ("zh-yue-Hant"). Anything later is no script: "nu-arab" asks for Arabic digits.
    const auto letters = [&](std::size_t n) { return part.size() == n && !(part[0] >= '0' && part[0] <= '9'); };
    bool more = next();
    while (more && letters(3)) more = next();
    if (more && letters(4)) rightToLeft = std::ranges::find(kScripts, part) != std::end(kScripts);
    return rightToLeft ? LayoutDirection::RightToLeft : LayoutDirection::LeftToRight;
}

void Strings::setLanguage(std::string_view tag) {
    language_ = tag;
    ruleGroup_ = static_cast<std::uint8_t>(detail::pluralGroupFor(tag));
    rule_ = nullptr;
}

void Strings::setPluralRule(std::function<PluralForm(std::uint64_t)> rule) { rule_ = std::move(rule); }

std::vector<StringId> Strings::missing() const {
    // The forms whole numbers use. Every CLDR rule shows all of its forms in these samples.
    std::vector<PluralForm> used;
    const auto sample = [&](std::uint64_t count) {
        const PluralForm form = formFor(count);
        if (std::ranges::find(used, form) == used.end()) used.push_back(form);
    };
    for (std::uint64_t n = 0; n <= 200; ++n) sample(n);
    for (const std::uint64_t n : {1000u, 100000u, 1000000u}) sample(n);

    std::vector<StringId> out;
    for (const StringId id : kIds) {
        if (findSet(id, PluralForm::Other)) continue;  // stands in for every form
        const bool complete = detail::isCounted(id) &&
                              std::ranges::all_of(used, [&](PluralForm form) { return findSet(id, form) != nullptr; });
        if (!complete) out.push_back(id);
    }
    return out;
}

std::span<const StringId> Strings::all() { return kIds; }

std::string_view Strings::key(StringId id) { return row(id).key; }

std::optional<StringId> Strings::find(std::string_view name) {
    const auto it = std::ranges::find(kTable, name, &Row::key);
    return it != kTable.end() ? std::optional(it->id) : std::nullopt;
}

std::string_view Strings::english(StringId id) { return row(id).english; }

std::string_view Strings::note(StringId id) { return row(id).note; }

}  // namespace wb
