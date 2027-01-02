# Languages

WidgetBox has texts of its own: "Cancel" in a dialog, "No results" in the find bar, "Previous month" for a screen reader. They are English until your app gives it others. This guide shows how to translate them, how to show numbers and dates as people write them where they live, and how your own texts can change at the same time.

The library has no translations of its own. You bring a file for each language you support. `widgetbox_editor_shell` (`examples/editor_shell`) is a working example: View > Language switches between English and French while the app runs, and its `assets/fr.strings` has every text.

## 1. A strings file

A strings file is UTF-8 text with one `key = "text"` on a line:

```
# French
language = "fr"

dialog.cancel = "Annuler"
file.replace.question = "«\u{A0}{name}\u{A0}» existe déjà. Voulez-vous le remplacer\u{202F}?"
find.results.one = "{count} résultat"
find.results.other = "{count} résultats"
```

**Start from the template.** `docs/strings-template.strings` in WidgetBox's sources has every key with its English text and a note that says where it is shown. `wb::stringsTemplate()` gives the same text for the version you build with. Copy it, translate it, and remove the `#` in front of each line that you translated.

- `language` says which language it is, as `"fr"` or `"pt-BR"`. It picks the plural rule.
- A `#` starts a comment.
- Keep a text short where its note asks for it. The file dialog gets wider for the words of its bar; in a small window they are cut, and a tooltip shows the whole of them.
- In some menu texts `&` stands before the letter that picks the item. Give each item of a menu another letter.

Four things are written with a backslash inside a text:

```text
\"        a quote
\\        a backslash
\n        a new line
\u{A0}    a character by its code, which helps with spaces that can't be seen
```

**Ship it with your app.** Put the file in the folder that you name with `ASSETS`:

```cmake
wb_add_app(my_app SOURCES main.cpp ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets)
```

`wb::sdl3::readFile("fr.strings")` then reads it on every platform.

## 2. Show it

```cpp
void showFrench(wb::Context& context, std::string_view file) {
    wb::StringsParseResult french = wb::parseStrings(file, "fr.strings");
    for (const wb::StringsDiagnostic& problem : french.diagnostics)
        std::fprintf(stderr, "%s\n", problem.format().c_str());
    context.setStrings(std::move(french.strings));
}
```

`file` is the text of the file. A line with a mistake is left out and reported, and the good lines still count. A text that is not there is shown in English.

You can call `setStrings` at any time. Menus, dialogs and find bars that are open change too, at the next update. To go back to English:

```cpp
context.setStrings({});
```

One text can be set in code. `set` returns what is wrong with a text, or nothing when it is good:

```cpp
wb::Strings strings = context.strings();
if (const std::optional<std::string> error = strings.set(wb::StringId::DialogOk, "D’accord"))
    std::fprintf(stderr, "%s\n", error->c_str());
context.setStrings(std::move(strings));
```

Call these on the UI thread. And check that your app has a font with the letters of the language (section 8).

## 3. Placeholders

`{name}` in a text is a placeholder: the library puts the file's name there. A translation can move it, use it twice or leave it out. Each text has its own placeholders, and one that it does not know is a mistake that `parseStrings` reports. For a brace, write `{{` or `}}`.

## 4. Plurals

A text with a number has a form for each kind of number. English has `one` and `other`, Polish has `one`, `few` and `many`:

```
language = "pl"
find.results.one = "{count} wynik"
find.results.few = "{count} wyniki"
find.results.many = "{count} wyników"
```

The forms are `zero`, `one`, `two`, `few`, `many` and `other`. They are names, not numbers: French uses `one` for 0 and 1. WidgetBox knows the rules of Unicode's CLDR for whole numbers and picks the form by the `language` of the file. A form that you leave out takes the text of `other`, or the English when there is no `other`. The key without a form (`find.results`) sets `other` too.

For a language that is not in CLDR, or a rule of your own, give a function. Do it after the file is read, because `language` sets the rule too:

```cpp
strings.setPluralRule([](std::uint64_t count) {
    return count == 0 ? wb::PluralForm::Zero : count == 1 ? wb::PluralForm::One : wb::PluralForm::Other;
});
```

The function must be safe to call from any thread, because a screen reader may ask on another one.

## 5. Numbers and dates

A French user writes 1,5 and starts the week on Monday. That is the region. It is apart from the texts, because English is read in many countries:

```cpp
wb::DateNames names;
names.months = {"janvier", "février", "mars", "avril", "mai", "juin",
                "juillet", "août", "septembre", "octobre", "novembre", "décembre"};
names.monthsShort = {"janv.", "févr.", "mars", "avr.", "mai", "juin",
                     "juil.", "août", "sept.", "oct.", "nov.", "déc."};
names.weekdays = {"lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi", "dimanche"};
names.weekdaysShort = {"lun.", "mar.", "mer.", "jeu.", "ven.", "sam.", "dim."};
wb::setDateNames(names);

context.setRegion({.decimalSeparator = ",",
                   .groupSeparator = "\u202f",  // a narrow space
                   .firstWeekday = 0,           // 0 is Monday, 6 is Sunday
                   .dateFormat = "DD/MM/YYYY"});
```

- Number fields, counters, file sizes, calendars and date fields follow the region, and so does what a slider tells a screen reader. What you set on a widget yourself, such as `DateField::setFormat`, wins.
- A user can still type `1.5` or `1,5`. Text copied from a field is what the field shows, so `1,5`. Saved files and the property grid's Copy and Copy Value keep the `.`.
- **The names of months and days are for the whole process,** not for one `Context`, and they are not in the strings file. Call `setDateNames` first, then `setRegion` and `setStrings`: widgets that already show take the names then.
- Some languages write a month in another form beside a day (Polish "maj", but "24 maja"). Those forms go in `DateNames::monthsInDate`.
- To go back to the defaults, call `wb::setDateNames({})`, `context.setRegion({})` and then `setStrings`. The names alone refresh nothing, and neither does a region that is the one already set; `setStrings` does.

There are no currencies, time zones or calendars other than the Gregorian one.

## 6. Which language?

Your app decides; the library never switches by itself. `wb::sdl3::preferredLanguages()` gives the user's languages, best first, as tags such as `"fr-CA"` or `"fr"`. Take the first one that you have:

```cpp
// "fr" or whatever else the app has a file for. English needs no file: it is there when the user
// prefers it, and when nothing fits.
std::string chooseLanguage(const std::vector<std::string>& preferred, const std::vector<std::string>& available) {
    const auto fits = [](const std::string& tag, const std::string& language) {
        return tag == language || tag.starts_with(language + "-");
    };
    for (const std::string& tag : preferred) {
        for (const std::string& language : available)
            if (fits(tag, language)) return language;
        if (fits(tag, "en")) return "en";
    }
    return "en";
}
```

Call it with `wb::sdl3::preferredLanguages()` once, when the app starts: asking can be slow. The list is empty when the system does not tell. Let the user choose another language in your settings, and remember the choice.

## 7. Your own texts

**A text that you set on a widget is never replaced.** A button that you called "Cancel" stays "Cancel", also when a French file is loaded. One text from elsewhere is: when your item model refuses an edit with exactly "This item cannot be edited.", which is the default, the user sees the translated text. So leave out what the library can say itself: `wb::confirm` without texts for its buttons shows the translated ones.

Your app's texts are yours to translate, with a table of your own or the system you already use. `stringsChanged` tells you when. In a widget, override it:

```cpp
class SaveBar : public wb::Row {
public:
    explicit SaveBar(wb::Context& ctx) : ctx_(ctx), save_(add<wb::Button>("")) { showTexts(); }

protected:
    void stringsChanged() override { showTexts(); }

private:
    // Here the app's table is one line; the language is the one of the library's texts.
    void showTexts() { save_.setText(ctx_.strings().language() == "fr" ? "Enregistrer" : "Save"); }

    wb::Context& ctx_;
    wb::Button& save_;
};
```

The constructor sets the text as well, because a widget made later is not told of an earlier change. If you derive from a built-in widget, call its `stringsChanged` first.

Outside a widget, use the signal. Commands and window titles are typical:

```cpp
wb::ScopedConnection connection = context.stringsChanged.connect([&] {
    openCommand.setLabel(context.strings().language() == "fr" ? "&Ouvrir..." : "&Open...");
});
```

Both also run after a change of region.

**Undo names** keep the language they were made in. The property grid calls an edit "Edit Color", and after a switch to French the menu still says so for that edit; new edits get French names. WidgetBox keeps only the finished name. The words "Undo" and "Redo" before the name are your commands' own labels, as they were when you called `bindUndoCommands`. Give the binding the new ones:

```cpp
binding.setLabels("&Annuler", "&Rétablir");
```

## 8. Scripts, fonts and emoji

### Fonts for more scripts

WidgetBox draws text in Inter, the font that comes with it (the code editor brings one more, for code). Inter has the Latin, Greek and Cyrillic letters. A character of any other script shows as a solid box that reads "NO GLYPH" until your app adds a font for it. Hebrew, Arabic, Thai, Hindi, Chinese, Japanese and Korean each need one, and so do emoji. [Noto](https://fonts.google.com/noto) has free fonts for nearly every script.

```cpp
if (wb::text::FontSystem* fonts = wb::text::installed(context)) {
    if (fonts->addFallbackFont(hebrew) < 0) std::fprintf(stderr, "the Hebrew font was refused\n");
    if (fonts->addFallbackFontFile(japanese) < 0) std::fprintf(stderr, "the Japanese font was refused\n");
}
```

`hebrew` is the bytes of a font file, and `japanese` is the path of one. `installed` gives the `FontSystem` that draws the Context's text. `wb::App` installs one itself, so there `wb::text::installed(app.context())` is all you need. Without `wb::App`, call `wb::text::install(context)` once first. A second `install` puts a new `FontSystem` in the place of the first, and the fonts you added are gone. `installed` is null when the Context's text comes from another font provider.

- **A fallback font serves every family.** When a font lacks a letter, the fallback fonts are asked in the order you added them. Chinese and Japanese share many characters and draw some of them differently, so add the font of the user's language first.
- **`addFallbackFont` copies the bytes** and keeps them. That is fine for a small font: Noto Sans Hebrew is 17 KB.
- **`addFallbackFontFile` maps the file** where the system can. Only the parts that are read take memory, and the system can take them back. Use it for Chinese, Japanese and Korean: Noto Sans JP is 4.5 MB for one weight, and Noto Sans CJK, which has all three, 16 MB. The file must not change while the app runs.
- **On Android a file in the package has no path.** Read it with `wb::sdl3::readFile` and give the bytes to `addFallbackFont`.
- You can cut a font down to the characters you need. That suits texts of your own, but not a field where people type.

The dashboard example (`examples/dashboard`) has a card with Hebrew, Arabic, Japanese and emoji. It brings small fonts for the three scripts. The emoji are the system's, and where it has none the card goes without.

### Direction

Hebrew and Arabic read from right to left, and the numbers and English names in them from left to right. WidgetBox puts all of it in the right order in labels, rich text, buttons, text fields and the editor.

Each paragraph finds its own direction from its first letter that has one. This is `wb::TextDirection::Auto`, and it is right for almost every text. Set the direction yourself for a text that is not a sentence, such as a file path or a code:

```cpp
pathLabel.setTextDirection(wb::TextDirection::LeftToRight);
```

`Label`, `TextField`, `TextEdit` and `ViewItem` have it. Number, date and password fields read from left to right already, and so does the code editor.

The direction orders the words of a line and puts an ellipsis at its end, which is on the left in Hebrew. It does not move the line: that starts where the layout starts, so at the left of its box, or at the right in a right-to-left layout (section 9). `setTextAlign(wb::Align::End)` on a `Label` or a `TextField` moves it to the other side.

**The cursor.** Left and Right go the way the arrow points. Home, End, Backspace and Delete go by the order of the text, so Backspace removes what was typed before the cursor, whichever side that is on. Where Hebrew meets English, one place in the text is two places on the screen. The cursor stands at the one beside the letter it came from, and typing goes on there. A selection over such a place shows as more than one box, though it is one piece of text.

### Sums, scores and phone numbers

In an Arabic or Hebrew sentence a number keeps its digits in order, but a sign such as `+` or `-` has no direction of its own. It follows the sentence, and the numbers around it trade places. After an Arabic word:

| You write | The reader sees |
|---|---|
| `+2` | `2+` |
| `3 - 1 = 2` | `2 = 1 - 3` |
| `555-0123` | `0123-555` |

`keepLeftToRight` keeps such a piece as you wrote it. It returns the text between two invisible marks:

```cpp
result.setText("النتيجة " + wb::keepLeftToRight("3 - 1 = 2"));
```

Each line of a longer text gets its own pair of marks. English text around the piece doesn't change, so you can use it in every language.

**When you don't need it:**

- A number alone, also one such as `1,234.50` or `12:30`.
- A label or a field with nothing but a sum or a phone number. Without a letter in it, a text reads from left to right.
- A text that stands alone but may begin with a Hebrew or Arabic letter, such as a file path. `setTextDirection(wb::TextDirection::LeftToRight)` is enough there (see "Direction" above), and leaves the text as it is.

**What it doesn't do:**

- **It is for text that is shown, not for the text of a field,** nor for text that you read back or compare later. The marks are characters: Backspace deletes them one by one, a max length counts them, and a copy has them.
- **A Hebrew or Arabic letter in the piece** still takes the numbers and signs after it along to its left, as in `א + 2 = 5`. `setTextDirection` doesn't change that either.
- **Arabic digits with a sign between them** (٣ - ١) still follow each other from the right, as Arabic writes them. Persian digits (۳ - ۱) keep your order.
- **A tab** still goes the way the sentence reads. For columns made with tabs, set the direction of the widget.

### Where lines break

Wrapped text breaks by Unicode's rules: after spaces, hyphens and slashes, and between Chinese, Japanese and Korean characters, but never before a full stop or a closing bracket. You need to do nothing for that.

**Korean** has spaces between words, but by these rules a line also breaks inside a word. To keep the words whole:

```cpp
context.setKeepKoreanWords(true);
```

A line then breaks only where a space or a sign allows it, so an ending also stays with the English name or the number before it. A word longer than the line is still cut. Chinese and Japanese don't change. It is one setting for the whole app, off by default, and every label, rich text and text editor follows it.

**Thai, Lao, Khmer and Burmese** are written without spaces between words, and finding the words takes a dictionary. WidgetBox has none: without one, their lines break between any two characters, though a vowel stays with its consonant. If your app has a dictionary, give it to the Context:

```cpp
context.setWordBreaker([&](std::string_view word, std::vector<std::uint32_t>& breaks) {
    for (std::uint32_t at : dictionary.boundaries(word)) breaks.push_back(at);
});
```

`word` is a run of such letters, at most 2048 bytes, and each entry of `breaks` is a byte in it where a line may start. For "สวัสดีชาวโลก" ("hello, world") that is 18, because the first word, "สวัสดี", is 18 bytes long.

Every label, rich text and text editor is laid out again when you set the function. It runs during layout, so it must be quick and must not change the UI. If it throws, the text is laid out as without it, and `update()` throws what it threw.

### Emoji

Emoji need a font too, and WidgetBox ships none, because they are large. Most systems have one. `addSystemEmoji` adds it and says whether it found one:

```cpp
void addEmoji(wb::text::FontSystem& fonts, std::span<const std::byte> shipped) {
    if (!wb::text::addSystemEmoji(fonts)) fonts.addFallbackFont(shipped);
}
```

**Look at the answer.** It is false when the system has no emoji font, does not let apps read it, or has it in a form that WidgetBox does not draw. The last may be so on iPhones. Then ship a font, or leave emoji out of your own texts. Call it once, when the app starts. The same text looks a little different from system to system, because each has its own pictures.

- **What is drawn:** fonts with `COLR` (version 0 and 1), `sbix` or `CBDT` tables, the last two with PNG pictures. Pictures in an `SVG ` table are not drawn. `COLR` needs HarfBuzz's raster library, which WidgetBox builds in unless you give it a HarfBuzz of your own ([README](../../README.md#text)).
- **Which characters:** those that are emoji by default, such as 😀, flags, and emoji with a skin tone or joined into one. A heart (U+2764) and some others are plain by default, and in colour with U+FE0F after them. U+FE0E asks for the plain form. Digits stay plain, except in a keycap such as 1️⃣.
- **How they look:** they keep their own colours, whatever the text's colour is, but fade with it. Bold and italic do not change them. An outline or a shadow follows their shape.
- **Memory:** letters and emoji are kept in pages, and `FontSystemOptions::maxPages` limits them. A page of emoji takes four times the memory of a page of letters. The first one is not counted and each further one counts as four. The limit rises by itself, up to four times what you set. An app that shows many large emoji at once should set a higher one, or every frame draws them anew.

## 9. Right-to-left layout

A window in Arabic or Hebrew starts at the right: the sidebar is on the right, a checkbox stands right of its text, and a submenu opens to the left. One call turns every window of the app round:

```cpp
void showLanguage(wb::Context& context, std::string_view file) {
    wb::StringsParseResult texts = wb::parseStrings(file);
    context.setLayoutDirection(wb::languageDirection(texts.strings.language()));
    context.setStrings(std::move(texts.strings));
}
```

`setStrings` alone never changes the layout: your app decides. `languageDirection` gives `RightToLeft` for Arabic, Hebrew, Persian, Urdu and the like, and `LeftToRight` for the rest. You can call `setLayoutDirection` at any time, with menus and dialogs open.

To try it, use the switch in the dashboard's Languages card, or View > Right-to-left Layout in the editor shell. Both keep their English texts.

### One part of a window

A widget can have a direction of its own, for itself and all that is in it. Its menus, popups and tooltips take it too:

```cpp
seekRow.setLayoutDirection(wb::LayoutDirection::LeftToRight);
```

`setLayoutDirection(std::nullopt)` makes it follow the window again.

**Media controls and time lines** usually run from left to right in Arabic and Hebrew apps too. WidgetBox can't tell a volume slider from a seek bar, so a player sets the direction on that row, as above. The dashboard does it for its traffic chart, where time runs to the right.

### What is mirrored

Everything that WidgetBox lays out, unless the list below names it. In a right-to-left layout:

- Rows, grids, splitters, docks, toolbars, tabs and tables have their first item at the right. The vertical scrollbar is at the left.
- Text starts at the right, English text too. The order of the words is a matter of the text alone (section 8).
- **Keys and buttons go the way they point.** Left goes to the item at the left, which is the next one. It raises a horizontal slider, opens a branch of a tree and opens a submenu. The shoulder buttons of a gamepad do the same for tabs. Home, End, Tab, Ctrl+Tab and the Page keys keep their meaning.
- **Sideways scrolling counts from the start.** `scrollOffset().x` is 0 when the first column shows, at the right.
- The arrows that WidgetBox draws are turned round.

### Start and End, Left and Right

| What you write | In a right-to-left layout |
|---|---|
| `Align::Start`, `Align::End`, and the same names in `MainAlign`, `RevealAlign`, `Placement` and `SlideFrom` | `Start` is the right side, `End` the left side |
| `left` and `right` in a margin, in padding and in a theme's `padding` | `left` is the side where the layout starts, so the right one |
| `DockSide::Left` and `DockSide::Right` | before and after: `Left` is the right side |
| `Placement::Left`, `SlideFrom::Left`, `Edge::Left`, `NavDirection::Left`, a swipe to the left | the left side of the screen |
| The anchor and the offset of a child of a `Canvas` | the same as before, or reflected in a canvas with `setMirrored(true)` |
| Positions, `bounds()`, pointer events, the safe area, `ToastPlacement::inset` | the screen's own, from its left |

So an indent needs no change. This one is at the right in a right-to-left layout:

```cpp
details.layout().margin = {24, 0, 0, 0};  // left, top, right, bottom
```

Some defaults follow the layout: toasts and pushed screens come from the end side, submenus open there, and a `ValueBar` fills from the start side unless you call `setFillFrom`.

### What is not mirrored

- **Code.** A `CodeEditor` starts at the left, with its line numbers there. You can set another direction on its `TextEdit`.
- **The order inside numbers, dates, times and the file dialog's paths.** They stand at the right, but read as before. For a path in a label or field of yours, set the text's direction (section 8). The digits of a `Counter` stay at the right end of its box in both layouts.
- **The colour area and the strips** of a `ColorPicker`.
- **What stands for a real place or a thumb:** `Compass`, `Minimap`, `Crosshair`, world anchors, `TransientLayer` and the touch controls.
- **Shadows and movements** that a theme or your code gives, such as `translate-x`.
- **Vertical** sliders, bars and splitters.
- **The places in a `Canvas`.** It often holds a game's HUD, where the corner of the minimap is your choice. What is inside its children is mirrored. For a canvas that should turn as well:

```cpp
canvas.setMirrored(true);
```

- **Pictures and icons.** Most look the same in both layouts. One that points, such as a "back" arrow, has to be turned:

```cpp
backCommand.setIcon(wb::Icon{.texture = arrow, .mirrored = true});
backPicture.setMirrored(true);
```

### Your own widgets

A widget that draws parts of its own is put in the right place, but WidgetBox can't know what its parts mean. It draws as before until you ask for the reflected places. `mirrored(rect)` reflects a rectangle inside the widget's `bounds()` in a right-to-left layout, and gives it back as it is otherwise.

Work each part's place out from the left, and reflect it once, in the one function that both painting and clicks ask:

```cpp
// Five dots in a row; a click on the third gives a rating of 3.
class Rating : public wb::Widget {
public:
    int rating() const { return rating_; }
    wb::Size measure(wb::Size) override { return {5 * kDot, kDot}; }

    bool handleEvent(const wb::Event& e) override {
        const auto* press = std::get_if<wb::PointerEvent>(&e);
        if (!press || press->action != wb::PointerAction::Down) return false;
        for (int i = 0; i < 5; ++i)
            if (dot(i).contains(press->pos)) rating_ = i + 1;
        invalidatePaint();
        return true;
    }

protected:
    void paintContent(wb::Painter& p) override {
        const auto& c = theme().tokens().palette;
        for (int i = 0; i < 5; ++i) p.fillCircle(dot(i).center(), 8, i < rating_ ? c.primary : c.border);
    }

private:
    static constexpr float kDot = 24;
    // The first dot is where the layout starts.
    wb::Rect dot(int i) const {
        const wb::Rect b = bounds();
        return mirrored({b.x + kDot * static_cast<float>(i), b.y, kDot, kDot});
    }

    int rating_ = 0;
};
```

- **Text turns by itself inside its box.** `drawText` with `Align::Start` starts at the right, so reflect the box and leave the alignment alone. `drawTextAt` with `Start` puts the text's right end at the point.
- **Padding:** take the box inside it with `mirrored(bounds().inset(style().padding))`.
- **Children** that your own `arrange(r)` places need `mirrored` as well. Call `Widget::arrange(r)` first: `mirrored` reflects inside `bounds()`, which are the old ones until then.
- **Arrow keys** that you handle yourself: ask `layoutDirection()`, and let Left mean "next" when it is `RightToLeft`.
- **A chart with a time axis** sets `LeftToRight` on itself, so its labels stay where they belong.

### Saved layouts

A saved dock layout and a table's saved columns say what comes first, not what is at the left. One file serves both directions: a layout saved in English opens mirrored in Hebrew. Floating windows keep their place on the screen.

### What has not been checked

Tests compare every widget with its left-to-right layout, but nobody who reads Arabic or Hebrew has judged the result yet. Have someone look at your app before you ship it, and please report what looks wrong.

## 10. When WidgetBox gets new texts

Keys keep their names from version to version, but a new version can have more of them. Your old file still works, and the new texts are in English. `missing()` names them, so a test of your app can check each file:

```cpp
wb::StringsParseResult french = wb::parseStrings(file, "fr.strings");
CHECK(french.diagnostics.empty());
for (const wb::StringId id : french.strings.missing())
    MESSAGE("not translated: ", std::string(wb::Strings::key(id)));
```

The template has the English and the note of each new key.

## 11. What stays English

| What | Why |
|---|---|
| Shortcuts as you write them (`"Ctrl+S"` for `Shortcut::parse`), `Shortcut::text(apple)` and `gamepadButtonName` | Code and settings files read them back. Menus and tooltips show the translated names of keys. |
| Theme files, saved dock layouts, copied property values | They must mean the same everywhere. |
| Exceptions, log lines, problems in a strings or theme file, `TestDriver`'s errors | They are for developers. |
| A language server's messages | They come from the server. |
| The role and action names that Linux screen readers compare | They are names for programs. The ones that are read aloud are translated. |

A file system of your own can report an error in its own words. They are shown as they are, unless you also give a `FileError` code, which has a translated text. The system's own dialogs ([Windows guide](windows.md), section 6) are in the system's language.

## 12. Not there yet

- **The direction of the user's system is not read.** Take it from the language you show (section 9).
- **Vertical writing**, as in Japanese or Mongolian books.
- **Lines of one label aligned each by its own language.** All of them start at the side where the layout starts.

See also: [accessibility guide](accessibility.md), [testing guide](testing.md) and [editing widgets guide](editing-widgets.md).
