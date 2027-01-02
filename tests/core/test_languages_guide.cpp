// The code of docs/guides/languages.md, so that what the guide shows compiles and works: the last case
// checks that every C++ block of the guide is here word for word. Also the files beside it, the
// template (docs/strings-template.strings) and the editor shell's French.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <doctest/doctest.h>

#include <widgetbox/test_driver.hpp>
#if WB_GUIDE_HAS_TEXT
#include <widgetbox/text.hpp>
#endif
#include <widgetbox/widgetbox.hpp>

namespace {

void showFrench(wb::Context& context, std::string_view file) {
    wb::StringsParseResult french = wb::parseStrings(file, "fr.strings");
    for (const wb::StringsDiagnostic& problem : french.diagnostics)
        std::fprintf(stderr, "%s\n", problem.format().c_str());
    context.setStrings(std::move(french.strings));
}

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

void showLanguage(wb::Context& context, std::string_view file) {
    wb::StringsParseResult texts = wb::parseStrings(file);
    context.setLayoutDirection(wb::languageDirection(texts.strings.language()));
    context.setStrings(std::move(texts.strings));
}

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

#if WB_GUIDE_HAS_TEXT
[[maybe_unused]]  // not called here: a test must not read this machine's fonts
void addEmoji(wb::text::FontSystem& fonts, std::span<const std::byte> shipped) {
    if (!wb::text::addSystemEmoji(fonts)) fonts.addFallbackFont(shipped);
}
#endif

const std::string kRoot = std::string(WB_EXAMPLES_DIR) + "/..";

// The file without the CRs that a checkout on Windows may add.
std::string readText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), path);
    std::string s{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(s, '\r');
    return s;
}

std::string indented(const std::string& text, std::size_t spaces) {
    std::string out;
    bool start = true;
    for (const char c : text) {
        if (start && c != '\n') out.append(spaces, ' ');
        out += c;
        start = c == '\n';
    }
    return out;
}

// The guide's blocks in the language `kind`, the word after the opening fence; "" for none.
std::vector<std::string> blocksOf(const std::string& guide, const std::string& kind) {
    std::vector<std::string> out;
    std::istringstream lines(guide);
    std::string line, block, opened;
    bool inside = false;
    while (std::getline(lines, line)) {
        if (!line.starts_with("```")) {
            if (inside) block += line + "\n";
        } else if (inside) {
            if (opened == kind) out.push_back(block);
            inside = false;
        } else {
            opened = line.substr(3);
            block.clear();
            inside = true;
        }
    }
    CHECK_FALSE(inside);
    return out;
}

// The text with each \u and four hex digits made the character it stands for: this file writes them
// so for every compiler, the guide writes the letters.
std::string unescaped(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 2, "\\u") != 0 || i + 6 > text.size() ||
            text.find_first_not_of("0123456789abcdefABCDEF", i + 2) < i + 6) {
            out += text[i];
            continue;
        }
        const unsigned code = static_cast<unsigned>(std::stoul(text.substr(i + 2, 4), nullptr, 16));
        const auto add = [&out](unsigned byte) { out += static_cast<char>(static_cast<unsigned char>(byte)); };
        if (code < 0x80) {
            add(code);
        } else if (code < 0x800) {
            add(0xC0 | (code >> 6));
            add(0x80 | (code & 0x3F));
        } else {
            add(0xE0 | (code >> 12));
            add(0x80 | ((code >> 6) & 0x3F));
            add(0x80 | (code & 0x3F));
        }
        i += 5;
    }
    return out;
}

// The names in braces that a text has, `{{` and `}}` aside, in any order.
std::vector<std::string> placeholders(const std::string& text) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '{') continue;
        if (i + 1 < text.size() && text[i + 1] == '{') {
            ++i;
            continue;
        }
        const std::size_t end = text.find('}', i);
        REQUIRE(end != std::string::npos);
        out.push_back(text.substr(i, end + 1 - i));
        i = end;
    }
    return out;
}

struct DateNamesGuard {
    wb::DateNames before = wb::dateNames();
    ~DateNamesGuard() { wb::setDateNames(before); }
};

struct Fixture {
    wb::Context context;
    wb::Window& window = context.createWindow({.size = {600, 400}});
    wb::Column& page = window.root().add<wb::Column>();
    wb::TestDriver ui{window};
};

}  // namespace

TEST_CASE("the languages guide's strings files load, and show while a dialog is open") {
    // The blocks of no language are the strings files.
    const std::vector<std::string> files = blocksOf(readText(kRoot + "/docs/guides/languages.md"), "");
    REQUIRE(files.size() == 2);
    for (const std::string& file : files) {
        const wb::StringsParseResult r = wb::parseStrings(file);
        for (const wb::StringsDiagnostic& d : r.diagnostics) FAIL_CHECK(d.format());
    }

    Fixture f;
    wb::Context& context = f.context;
    wb::confirm(f.window, "Title", "Question", [](bool) {});
    f.ui.wait(0);
    CHECK(f.ui.exists("Cancel"));
    showFrench(context, files[0]);
    f.ui.wait(0);
    CHECK(f.ui.exists("Annuler"));
    CHECK_FALSE(f.ui.exists("Cancel"));
    CHECK(context.strings().plural(wb::StringId::FindResults, 0, {}) == "0 r\u00e9sultat");
    CHECK(context.strings().plural(wb::StringId::FindResults, 2, {}) == "2 r\u00e9sultats");
    CHECK(context.strings().format(wb::StringId::FileReplaceQuestion, {{"name", "a.txt"}}) ==
          "\u00ab\u00a0a.txt\u00a0\u00bb existe d\u00e9j\u00e0. Voulez-vous le remplacer\u202f?");

    context.setStrings({});

    f.ui.wait(0);
    CHECK(f.ui.exists("Cancel"));

    showFrench(context, files[1]);
    CHECK(context.strings().plural(wb::StringId::FindResults, 1, {}) == "1 wynik");
    CHECK(context.strings().plural(wb::StringId::FindResults, 3, {}) == "3 wyniki");
    CHECK(context.strings().plural(wb::StringId::FindResults, 5, {}) == "5 wynik\u00f3w");
}

TEST_CASE("the languages guide sets one text") {
    wb::Context context;

    wb::Strings strings = context.strings();
    if (const std::optional<std::string> error = strings.set(wb::StringId::DialogOk, "D\u2019accord"))
        std::fprintf(stderr, "%s\n", error->c_str());
    context.setStrings(std::move(strings));

    CHECK(context.strings().get(wb::StringId::DialogOk) == "D\u2019accord");
}

TEST_CASE("the languages guide gives a plural rule") {
    wb::Strings strings;
    strings.set(wb::StringId::FindResults, wb::PluralForm::Zero, "nothing");
    strings.setPluralRule([](std::uint64_t count) {
        return count == 0 ? wb::PluralForm::Zero : count == 1 ? wb::PluralForm::One : wb::PluralForm::Other;
    });
    CHECK(strings.plural(wb::StringId::FindResults, 0, {}) == "nothing");
    CHECK(strings.plural(wb::StringId::FindResults, 1, {}) == "1 result");
}

TEST_CASE("the languages guide shows numbers and dates of a region") {
    const DateNamesGuard guard;
    Fixture f;
    wb::Context& context = f.context;
    auto& number = f.page.add<wb::NumberField>();
    number.setDecimals(1);
    number.setValue(1.5);
    auto& date = f.page.add<wb::DateField>();
    date.setDate(wb::Date{2026, 8, 24});
    f.ui.wait(0);
    CHECK(number.text() == "1.5");
    CHECK(date.textField().text() == "2026-08-24");

    wb::DateNames names;
    names.months = {"janvier", "f\u00e9vrier", "mars", "avril", "mai", "juin",
                    "juillet", "ao\u00fbt", "septembre", "octobre", "novembre", "d\u00e9cembre"};
    names.monthsShort = {"janv.", "f\u00e9vr.", "mars", "avr.", "mai", "juin",
                         "juil.", "ao\u00fbt", "sept.", "oct.", "nov.", "d\u00e9c."};
    names.weekdays = {"lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi", "dimanche"};
    names.weekdaysShort = {"lun.", "mar.", "mer.", "jeu.", "ven.", "sam.", "dim."};
    wb::setDateNames(names);

    context.setRegion({.decimalSeparator = ",",
                       .groupSeparator = "\u202f",  // a narrow space
                       .firstWeekday = 0,           // 0 is Monday, 6 is Sunday
                       .dateFormat = "DD/MM/YYYY"});

    f.ui.wait(0);
    CHECK(number.text() == "1,5");
    CHECK(date.textField().text() == "24/08/2026");
    CHECK(wb::Date{2026, 8, 24}.format("D MMMM YYYY") == "24 ao\u00fbt 2026");

    wb::setDateNames({});
    context.setRegion({});
    f.ui.wait(0);
    CHECK(number.text() == "1.5");
    CHECK(date.textField().text() == "2026-08-24");
    CHECK(wb::Date{2026, 8, 24}.format("D MMMM YYYY") == "24 August 2026");
}

TEST_CASE("the languages guide chooses a language") {
    CHECK(chooseLanguage({"fr-CA", "en"}, {"en", "fr"}) == "fr");
    CHECK(chooseLanguage({"de", "fr"}, {"en", "fr"}) == "fr");
    CHECK(chooseLanguage({"frr"}, {"en", "fr"}) == "en");  // North Frisian
    CHECK(chooseLanguage({}, {"en", "fr"}) == "en");
    // The app has no file for English, and needs none.
    CHECK(chooseLanguage({"en-US", "fr"}, {"fr"}) == "en");
    CHECK(chooseLanguage({"en", "fr"}, {"fr"}) == "en");
    CHECK(chooseLanguage({"fr-FR", "en-US"}, {"fr"}) == "fr");
    CHECK(chooseLanguage({"en-GB", "fr"}, {"fr", "en-GB"}) == "en-GB");
}

TEST_CASE("the languages guide changes the app's own texts") {
    Fixture f;
    wb::Context& context = f.context;
    wb::Command& openCommand = context.commands().add("open", "&Open...");
    wb::Command& undoCommand = context.commands().add("undo", "&Undo");
    wb::Command& redoCommand = context.commands().add("redo", "&Redo");
    f.page.add<SaveBar>(context);
    f.page.add<wb::Button>("Cancel");

    wb::ScopedConnection connection = context.stringsChanged.connect([&] {
        openCommand.setLabel(context.strings().language() == "fr" ? "&Ouvrir..." : "&Open...");
    });

    f.ui.wait(0);
    CHECK(f.ui.exists("Save"));
    showFrench(context, "language = \"fr\"\ndialog.cancel = \"Annuler\"\n");
    f.ui.wait(0);
    CHECK(f.ui.exists("Enregistrer"));
    CHECK(f.ui.exists("Cancel"));  // the app's own text
    CHECK(openCommand.label() == "&Ouvrir...");

    wb::UndoStack history;
    wb::UndoBinding binding = wb::bindUndoCommands(history, undoCommand, redoCommand);
    history.push("Edit Color", [] {}, [] {});
    CHECK(undoCommand.label() == "&Undo Edit Color");

    binding.setLabels("&Annuler", "&R\u00e9tablir");

    CHECK(undoCommand.label() == "&Annuler Edit Color");
    CHECK(undoCommand.enabled());
    history.undo();
    CHECK(redoCommand.label() == "&R\u00e9tablir Edit Color");
}

#if WB_GUIDE_HAS_TEXT
std::vector<std::byte> readBytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), path);
    const std::string s{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const std::span<const std::byte> bytes = std::as_bytes(std::span(s));
    return {bytes.begin(), bytes.end()};
}

// The characters of `text` that no font has.
std::size_t missing(wb::text::FontSystem& fonts, std::string_view text) {
    std::size_t n = 0;
    for (const wb::text::ShapedGlyph& g : fonts.shapeLine(text, {}, 14, 1)) n += g.glyph == 0 ? 1 : 0;
    return n;
}

TEST_CASE("the languages guide adds fonts, and mixed text is in reading order") {
    const std::string folder = std::string(WB_EXAMPLES_DIR) + "/dashboard/fonts/";
    const std::vector<std::byte> hebrew = readBytes(folder + "NotoSansHebrew-Regular.ttf");
    const std::filesystem::path japanese = folder + "NotoSansJP-subset.otf";
    Fixture f;
    wb::Context& context = f.context;
    wb::Label& pathLabel = f.page.add<wb::Label>("\u05D0/b/\u05D2.txt");

    // As wb::App's own: Inter alone, which has Latin, Cyrillic and Greek.
    wb::text::FontSystem& ours = wb::text::install(context);
    CHECK(missing(ours, "\u05E9\u05DC\u05D5\u05DD") == 4);
    CHECK(missing(ours, "\u3053\u3093") == 2);
    CHECK(missing(ours, "H\u00E9 \u0416 \u03A9") == 0);

    if (wb::text::FontSystem* fonts = wb::text::installed(context)) {
        if (fonts->addFallbackFont(hebrew) < 0) std::fprintf(stderr, "the Hebrew font was refused\n");
        if (fonts->addFallbackFontFile(japanese) < 0) std::fprintf(stderr, "the Japanese font was refused\n");
    }

    CHECK(missing(ours, "\u05E9\u05DC\u05D5\u05DD") == 0);
    CHECK(missing(ours, "\u3053\u3093") == 0);

    // "shalom 12": the word on the right, the number on its left and not turned round.
    const std::vector<wb::text::ShapedGlyph> line = ours.shapeLine("\u05E9\u05DC\u05D5\u05DD 12", {}, 14, 1);
    REQUIRE(line.size() == 7);
    CHECK(line[0].cluster == 9);
    CHECK(line[1].cluster == 10);
    CHECK(line[6].cluster == 0);

    // The label's bytes from left to right as it shows them.
    const auto shown = [&] {
        const wb::GlyphRun run = ours.shapeFor(pathLabel.text(), {}, 14, 1, {.direction = pathLabel.textDirection()});
        std::vector<std::pair<float, std::uint32_t>> at;
        for (std::size_t i = 0; i < run.dst.size(); ++i) at.emplace_back(run.dst[i].x, run.clusters[i]);
        std::sort(at.begin(), at.end());
        std::vector<std::uint32_t> bytes;
        for (const auto& [x, byte] : at) bytes.push_back(byte);
        return bytes;
    };
    CHECK(shown() == std::vector<std::uint32_t>{8, 9, 10, 7, 5, 4, 3, 2, 0});  // Auto: from the right

    pathLabel.setTextDirection(wb::TextDirection::LeftToRight);

    CHECK(shown() == std::vector<std::uint32_t>{0, 2, 3, 4, 5, 7, 8, 9, 10});
}

TEST_CASE("the languages guide's rules for emoji") {
    wb::Context context;
    wb::text::FontSystem& fonts = wb::text::install(context);
    // The made fonts of tests/fonts: both have the grin, the heart and a digit, the first in colour.
    for (const char* name : {"/emoji-sbix.ttf", "/emoji-plain.ttf"})
        REQUIRE(fonts.addFallbackFont(readBytes(WB_TEST_FONTS_DIR + std::string(name))) >= 0);
    const auto colored = [&](std::string_view text) {
        const wb::GlyphRun run = fonts.shapeFor(text, {}, 14, 1, {});
        return std::count(run.colorGlyphs.begin(), run.colorGlyphs.end(), 1);
    };
    CHECK(colored("\U0001F600") == 1);
    CHECK(colored("\u2764\uFE0F") == 1);
    CHECK(colored("\u2764") == 0);
    CHECK(colored("\U0001F600\uFE0E") == 0);
    CHECK(colored("1") == 0);
    CHECK(colored("a") == 0);
}
#endif

TEST_CASE("the languages guide keeps sums and phone numbers from left to right") {
    Fixture f;
    wb::Context& context = f.context;
    auto& result = f.page.add<wb::Label>("");
    const std::string word = "\u0627\u0644\u0646\u062A\u064A\u062C\u0629 ";
    // The ASCII characters of the label from left to right as it shows them, blanks at the ends aside.
    const auto shown = [&] {
        const std::string& text = result.text();
        const wb::GlyphRun run = context.fonts().shapeFor(text, {}, 14, 1, {.direction = result.textDirection()});
        std::vector<std::pair<float, char>> at;
        for (std::size_t i = 0; i < run.dst.size(); ++i)
            if (const char c = text[run.clusters[i]]; c > ' ' && c <= '~') at.emplace_back(run.dst[i].x, c);
        std::sort(at.begin(), at.end());
        std::string out;
        for (const auto& [x, c] : at) out += c;
        return out;
    };
    const auto shows = [&](const std::string& text) {
        result.setText(text);
        return shown();
    };

    result.setText("\u0627\u0644\u0646\u062A\u064A\u062C\u0629 " + wb::keepLeftToRight("3 - 1 = 2"));

    CHECK(shown() == "3-1=2");
    // The guide's table.
    CHECK(shows(word + "+2") == "2+");
    CHECK(shows(word + "3 - 1 = 2") == "2=1-3");
    CHECK(shows(word + "555-0123") == "0123-555");
    for (const char* piece : {"+2", "555-0123"}) CHECK(shows(word + wb::keepLeftToRight(piece)) == piece);
    // What needs no marks: a number alone, and a label without a letter.
    for (const char* number : {"1,234.50", "12:30"}) CHECK(shows(word + number) == number);
    for (const char* alone : {"+2", "3-1=2", "555-0123"}) CHECK(shows(alone) == alone);
    // Two lines have a pair of marks each, and English text shows as without them.
    CHECK(wb::keepLeftToRight("1 - 2\n3 - 4") == "\u2066" "1 - 2" "\u2069\n\u2066" "3 - 4" "\u2069");
    CHECK(shows("Score: " + wb::keepLeftToRight("2 - 1")) == "Score:2-1");
    // A Hebrew letter in the piece takes what follows along, whatever is done.
    CHECK(shows(wb::keepLeftToRight("\u05D0 + 2 = 5")) == "5=2+");
    result.setTextDirection(wb::TextDirection::LeftToRight);
    CHECK(shows("\u05D0 + 2 = 5") == "5=2+");
}

TEST_CASE("the languages guide keeps Korean words whole") {
    Fixture f;
    wb::Context& context = f.context;
    auto& label = f.page.add<wb::Label>("\uD55C\uAD6D\uC5B4 \uBB38\uC7A5 Seoul\uC740");  // three words
    label.setWrap(true);
    // As narrow as the longest piece that no line may break.
    const auto widest = [&] { return label.measure({0, 1000}).w; };
    const float letters = widest();

    context.setKeepKoreanWords(true);

    const float words = widest();
    label.setText("Seoul");
    const float name = widest();
    CHECK(letters == doctest::Approx(name));
    CHECK(words > name);  // the ending stays with the name
}

TEST_CASE("the languages guide breaks Thai lines at words") {
    // A dictionary that knows the first word of "hello, world", 18 bytes long.
    struct {
        std::vector<std::uint32_t> boundaries(std::string_view word) const {
            return word.size() > 18 ? std::vector<std::uint32_t>{18} : std::vector<std::uint32_t>{};
        }
    } dictionary;
    Fixture f;
    wb::Context& context = f.context;

    context.setWordBreaker([&](std::string_view word, std::vector<std::uint32_t>& breaks) {
        for (std::uint32_t at : dictionary.boundaries(word)) breaks.push_back(at);
    });

    const wb::TextOptions narrow{.maxWidth = 0, .wrap = true};
    const std::string thai = "\u0E2A\u0E27\u0E31\u0E2A\u0E14\u0E35\u0E0A\u0E32\u0E27\u0E42\u0E25\u0E01";
    // The guide writes the same words.
    CHECK(readText(kRoot + "/docs/guides/languages.md").find(thai) != std::string::npos);
    CHECK(context.fonts().shapeFor(thai, {}, 14, 1, narrow).lineCount == 2);
    context.setWordBreaker({});
    // Ten characters, of which two are vowels that stay with their consonants.
    CHECK(context.fonts().shapeFor(thai, {}, 14, 1, narrow).lineCount == 8);
}

TEST_CASE("the languages guide turns the layout with the language") {
    Fixture f;
    wb::Context& context = f.context;
    auto& row = f.page.add<wb::Row>();
    auto& first = row.add<wb::Button>("First");
    row.add<wb::Button>("Second");
    f.ui.wait(0);
    CHECK(first.bounds().x == 0);

    showLanguage(context, "language = \"he\"\n");
    f.ui.wait(0);
    CHECK(context.layoutDirection() == wb::LayoutDirection::RightToLeft);
    CHECK(first.bounds().x + first.bounds().w == 600);

    showLanguage(context, "language = \"fr\"\n");
    f.ui.wait(0);
    CHECK(first.bounds().x == 0);

    // The strings alone leave the layout.
    context.setStrings(wb::parseStrings("language = \"ar\"\n").strings);
    CHECK(context.layoutDirection() == wb::LayoutDirection::LeftToRight);
}

TEST_CASE("the languages guide keeps one part of a window from left to right") {
    Fixture f;
    f.context.setLayoutDirection(wb::LayoutDirection::RightToLeft);
    auto& seekRow = f.page.add<wb::Row>();
    auto& play = seekRow.add<wb::Button>("Play");
    auto& seek = seekRow.add<wb::Slider>(0.f, 1.f, 0.5f);
    f.ui.wait(0);
    CHECK(play.bounds().x + play.bounds().w == 600);
    seek.focus();
    f.ui.key(wb::Key::Left);
    CHECK(seek.value() > 0.5f);

    seekRow.setLayoutDirection(wb::LayoutDirection::LeftToRight);

    f.ui.wait(0);
    CHECK(play.bounds().x == 0);
    seek.setValue(0.5f);
    f.ui.key(wb::Key::Left);
    CHECK(seek.value() < 0.5f);

    seekRow.setLayoutDirection(std::nullopt);
    f.ui.wait(0);
    CHECK(play.bounds().x + play.bounds().w == 600);
}

TEST_CASE("the languages guide's margins, canvas and pictures from right to left") {
    Fixture f;
    f.context.setLayoutDirection(wb::LayoutDirection::RightToLeft);
    auto& details = f.page.add<wb::Label>("Details");
    auto& canvas = f.page.add<wb::Canvas>();
    canvas.layout().preferred.h = 100;
    auto& corner = canvas.add<wb::Label>("Map");
    const wb::TextureId arrow = static_cast<wb::TextureId>(7);
    wb::Command& backCommand = f.context.commands().add("back", "Back");
    auto& backPicture = f.page.add<wb::Image>(arrow, wb::Size{16, 16});

    details.layout().margin = {24, 0, 0, 0};  // left, top, right, bottom

    f.ui.wait(0);
    CHECK(details.bounds().x + details.bounds().w == 600 - 24);
    CHECK(corner.bounds().x == 0);

    canvas.setMirrored(true);

    f.ui.wait(0);
    CHECK(corner.bounds().x + corner.bounds().w == 600);

    backCommand.setIcon(wb::Icon{.texture = arrow, .mirrored = true});
    backPicture.setMirrored(true);

    REQUIRE(backCommand.icon());
    CHECK(backCommand.icon()->mirrored);
    CHECK(backPicture.mirrorsPicture());
}

TEST_CASE("the languages guide's own widget is clicked where it draws, in both layouts") {
    Fixture f;
    auto& row = f.page.add<wb::Row>();
    auto& rating = row.add<Rating>();
    // The middle of the lit dot, in the window.
    const auto lit = [&] {
        const std::uint32_t primary = f.context.theme().tokens().palette.primary.packABGR();
        float left = 1e9f, right = -1e9f;
        for (const wb::Vertex& v : f.context.paintWindow(f.window).vertices) {
            if (v.color != primary) continue;
            left = std::min(left, v.pos.x);
            right = std::max(right, v.pos.x);
        }
        return (left + right) / 2;
    };
    f.ui.wait(0);
    f.ui.click(wb::Vec2{12, 12});
    CHECK(rating.rating() == 1);
    CHECK(lit() == doctest::Approx(12));

    f.context.setLayoutDirection(wb::LayoutDirection::RightToLeft);
    f.ui.wait(0);
    CHECK(rating.bounds().x == 600 - 120);
    CHECK(lit() == doctest::Approx(600 - 12));
    f.ui.click(wb::Vec2{600 - 36, 12});
    CHECK(rating.rating() == 2);
    f.ui.click(wb::Vec2{600 - 120 + 12, 12});
    CHECK(rating.rating() == 5);
}

TEST_CASE("the editor shell's French has every text, and its placeholders") {
    const std::string file = readText(std::string(WB_EXAMPLES_DIR) + "/editor_shell/assets/fr.strings");

    wb::StringsParseResult french = wb::parseStrings(file, "fr.strings");
    CHECK(french.diagnostics.empty());
    for (const wb::StringId id : french.strings.missing())
        MESSAGE("not translated: ", std::string(wb::Strings::key(id)));

    CHECK(french.strings.missing().empty());
    CHECK(french.strings.language() == "fr");
    for (const wb::StringsDiagnostic& d : french.diagnostics) FAIL_CHECK(d.format());
    std::size_t last = 0;
    for (const wb::StringId id : wb::Strings::all()) {
        const std::string key(wb::Strings::key(id));
        INFO(key);
        // In the template's order, so that the two can be read side by side.
        std::size_t at = file.find("\n" + key + " = ");
        if (at == std::string::npos) at = file.find("\n" + key + ".one = ");
        REQUIRE(at != std::string::npos);
        CHECK(at > last);
        last = at;
        // Every form that the file has, each with the English one's placeholders.
        for (std::size_t line = at; line != std::string::npos; line = file.find("\n" + key + ".", line + 1)) {
            const std::string text = file.substr(line + 1, file.find('\n', line + 1) - line - 1);
            INFO(text);
            for (const std::string& name : placeholders(std::string(wb::Strings::english(id))))
                CHECK(text.find(name) != std::string::npos);
            CHECK(text.find('\'') == std::string::npos);  // French writes U+2019
        }
    }
}

TEST_CASE("the strings template in docs is the library's") {
    const std::string wanted = wb::stringsTemplate();
    const std::string shipped = kRoot + "/docs/strings-template.strings";
    if (std::filesystem::exists(shipped) && readText(shipped) == wanted) return;
    const std::string made = std::string(WB_TEST_TMP_DIR) + "/strings-template.strings";
    std::ofstream(made, std::ios::binary) << wanted;
    FAIL_CHECK("docs/strings-template.strings is not what stringsTemplate() gives now. This test wrote the new one; ",
               "to take it over, run this in the source folder:\ncmake -E copy \"", made,
               "\" docs/strings-template.strings");
}

TEST_CASE("the languages guide's code is the code compiled here") {
    const std::string code = unescaped(readText(kRoot + "/tests/core/test_languages_guide.cpp"));
    const std::vector<std::string> blocks = blocksOf(readText(kRoot + "/docs/guides/languages.md"), "cpp");
    for (const std::string& written : blocks) {
        const std::string block = unescaped(written);
        INFO(block);
        CHECK((code.find("\n" + block) != std::string::npos ||
               code.find("\n" + indented(block, 4)) != std::string::npos));
    }
    CHECK(blocks.size() == 22);
}
