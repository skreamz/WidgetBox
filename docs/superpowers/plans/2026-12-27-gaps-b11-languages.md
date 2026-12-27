# Gap batch 11: translated text and regional formats — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** close gap 17: an app can translate every built-in text, change language while it runs, and set its number and date formats.

**Architecture:** `Strings` is a value class over a table of ids, keys and English in `src/core/strings.cpp`. The Context holds a `std::shared_ptr<const Strings>` and a `Region`; a change marks every widget and is delivered in `Context::update()` beside `notifyThemeChanged()`, before layout. Widgets that read text at paint or query just read the table; widgets that store it re-read it in `Widget::stringsChanged()`. Bridges get the table with their snapshot.

**Tech Stack:** C++26, doctest, CMake/Ninja, WidgetBox core, sdl3, native and code modules, Java for Android.

**Spec:** `docs/superpowers/specs/2026-12-27-gaps-b11-languages-design.md` ("Batch 11"; 11b and 11c are not in this plan)

## Global Constraints

- **English and today's formats by default.** With nothing set, every shown and spoken text is byte for byte as before. Existing tests pass unchanged; a task names any it must edit.
- **Text the app set is never replaced**, even when it equals the English default. A widget remembers that the app set it; it does not compare texts.
- **Exact names from the spec:** `widgetbox/strings.hpp`, `StringId`, `Strings`, `set`, `get`, `key`, `missing`, `parseStrings`, `Context::setStrings`, `Context::strings`, `stringsChanged` (Context signal and Widget virtual), `Region`, `Context::setRegion`, `Shortcut::text(apple, strings)`, `wb::sdl3::preferredLanguages`.
- **Never translated:** shortcut parse names, `gamepadButtonName`, theme, dock and rich text files, property text formats (`property.cpp`), AT-SPI's unlocalised role and action names, exceptions, logs, TestDriver messages.
- **Keys are stable:** lower case, dots between parts, underscores between words (`edit.select_all`). Each task adds its own ids, all in the table in `strings.cpp` with a note for the translator.
- **Two uses, two ids:** the same English word in two places with different grammar (a title "Open", a button "Open") gets two ids.
- **New struct fields go at the end.** No new virtual overload of an existing virtual name.
- **Reading an unchanged string allocates nothing;** paint and accessibility paths that allocate nothing today still do.
- **No real system access.** No test reaches the session bus, the real accessibility bus, the real display or an audio device.
- **Android and devices:** implementers never run adb, an emulator or the Android job.
- **CI traps:**
  - no int-to-float conversion without a cast; no `std::map::at` with string_view; no range-for over a member of a temporary; `if constexpr` for constant conditions;
  - no `std::min`/`std::max` mixing `size_t` with `std::uint64_t`; in a class template, `x.template add<T>()` on a dependent object;
  - no parameter or local that has the name of a member of its class **or of an enclosing class** (MSVC C4458, clang -Wshadow);
  - no ';' in a doctest test name; non-ASCII text in tests as `\u` escapes; a test that presses Ctrl shortcuts calls `ctx.setAppleModifiers(false)`;
  - zero-allocation checks warm up first, then count.
- **Apple and Windows code is compiled only in CI:** keep those edits close to the lines beside them.
- **Documentation.** Each public addition gets a doc comment; `widgetbox_docs_check` stays clean. The release-notes list in `docs/superpowers/notes/2026-12-20-v1-gap-audit.md` gets every behaviour change.
- **Commands.** Build with `cmake --build build-gcc -j10` and check its output before testing. Test with `ctest --test-dir build-gcc -R '<pattern>' --output-on-failure`. Tests in `tests/core/` are globbed; new library sources go into the root `CMakeLists.txt` list in alphabetical place.
- **Examples** carry no helper for anything this batch adds.

## Review Focus

1. **A language change while something is half done**: a menu or dialog open, a find bar with typed text, an item editor or a DateField with an unfinished entry. Labels change; what the user typed, the selection and focus stay. Tests in Tasks 3 to 6.
2. **A longer translation than the English**: the text takes part in layout again and is not cut where the English fitted. Test in Task 2 (layout runs again) and Task 8 (marked texts are longer).
3. **A strings file that is broken, hostile or for a newer version**: unknown keys, missing quotes, bad UTF-8, wrong placeholders, a huge file. Each bad line is reported and stays English; the rest load. Test in Task 1.
4. **`setStrings` called from a handler, from `stringsChanged` itself, or with a widget removed by an earlier call**: no recursion, no use after free, delivered in the next update. Test in Task 2.
5. **A decimal comma where commas already mean something**: typed "1,5" and "1.5" both work, expressions still evaluate, and saved property values keep ".". Tests in Task 6.

---

### Task 1: Strings, plurals and files

**Files:**
- Create: `include/widgetbox/strings.hpp`, `src/core/strings.cpp`, `src/core/plural_rules.cpp`, `src/core/strings_file.cpp`, `tests/core/test_strings.cpp`, `tests/core/test_strings_file.cpp`
- Modify: root `CMakeLists.txt`, `include/widgetbox/widgetbox.hpp`, `docs/api.dox` (a "Languages" group)

**Interfaces (produces), in `namespace wb`:**

```cpp
enum class StringId : std::uint16_t { EditCut, EditCopy, EditPaste, EditSelectAll, /* later tasks add theirs */ };
enum class PluralForm : std::uint8_t { Zero, One, Two, Few, Many, Other };
struct StringArg { std::string_view name, text; };

class Strings {                                  // a value; starts as English
public:
    const std::string& get(StringId id) const;   // Other for a counted text
    const std::string& get(StringId id, PluralForm form) const;   // falls back to Other
    std::optional<std::string> set(StringId id, std::string text);                   // the error, or nullopt
    std::optional<std::string> set(StringId id, PluralForm form, std::string text);  // counted texts only
    std::string format(StringId id, std::initializer_list<StringArg> args) const;
    std::string plural(StringId id, std::uint64_t count, std::initializer_list<StringArg> args) const;
    void setLanguage(std::string_view tag);      // "pl", "pt-BR": picks the plural rule; unknown is English's
    const std::string& language() const;
    void setPluralRule(std::function<PluralForm(std::uint64_t)> rule);
    std::vector<StringId> missing() const;       // never set
    static std::span<const StringId> all();
    static std::string_view key(StringId id);
    static std::optional<StringId> find(std::string_view key);
    static std::string_view english(StringId id);
    static std::string_view note(StringId id);   // for the translator
};

struct StringsDiagnostic { std::string file; int line = 0; std::string message; std::string format() const; };
struct StringsParseResult { Strings strings; std::vector<StringsDiagnostic> diagnostics; };
StringsParseResult parseStrings(std::string_view text, std::string_view file = "<memory>");
std::string stringsTemplate();                   // every key, commented with its note and English
```

File grammar: UTF-8 lines `key = "text"`, `key.one = "text"` for a plural form, `language = "pl"`, `#` comments, blank lines; escapes `\"`, `\\`, `\n`, `\u{1F600}`. A byte order mark and CRLF are accepted. In a text, `{name}` is a placeholder and `{{`, `}}` are braces.

- [ ] **Step 1: Write the failing tests:**
  - `"every string has a unique key, English and valid placeholders"`: over `all()`; keys match `[a-z0-9_.]+`, no key ends in a plural form's name, `find(key(id)) == id`, note not empty.
  - `"set refuses an unknown placeholder"`: returns a message naming it; the old text stays. A placeholder left out or used twice is allowed. An empty text is allowed.
  - `"format fills placeholders once"`: an argument holding `{name}` is not expanded again; braces escape.
  - `"plural rules follow CLDR"`: for each rule group, CLDR's integer samples. At least: en 0 1 2 = Other One Other; fr 0 1 2 = One One Other; pl 1 2 5 12 22 = One Few Many Many Few; ru 1 2 5 11 21 = One Few Many Many One; ar 0 1 2 3 11 100 = Zero One Two Few Many Other; ja 1 = Other; "pt-BR" and "pt_BR" as "pt", "PL" as "pl".
  - `"strings file round trip"`: parsing `stringsTemplate()` as it is gives no diagnostics and `missing()` is `all()`; with its text lines uncommented, `missing()` is empty and every text equals the English.
  - `"strings file reports each bad line"`: unknown key, unknown placeholder, no closing quote, bad escape, invalid UTF-8, a plural form on a text that has none, a key given twice (the last wins): one diagnostic each with its line; good lines around them load.
  - `"hostile strings files are safe"`: empty, one 10 MB line, NUL bytes, every prefix of a valid file; no crash, linear time.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** The table is one `constexpr` array in enum order: key, English (or its plural forms), allowed placeholders, note. Only texts that were set are stored, so an English `Strings` allocates nothing; `english()` views the table. The CLDR integer rules are a switch over about 20 groups with a sorted language table; the file names the CLDR version it was taken from.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'string|plural' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `feat(core): Strings, the library's own texts by id, with plurals and files`.

### Task 2: The Context's strings and region, delivered

**Files:**
- Modify: `include/widgetbox/context.hpp` (beside `themeChanged`, :1623), `src/core/context.cpp` (`update` :706, `notifyThemeChanged` :794), `include/widgetbox/widget.hpp` (after `themeChanged`, :1223), `include/widgetbox/sdl3.hpp` and the sdl3 platform source
- Create: `include/widgetbox/region.hpp`, `tests/core/test_strings_changed.cpp`, a test in `tests/sdl3`

**Interfaces (produces):**
- `void Context::setStrings(Strings)`, `const Strings& Context::strings() const`, `std::shared_ptr<const Strings> Context::sharedStrings() const`
- `struct Region { std::string decimalSeparator = "."; std::string groupSeparator = ","; int firstWeekday = 0; std::string dateFormat = "YYYY-MM-DD"; }` (0 is Monday, as `Calendar::setFirstWeekday`); `void Context::setRegion(Region)`, `const Region& Context::region() const`
- `Signal<> Context::stringsChanged`, `virtual void Widget::stringsChanged()`: both for a change of the strings **or** the region, once per update
- `std::vector<std::string> wb::sdl3::preferredLanguages()`: tags such as "fr-CA", best first, empty when unknown

- [ ] **Step 1: Write the failing tests:**
  - `"a language change reaches every widget once"`: two `setStrings` and a `setRegion` before one update give one call on each widget in the root and the overlay, parents first, then the signal, before layout.
  - `"a language change lays out again"`: a widget whose `measure` reads a string is measured again and a redraw is requested; a prepared frame is discarded.
  - `"a change made while one is delivered waits"`: `setStrings` inside `Widget::stringsChanged()` and inside the signal is delivered in the next update, not recursively; a widget removed by an earlier call is not called; a call that throws leaves the rest for the next update (as `themeChanged` documents).
  - `"region values are checked"`: a separator that is empty, a digit, "-" or longer than one character, a weekday outside 0 to 6, or a date format `Date::parse` can't use, keeps the default for that field.
  - sdl3: `"preferred languages are tags"`: from a list of language and country pairs through an internal function (country optional, duplicates dropped); the real call returns without crashing under the dummy driver.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Follow `notifyThemeChanged` with its own due flag, walk list and pending flags; run it right after the theme step.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'language|region|theme|strings' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `feat(core): Context::setStrings and setRegion, heard by every widget`.

### Task 3: Editing, find bar and key names

**Files:**
- Modify: `src/core/touch_selection.cpp` (:51, `setItems` :221), `text_edit_popups.cpp` (:274), `text_find_bar.cpp`, `text_search.cpp` (:237-700), `include/widgetbox/text_search.hpp`, `shortcut.cpp`, `include/widgetbox/shortcut.hpp`, `prompt_glyphs.cpp` (:18-75, :148), `button_prompt.cpp` (:127), `binding_button.cpp/.hpp`, `toolbar.cpp` (:71, :193), `menu.cpp`, `rich_text.cpp` (:328)
- Test: `tests/core/test_strings_editing.cpp` (new), `test_shortcut.cpp`

**Interfaces (produces):**
- `std::string Shortcut::text(bool apple, const Strings& strings) const`
- `enum class SearchError : std::uint8_t { None, … one per distinct message … }`; `SearchError SearchPattern::errorCode() const`; `std::size_t SearchPattern::errorPosition() const`. `error()` stays English.

- [ ] **Step 1: Write the failing tests:**
  - `"the edit bar and the edit menu are translated"`: both, opened after and during a change; menu mnemonics come from the translated text.
  - `"the find bar is translated while open"`: labels, tooltips, placeholders and status change; the typed text, the matches, the focus and an app's own `findField()` placeholder stay. "1 result", "5 results", "20000+" and "2 of 5" go through plural or format; every search error has its own id.
  - `"shortcut names are translated for display only"`: `text(false, german)` gives "Strg+S"; `text(false)` is unchanged and `parse` of it still round-trips; Apple's symbols stay. Menus, tool button tooltips, ButtonPrompt and rich text show the translated one, also after a live change.
  - `"prompt names are translated"`: shown text and spoken name of every gamepad glyph kind; `Prompt::setLabel` still wins; `gamepadButtonName` is unchanged.
  - `"the app's capturing text stays"`: `setCapturingText` with the English default's own words survives a change; without it the text follows.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Find-bar tooltips take their shortcut from `Shortcut::text(apple, strings)` through a `{shortcut}` placeholder.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'translated|shortcut|find bar|edit bar|prompt|search|tool' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `feat(text): editing, search and key names can be translated`.

### Task 4: Dialogs and files

**Files:**
- Modify: `include/widgetbox/dialog.hpp` (:282-360), `src/core/dialog.cpp` (:770, :833), `file_dialog.cpp`, `file_system.cpp` (:187), `include/widgetbox/file_system.hpp`, `src/sdl3/file_system.cpp` (:55, :96, :145), `list_edit.hpp`, `item_editor.cpp` (:60, :223)
- Test: `tests/core/test_strings_dialogs.cpp` (new)

**Interfaces (produces):**
- `enum class FileError : std::uint8_t { None, NotFound, NoAccess, Other }` and `FileError DirectoryListing::code = FileError::None` (last field)
- `enum class PlaceKind : std::uint8_t { Custom, Home, Desktop, Documents, Downloads, Cache }` and `PlaceKind FilePlace::kind = PlaceKind::Custom` (last field)
- Defaults that follow the language: a `showMessage(Window&, std::string title, std::string text)` overload replaces the default button list; `InputOptions::okText`, `cancelText` and `confirm`'s `yesText`, `noText` default to empty, which shows the built-in text (an empty text was a blank button before: release note)

- [ ] **Step 1: Write the failing tests:**
  - `"dialog buttons follow the language"`: `showMessage`, `confirm`, `askText`, `askNumber`, `askChoice` with defaults, also changed while open; `{.okText = "OK"}` stays "OK".
  - `"number messages are whole sentences"`: from-to, at least, at most, not a number, each its own id with `{min}` and `{max}`; the message shown changes with the language.
  - `"the file dialog is translated while open"`: title, buttons, columns, places, "Name:", errors, the replace question (a file name holding `{name}` is shown as it is), sizes; the folder, the selection and a typed name stay; an app's title, column titles and custom places stay.
  - `"a new folder gets a translated name"`: with the number placed by the text; a translation holding a path separator falls back to the English.
  - `"file errors are translated by code"`: NotFound and NoAccess; a host's listing with a message and no code shows its message.
  - `"a refused edit is explained"`: the library's own refusal is translated, a model's own message is not.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** The refusal of an item model has no code to carry, so the view treats the exact constant `kNotEditable` as the library's own.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'dialog|file|translated|refused|edit' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `feat(dialog): dialogs, the file dialog and their messages can be translated`.

### Task 5: Property grid, docking, pickers and spoken names

**Files:**
- Modify: `property_grid.cpp`, `property_grid_internal.hpp` (:114), `property_edit.cpp`, `property_arrays.cpp`, `property_editors.cpp` (:498), `dock_frame.cpp` (:1259), `dock_space.cpp` and the `kEmptyText` user, `color_picker.cpp`, `splitter.cpp` (:512), `table_header.cpp` (:96), `range_widgets.cpp` (:373), `tab_bar.cpp`, `menu.cpp` (:809), `screen_stack.cpp`, `minimap.cpp`, `compass.cpp` (:53, :261), `touch_controls.cpp` (:702), `access_format.hpp` (:21)
- Test: `tests/core/test_strings_widgets.cpp` (new)

- [ ] **Step 1: Write the failing tests:**
  - `"the property grid is translated while open"`: search box, menus, "(none)", element counts by plural, "Show {count} more", errors; the filter text, open editor and expanded rows stay.
  - `"undo names keep the language they were made in"`: an edit, a change, another edit give one name in each; the label comes through `{property}`.
  - `"dock menus and the empty dock are translated"`; `DockStack::kEmptyText` stays as the English.
  - `"the colour picker is translated"`: visible letters, "Intensity", names, spoken values "S {s}%, V {v}%" and "{degrees} degrees", also after a model change.
  - `"default spoken names follow the language"`: a table over every fallback name in the inventory (Compass, Map, Menu, Movement stick, Screens, Tabs, Color picker, Properties, …); each app-set name stays. Compass letters follow until `setLabels`.
  - `"spoken states are translated"`: ascending, descending, busy, "Splitter handle {n}", "heading {degrees} degrees".
  - alloc: describing an unchanged tree in a translated language allocates no more than in English.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** A cached spoken description is described again after a change, so a running screen reader hears the new one.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'translated|language|property|dock|color|compass|alloc|access' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `feat(widgets): the property grid, docking, pickers and spoken names can be translated`.

### Task 6: Regional formats, dates and times

**Files:**
- Modify: `include/widgetbox/date_time.hpp` and `src/core/date_time.cpp`, `calendar.cpp`, `date_field.cpp`, `number_field.cpp` (:101), `number_detail.hpp` (:284), `color_picker.cpp` (:108), `dialog.cpp` (:772, :830, :851), `file_dialog.cpp` (:90), `range_widgets.cpp` (:352), `hud.cpp` (Counter), their headers
- Test: `tests/core/test_region.cpp` (new), `test_calendar.cpp`, `test_date_field.cpp`

**Interfaces (produces):**
- `std::array<std::string, 12> DateNames::monthsInDate{}` (last field; an empty one uses `months`)
- strings with placeholders for the calendar's title (`{month} {year}`), its spoken day (`{weekday} {day} {month} {year}`) and the three date errors (`{date}`)

- [ ] **Step 1: Write the failing tests:**
  - `"number fields show the region's decimal separator"`: 1.5 shows "1,5", live too; typed "1,5", "1.5" and "1,5*2" evaluate; stepping, scrubbing and an unfinished entry during a change keep their value and text; the value never changes from a region change.
  - `"saved numbers keep the point"`: property text of Float and Vec values, colours, theme and dock files are the same in every region.
  - `"numbers in dialogs and sizes follow the region"`: askNumber accepts its own shown text; its messages and file sizes show ",".
  - `"a counter follows the region until told otherwise"`: the decimal separator; its group separator only where the Counter already groups.
  - `"dates follow the region"`: first weekday in a Calendar and in a DateField's calendar not yet opened; date format in a DateField; each widget's own setter wins, before or after `setRegion`; an unfinished date entry stays.
  - `"date texts can be reordered"`: the title as "{year}. {month}", the spoken day with `monthsInDate`, AM/PM, Hours, Minutes, Seconds, and the date errors, which are rebuilt on a change.
  - `"setDateNames is picked up by setStrings"`: shown and spoken dates change in the next update.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** `formatDecimal` keeps writing "."; a second function replaces the separator for display. Compare a field's text with its shown text through one helper, not by formatting again with ".".
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'region|number|date|calendar|time|counter|property|picker' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `feat(core): numbers, dates and calendars follow the region`.

### Task 7: The screen reader bridges

**Files:**
- Modify: `src/native/access_snapshot.hpp/.cpp`, `access_map.hpp/.cpp` (:209, :244, :275), `access_map_desktop.cpp` (:55, :162, :253), `access_atspi.cpp` (:811, :927), `access_mac.mm` (:1076), `access_ios.mm`, `access_win32.cpp`, `android.cpp`, `WidgetBoxAccessibility.java` (:211)
- Test: `tests/native/test_access_map.cpp`, `test_access_map_desktop.cpp`, `test_access_snapshot.cpp`, `test_access_atspi.cpp`, `test_access_mac.mm`

**Interfaces:**
- Consumes: `Context::sharedStrings()`.
- Produces: `std::shared_ptr<const Strings> AccessSnapshot::strings`; the mapping functions that return English today take a `const Strings&`.

- [ ] **Step 1: Write the failing tests:** iOS custom actions and `"{name}: {action}"`, `"{description}, invalid"`; UIA's five localized types; AT-SPI `GetLocalizedRoleName`, the localized action name and the tree's locale from `Strings::language()`, with `GetRoleName` and `GetName` still English; macOS action names; Android's two action labels as passed to Java; a language change marks the tree so a running reader is told.
- [ ] **Step 2: Run to see them fail** (UIA and macOS tests are compiled by their own jobs).
- [ ] **Step 3: Implement.** Java reads the labels from the native side each time it builds a node, not from static finals. The snapshot holds the strings it was built with, so another thread never reads the Context's.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'access|snapshot|AT-SPI|atspi' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `feat(a11y): action and role names in the app's language on every platform`.

### Task 8: The code editor, and the proof that nothing was missed

**Files:**
- Modify: `src/code/code_cards.cpp` (:134, :573, :777), `src/code/code_completion.cpp` (:622)
- Create: `tests/core/test_marked_language.cpp`, `tests/code/test_marked_language_code.cpp`, `tests/tools/check_strings.cmake` with an allow list, wired into ctest

- [ ] **Step 1: Write the tests:**
  - `"marked language"`: `Strings` where every text is wrapped in U+27E6 and U+27E7 and made longer. One case per widget, dialog, menu and pop-up of the library: build it with app texts that carry their own mark, show it, open what opens, trigger each error, and collect every drawn text and every spoken name, description, value and action name. Any letters outside a mark fail, naming the widget and the text. Run twice: the language set before building, and changed while open.
  - `"every string is used"`: each id was read at least once during the marked run, or is on a short list with a reason (bridge names, platform-only texts).
  - `check_strings`: finds string literals with a letter and a space, or a capital then lower case, in `src/core`, `src/code`, `src/sdl3` and `src/native` outside throws, logs and `strings.cpp`; each must be in the allow list with a reason.
- [ ] **Step 2: Run.** Every failure here is a text an earlier task missed: add its id and fix it in this task.
- [ ] **Step 3: Run** the full `ctest --test-dir build-gcc -j10`. Expect PASS.
- [ ] **Step 4: Commit** `test(core): no built-in text escapes translation`.

### Task 9: Example, guide and notes

**Files:**
- Modify: `examples/editor_shell/main.cpp` (`viewMenu`, :608) and the examples' CMake for its data file, `README.md`, `docs/guides/accessibility.md`, `docs/guides/windows.md` where they name built-in texts, the gap audit note (gap 17 done, release notes, hardware checklist)
- Create: `examples/editor_shell/fr.strings`, `docs/guides/languages.md`, `docs/strings-template.strings`, `tests/core/test_languages_guide.cpp`

- [ ] **Step 1: Write the failing tests:** the guide's code as a test, as `test_testing_guide.cpp` does; the shipped template equals `stringsTemplate()`; `fr.strings` parses with no diagnostics and nothing missing; the example's own test switches to French and back through its menu with TestDriver and finds "Rechercher" in the find bar.
- [ ] **Step 2: Implement.** View > Language has English and Français. The example's own menus stay English, and the guide says how an app translates its own text with `stringsChanged`. The guide covers files, live changes, plurals, placeholders, region, date names, choosing from `preferredLanguages()`, and what stays English.
- [ ] **Step 3: Run** `ctest --test-dir build-gcc -R 'guide|editor_shell|string|docs' --output-on-failure`. Expect PASS.
- [ ] **Step 4: Commit** `docs(languages): a guide, a template and a French editor example`.

## After the last task (controller)

Final whole-branch review and its fix wave, then: gcc with the full suite, ASan+UBSan, the whole clang build, the gcc-15, gcc-16, Wine and docs jobs, an Apple-like clang + libc++ build and its tests, and the Android job. Look at editor_shell in French in a rendered picture. Then ask before merging or pushing.
