// The texts of the message and input dialogs, the file dialog, file errors and refused edits in
// another language, set before and while they show.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dialog_detail.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/file_dialog.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/item_selection.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::FileDialog;
using wb::FileDialogMode;
using wb::FileDialogOptions;
using wb::FileError;
using wb::PlaceKind;
using wb::StringId;
using wb::Strings;
using Names = std::vector<std::string>;

void put(Strings& s, StringId id, std::string text) { CHECK_FALSE(s.set(id, std::move(text))); }

Strings german() {
    Strings s;
    s.setLanguage("de");
    put(s, StringId::DialogOk, "Gut");
    put(s, StringId::DialogCancel, "Abbrechen");
    put(s, StringId::DialogNotANumber, "Eine Zahl eingeben");
    put(s, StringId::DialogNumberRange, "Eine Zahl bis {max}, ab {min}");
    put(s, StringId::DialogNumberAtLeast, "Mindestens {min}");
    put(s, StringId::DialogNumberAtMost, "H\u00f6chstens {max}");
    put(s, StringId::FileOpenTitle, "Datei \u00f6ffnen");
    put(s, StringId::FileOpen, "\u00d6ffnen");
    put(s, StringId::FileSaveTitle, "Datei speichern");
    put(s, StringId::FileSave, "Speichern");
    put(s, StringId::FileBack, "Zur\u00fcck");
    put(s, StringId::FileForward, "Vor");
    put(s, StringId::FileUp, "Hoch");
    put(s, StringId::FileRefresh, "Neu laden");
    put(s, StringId::FileNewFolder, "Ordner anlegen");
    put(s, StringId::FileNewFolderName, "Neuer Ordner");
    put(s, StringId::FileNewFolderNameNumbered, "Neuer ({number}) Ordner");
    put(s, StringId::FileShowHidden, "Versteckte");
    put(s, StringId::FileLocationName, "Ort");
    put(s, StringId::FilePlacesName, "Orte");
    put(s, StringId::FileListName, "Dateien");
    put(s, StringId::FileNameLabel, "Dateiname:");
    put(s, StringId::FileNameName, "Dateiname");
    put(s, StringId::FileTypeName, "Dateityp");
    put(s, StringId::FileColumnName, "Bezeichnung");
    put(s, StringId::FileColumnSize, "Gr\u00f6\u00dfe");
    put(s, StringId::FileColumnModified, "Ge\u00e4ndert");
    put(s, StringId::FilePlaceHome, "Pers\u00f6nlich");
    put(s, StringId::FilePlaceDocuments, "Dokumente");
    put(s, StringId::FileSizeBytes, "{size} Byte");
    put(s, StringId::FileSizeKilobytes, "{size} kB");
    put(s, StringId::FileErrorNoFolder, "Kein Ordner: {path}");
    put(s, StringId::FileErrorNoAccess, "Kein Zugriff: {path}");
    put(s, StringId::FileErrorCannotList, "Nicht lesbar: {path}");
    put(s, StringId::FileErrorNoFile, "Keine Datei: {name}");
    put(s, StringId::FileErrorCreateFolder, "Ordner nicht angelegt");
    put(s, StringId::FileReplaceTitle, "Datei ersetzen");
    put(s, StringId::FileReplaceQuestion, "{name} gibt es schon. Ersetzen?");
    put(s, StringId::FileReplaceAccept, "Ersetzen");
    put(s, StringId::ItemNotEditable, "Das geht hier nicht.");
    put(s, StringId::ItemEditorName, "Eintrag");
    return s;
}

// Every text of the library between two marks.
Strings marked() {
    Strings s;
    for (const StringId id : Strings::all()) put(s, id, "<" + std::string(Strings::english(id)) + ">");
    return s;
}

template <class T>
void collect(const wb::Widget& w, std::vector<T*>& out) {
    for (const auto& c : w.children()) {
        if (auto* t = dynamic_cast<T*>(c.get())) out.push_back(t);
        collect(*c, out);
    }
}
template <class T>
std::vector<T*> all(const wb::Widget& w) {
    std::vector<T*> out;
    collect(w, out);
    return out;
}

Names buttonTexts(const wb::Widget& w) {
    Names out;
    for (const wb::Button* b : all<wb::Button>(w)) out.push_back(b->text());
    return out;
}

wb::Button* button(const wb::Widget& w, std::string_view text) {
    for (wb::Button* b : all<wb::Button>(w))
        if (b->text() == text) return b;
    return nullptr;
}

bool hasLabel(const wb::Widget& w, std::string_view text) {
    return std::ranges::any_of(all<wb::Label>(w), [&](const wb::Label* l) { return l->text() == text; });
}

std::string errorShown(const wb::Widget& d) {
    for (const wb::Label* l : all<wb::Label>(d))
        if (l->tag() == "dialog-error" || l->tag() == "file-error") return l->text();
    return "no error label";
}

std::string nameOf(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info.name;
}

// Records what was shaped: the mono test font draws every glyph as the same quad.
struct SpyFont : wb::MonoTestFont {
    std::set<std::string>* shaped;
    explicit SpyFont(std::set<std::string>* log) : shaped(log) {}
    wb::GlyphRun shape(std::string_view t, std::string_view family, float size, float scale,
                       const wb::TextOptions& o) override {
        shaped->emplace(t);
        return MonoTestFont::shape(t, family, size, scale, o);
    }
};

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{1000, 700}});

    Fixture() {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);
        ctx.update(0);
    }
    void use(Strings s) {
        ctx.setStrings(std::move(s));
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void press(wb::Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, {}});
        ctx.update(0);
    }
    void click(wb::Button* b) {
        REQUIRE(b != nullptr);
        b->clicked.emit();
        ctx.update(0);
    }
};

// Answers a listing of `path` with an error.
class ErrorFileSystem : public wb::MemoryFileSystem {
public:
    std::string path, message;
    FileError code = FileError::NoError;
    void listDirectory(std::string_view p, std::function<void(wb::DirectoryListing)> done) override {
        if (p != path) {
            MemoryFileSystem::listDirectory(p, std::move(done));
            return;
        }
        wb::DirectoryListing l;
        l.error = message;
        l.code = code;
        done(std::move(l));
    }
};

std::shared_ptr<ErrorFileSystem> homeFiles() {
    auto fs = std::make_shared<ErrorFileSystem>();
    fs->addDirectory("/home/u/art")
        .addDirectory("/home/u/docs")
        .addFile("/home/u/a.txt", 12)
        .addFile("/home/u/b.png", 1536)
        .addFile("/home/u/{name}.txt", 5);
    fs->setPlaces({{"Home", "/home/u", PlaceKind::Home},
                   {"Documents", "/home/u/docs", PlaceKind::Documents},
                   {"Home", "/home/u/art"},  // the app's own word
                   {"/", "/"}});
    return fs;
}

struct FileFixture : Fixture {
    std::shared_ptr<ErrorFileSystem> fs = homeFiles();
    std::vector<wb::FileDialogResult> results;

    FileDialog& open(FileDialogOptions options = {}) {
        if (options.startDirectory.empty()) options.startDirectory = "/home/u";
        FileDialog* d = wb::openFileDialog(win, fs, std::move(options),
                                           [this](const wb::FileDialogResult& r) { results.push_back(r); });
        REQUIRE(d != nullptr);
        ctx.update(0);
        return *d;
    }
    // The dialog above `below`.
    wb::Dialog& above(const wb::Dialog& below) {
        wb::Dialog* found = nullptr;
        for (const auto& c : win.overlay().children())
            if (auto* d = dynamic_cast<wb::Dialog*>(c.get()); d && d != &below && d->isOpen()) found = d;
        REQUIRE(found != nullptr);
        return *found;
    }
};

Names columnTitles(const wb::TableView& t) {
    Names out;
    for (std::size_t i = 0; i < t.columnCount(); ++i) out.push_back(t.column(i).title);
    return out;
}

Names placeTexts(const FileDialog& d) {
    Names out;
    const wb::ListModel* m = const_cast<FileDialog&>(d).placesView().model();
    for (std::size_t i = 0; i < m->rowCount(); ++i) out.push_back(m->text(i, 0));
    return out;
}

// The Size cell of the entry `name`.
std::string sizeOf(FileDialog& d, std::string_view name) {
    const wb::ListModel* m = d.table().model();
    for (std::size_t i = 0; i < m->rowCount(); ++i)
        if (m->text(i, 0) == name) return m->text(i, 1);
    return "no such row";
}

struct RefusingModel : wb::StringListModel {
    using StringListModel::StringListModel;
    std::string message;
    std::optional<std::string> commitEdit(std::size_t, std::size_t, std::string) override { return message; }
};

}  // namespace

TEST_CASE("dialog buttons follow the language") {
    Fixture f;
    const auto check = [&](wb::Dialog& d, const Names& english, const Names& translated) {
        CHECK(buttonTexts(d) == english);
        f.use(german());
        CHECK(buttonTexts(d) == translated);
        f.use(Strings());
        CHECK(buttonTexts(d) == english);
        // In the language from the start, also before an update delivered it.
        d.reject();
        f.ctx.setStrings(german());
    };
    SUBCASE("showMessage") {
        int result = -1;
        check(wb::showMessage(f.win, "T", "text"), {"OK"}, {"Gut"});
        wb::Dialog& d = wb::showMessage(f.win, "T", "text");
        CHECK(buttonTexts(d) == Names{"Gut"});
        d.onFinished([&](int r) { result = r; });
        f.press(wb::Key::Enter);  // still the default button
        CHECK(result == wb::Dialog::Accepted);
    }
    SUBCASE("showMessage with the app's buttons") {
        wb::Dialog& d = wb::showMessage(f.win, "Open", "OK", {{"Cancel", 0}, {"OK", 1}});
        f.use(german());
        CHECK(buttonTexts(d) == Names{"Cancel", "OK"});
        CHECK(d.title() == "Open");
        CHECK(hasLabel(d, "OK"));
        CHECK(buttonTexts(wb::showMessage(f.win, "T", "text", {})) == Names{});
    }
    SUBCASE("confirm") {
        check(wb::confirm(f.win, "T", "?", {}), {"Cancel", "OK"}, {"Abbrechen", "Gut"});
        CHECK(buttonTexts(wb::confirm(f.win, "T", "?", {})) == Names{"Abbrechen", "Gut"});
        CHECK(buttonTexts(wb::confirm(f.win, "T", "?", {}, "OK")) == Names{"Abbrechen", "OK"});
        wb::Dialog& d = wb::confirm(f.win, "T", "?", {}, "OK", "Cancel");
        f.ctx.update(0);
        CHECK(buttonTexts(d) == Names{"Cancel", "OK"});
    }
    SUBCASE("askText") {
        check(wb::askText(f.win, "T", "L", "", {}), {"Cancel", "OK"}, {"Abbrechen", "Gut"});
        wb::Dialog& d = wb::askText(f.win, "T", "L", "", {}, {.okText = "OK"});
        f.ctx.update(0);
        CHECK(buttonTexts(d) == Names{"Abbrechen", "OK"});
        f.use(Strings());
        f.use(german());
        CHECK(buttonTexts(d) == Names{"Abbrechen", "OK"});
    }
    SUBCASE("askNumber") {
        check(wb::askNumber(f.win, "T", "L", 1, 0, 9, {}), {"Cancel", "OK"}, {"Abbrechen", "Gut"});
        CHECK(buttonTexts(wb::askNumber(f.win, "T", "L", 1, 0, 9, {}, {.cancelText = "Cancel"})) ==
              Names{"Cancel", "Gut"});
    }
    SUBCASE("askChoice") {
        check(wb::askChoice(f.win, "T", "L", {"a", "b"}, 0, {}), {"Cancel", "OK"}, {"Abbrechen", "Gut"});
        CHECK(buttonTexts(wb::askChoice(f.win, "T", "L", {"a"}, 0, {}, {.okText = "Pick"})) ==
              Names{"Abbrechen", "Pick"});
    }
    SUBCASE("a button the app rewords or removes") {
        wb::Dialog& d = wb::confirm(f.win, "T", "?", {});
        button(d, "OK")->setText("OK");
        button(d, "Cancel")->remove();
        f.ctx.update(0);
        f.use(german());
        CHECK(buttonTexts(d) == Names{"OK"});
    }
}

TEST_CASE("number messages are whole sentences") {
    Fixture f;
    constexpr double kNone = std::numeric_limits<double>::infinity();
    const auto check = [&](double lo, double hi, const std::string& typed, const std::string& english,
                           const std::string& translated) {
        f.use(Strings());
        wb::Dialog& d = wb::askNumber(f.win, "T", "L", 5, lo, hi, {});
        f.ctx.update(0);
        f.type(typed);
        const wb::NumberField& field = *all<wb::NumberField>(d).at(0);
        CHECK(errorShown(d) == english);
        CHECK(field.invalidReason() == english);
        f.use(german());
        CHECK(errorShown(d) == translated);
        CHECK(field.invalidReason() == translated);
        CHECK(field.text() == typed);
        CHECK_FALSE(button(d, "Gut")->enabled());
        d.reject();
        f.ctx.update(0);
    };
    check(1, 8.5, "20", "Enter a number from 1 to 8.5", "Eine Zahl bis 8.5, ab 1");
    check(1, kNone, "0", "Enter a number of at least 1", "Mindestens 1");
    check(-kNone, 8, "9", "Enter a number of at most 8", "H\u00f6chstens 8");
    check(1, 8, "4*", "Enter a number", "Eine Zahl eingeben");

    // The app's message stays, also when it is the English one.
    wb::Dialog& d = wb::askNumber(f.win, "T", "L", 5, 0, 9, {}, {.validate = [&](std::string_view) {
        return std::optional<std::string>("Enter a number");
    }});
    f.ctx.update(0);
    f.use(marked());
    CHECK(errorShown(d) == "Enter a number");
    d.reject();

    // So do words the app put in place of the library's.
    f.use(Strings());
    wb::Dialog& own = wb::askNumber(f.win, "T", "L", 5, 0, 9, {});
    f.ctx.update(0);
    f.type("20");
    wb::NumberField& field = *all<wb::NumberField>(own).at(0);
    field.setInvalidReason(field.invalidReason());
    f.use(german());
    CHECK(field.invalidReason() == "Enter a number from 0 to 9");
    CHECK(errorShown(own) == "Eine Zahl bis 9, ab 0");
    f.type("4*");  // what the user types is judged anew
    CHECK(field.invalidReason() == "Eine Zahl eingeben");
}

TEST_CASE("the app's own check of an answer is asked again in another language") {
    Fixture f;
    std::string refusal = "Not this";  // as the app's own table has it
    std::string bad = "7";
    int calls = 0, sounds = 0;
    const auto validate = [&](std::string_view text) {
        ++calls;
        return text == bad ? std::optional<std::string>(refusal) : std::nullopt;
    };
    const wb::ScopedConnection heard = f.ctx.feedback.connect([&](wb::UiFeedback, wb::Widget*) { ++sounds; });
    for (const bool number : {false, true}) {
        CAPTURE(number);
        refusal = "Not this";
        f.use(Strings());
        wb::Dialog& d = number ? wb::askNumber(f.win, "T", "L", 5, 0, 9, {}, {.validate = validate})
                               : wb::askText(f.win, "T", "L", "5", {}, {.validate = validate});
        f.ctx.update(0);
        wb::TextField& field = *all<wb::TextField>(d).at(0);
        const auto change = [&](std::string text) {
            refusal = std::move(text);
            calls = sounds = 0;
            f.use(german());
            CHECK(sounds == 0);
        };

        // A text that was fine is not judged again: no error comes up by itself.
        bad = "5";
        change("Dies nicht");
        CHECK(calls == 0);
        CHECK(errorShown(d).empty());
        CHECK(button(d, "Gut")->enabled());

        bad = "7";
        f.type("7");
        REQUIRE(errorShown(d) == "Dies nicht");
        button(d, "Abbrechen")->focus();
        change("Pas cela");
        CHECK(calls == 1);
        CHECK(errorShown(d) == "Pas cela");
        CHECK(field.invalidReason() == "Pas cela");
        CHECK(field.text() == "7");
        CHECK_FALSE(button(d, "Gut")->enabled());
        CHECK(button(d, "Abbrechen")->hasFocus());

        // A reason that the app gave the field in its place stays.
        field.setInvalidReason("mine");
        change("Non questo");
        CHECK(field.invalidReason() == "mine");
        CHECK(errorShown(d) == "Non questo");
        d.reject();
        f.ctx.update(0);
    }
}

TEST_CASE("a dialog worded before it is in a window is worded again after its first layout") {
    // Its content is made in the constructor, which has no Context. Nothing but outdated texts asks
    // for afterLayout() here, unlike in a FileDialog.
    struct Made : wb::Dialog {
        Made() {
            wb::detail::DialogTexts::title(*this, StringId::FileReplaceTitle);
            wb::detail::DialogTexts::button(*this, {}, StringId::DialogCancel, Rejected);
            wb::detail::DialogTexts::refresh(*this);
        }
    };
    Fixture f;
    f.use(german());
    Made& d = f.win.overlay().add<Made>();
    d.setVisible(true);  // not open(), which words it too
    CHECK(d.title() == "Replace File");
    CHECK(buttonTexts(d) == Names{"Cancel"});
    f.ctx.update(0);
    CHECK(d.title() == "Datei ersetzen");
    CHECK(buttonTexts(d) == Names{"Abbrechen"});
}

TEST_CASE("an open question keeps its focus and selection over a language change") {
    Fixture f;
    wb::Dialog& d = wb::askText(f.win, "T", "L", "abcdef", {});
    f.ctx.update(0);
    wb::TextField& field = *all<wb::TextField>(d).at(0);
    field.setSelection(1, 4);
    REQUIRE(field.selectedText() == "bcd");
    f.use(german());
    CHECK(buttonTexts(d) == Names{"Abbrechen", "Gut"});
    CHECK(field.hasFocus());
    CHECK(field.selectedText() == "bcd");
    CHECK(field.text() == "abcdef");
    // On a button too.
    button(d, "Abbrechen")->focus();
    f.use(Strings());
    CHECK(button(d, "Cancel")->hasFocus());
}

TEST_CASE("a dialog closed or removed while a language change is told") {
    // Runs `act` when it is told of the change.
    struct Listener : wb::Panel {
        std::function<void()> act;
        void stringsChanged() override {
            if (act) std::exchange(act, nullptr)();
        }
    };
    enum class When { Before, Inside, Signal };
    for (const When when : {When::Before, When::Inside, When::Signal})
        for (const bool remove : {false, true})
            for (const int kind : {0, 1, 2, 3}) {
                CAPTURE(static_cast<int>(when));
                CAPTURE(remove);
                CAPTURE(kind);
                FileFixture f;
                Listener& early = f.win.root().add<Listener>();
                const auto open = [&]() -> wb::Dialog& {
                    if (kind == 0) return wb::confirm(f.win, "T", "?", {});
                    if (kind == 1) {
                        wb::Dialog& d = wb::askNumber(f.win, "T", "L", 5, 0, 9, {});
                        f.ctx.update(0);
                        f.type("20");  // with a message
                        return d;
                    }
                    FileDialog& d = f.open({.mode = FileDialogMode::Save});
                    if (kind == 2) return d;
                    d.nameField().setText("a.txt");
                    d.acceptCurrent();  // the question above it
                    return d;
                };
                wb::Dialog& d = open();
                f.ctx.update(0);
                bool gone = false;
                int finished = 0;
                const wb::ScopedConnection watch = d.destroyed.connect([&] { gone = true; });
                d.onFinished([&](int) { ++finished; });
                const auto act = [&] {
                    if (remove) d.remove(wb::Transition::Immediate);
                    else d.reject();
                };
                wb::ScopedConnection signal;
                if (when == When::Before) early.act = act;
                else if (when == When::Inside) d.add<Listener>().act = act;
                else signal = f.ctx.stringsChanged.connect(act);
                f.ctx.setStrings(german());
                f.ctx.update(0);
                f.ctx.update(0);
                CHECK(gone);
                CHECK(finished == 1);
                signal.disconnect();
                f.use(Strings());  // nothing left behind is told
            }
}

TEST_CASE("the file dialog is translated while open") {
    FileFixture f;

    SUBCASE("every text, and what the user did stays") {
        FileDialog& d = f.open({.filters = {{"Open", {}}}});
        d.navigate("/home/u/docs");
        d.navigate("/home/u");
        f.ctx.update(0);
        CHECK(d.title() == "Open");
        CHECK(columnTitles(d.table()) == Names{"Name", "Size", "Modified"});
        CHECK(placeTexts(d) == Names{"Home", "Documents", "Home", "/"});
        CHECK(sizeOf(d, "a.txt") == "12 B");
        CHECK(sizeOf(d, "b.png") == "1.5 KB");
        d.table().setColumnWidth(1, 90);
        d.table().setSort(1, wb::SortOrder::Descending);
        d.table().body().setCurrent(3);
        wb::ItemSelection sel;
        sel.add(3, 3);
        d.table().setSelection(sel);
        d.nameField().setText("typed");
        d.pathField().setText("/half");
        f.ctx.update(0);
        const wb::ItemSelection places = d.placesView().selection();
        REQUIRE_FALSE(places.empty());
        const auto entries = d.entries();

        f.use(german());
        CHECK(d.title() == "Datei \u00f6ffnen");
        CHECK(nameOf(d) == "Datei \u00f6ffnen");
        for (const char* text : {"Zur\u00fcck", "Vor", "Hoch", "Neu laden", "\u00d6ffnen", "Abbrechen"}) {
            CAPTURE(text);
            CHECK(button(d, text) != nullptr);
        }
        CHECK(all<wb::Checkbox>(d).at(0)->text() == "Versteckte");
        CHECK(hasLabel(d, "Dateiname:"));
        CHECK(columnTitles(d.table()) == Names{"Bezeichnung", "Gr\u00f6\u00dfe", "Ge\u00e4ndert"});
        CHECK(placeTexts(d) == Names{"Pers\u00f6nlich", "Dokumente", "Home", "/"});
        CHECK(sizeOf(d, "a.txt") == "12 Byte");
        CHECK(sizeOf(d, "b.png") == "1.5 kB");
        CHECK(nameOf(d.pathField()) == "Ort");
        CHECK(nameOf(d.placesView()) == "Orte");
        CHECK(nameOf(d.table().body()) == "Dateien");
        CHECK(nameOf(d.nameField()) == "Dateiname");
        CHECK(nameOf(d.filterBox()) == "Dateityp");

        CHECK(d.directory() == "/home/u");
        CHECK(d.table().selection() == sel);
        CHECK(d.placesView().selection() == places);
        CHECK(d.nameField().text() == "typed");
        CHECK(d.pathField().text() == "/half");
        CHECK(d.filterBox().items() == Names{"Open"});
        CHECK(d.table().column(1).width == doctest::Approx(90));
        CHECK(d.table().sortOrder() == wb::SortOrder::Descending);
        REQUIRE(d.entries().size() == entries.size());
        for (std::size_t i = 0; i < entries.size(); ++i) CHECK(d.entries()[i].name == entries[i].name);
        CHECK(d.back());  // the history too

        f.use(Strings());
        CHECK(d.title() == "Open");
        CHECK(columnTitles(d.table()) == Names{"Name", "Size", "Modified"});
        CHECK(placeTexts(d) == Names{"Home", "Documents", "Home", "/"});
        CHECK(button(d, "Refresh") != nullptr);
    }
    SUBCASE("the rows in view show the new sizes") {
        std::set<std::string> shaped;
        f.ctx.setFontProvider(std::make_unique<SpyFont>(&shaped));
        f.open();
        f.ctx.paintWindow(f.win);
        CHECK(shaped.contains("12 B"));
        CHECK(shaped.contains("Size"));
        shaped.clear();
        f.use(marked());
        f.ctx.paintWindow(f.win);
        CHECK(shaped.contains("<12 B>"));
        CHECK(shaped.contains("<Size>"));
    }
    SUBCASE("every unit of a size") {
        const Names units{"KB", "MB", "GB", "TB", "PB", "EB"};
        std::uint64_t unit = 1024;
        for (const std::string& u : units) {
            f.fs->addFile("/home/u/" + u, unit + unit / 2);
            unit *= 1024;  // wraps to 0 after the last
        }
        FileDialog& d = f.open();
        for (const std::string& u : units) CHECK(sizeOf(d, u) == "1.5 " + u);
        f.use(marked());
        for (const std::string& u : units) CHECK(sizeOf(d, u) == "<1.5 " + u + ">");
        CHECK(sizeOf(d, "a.txt") == "<12 B>");
        CHECK(sizeOf(d, "art").empty());
    }
    SUBCASE("every kind of place") {
        f.fs->setPlaces({{"1", "/1", PlaceKind::Home},
                         {"2", "/2", PlaceKind::Desktop},
                         {"3", "/3", PlaceKind::Documents},
                         {"4", "/4", PlaceKind::Downloads},
                         {"5", "/5", PlaceKind::Cache},
                         {"6", "/6", PlaceKind::Custom},
                         {"", "/7", PlaceKind::Downloads}});
        FileDialog& d = f.open();
        CHECK(placeTexts(d) == Names{"1", "2", "3", "4", "5", "6", "Downloads"});
        f.use(marked());
        CHECK(placeTexts(d) ==
              Names{"<Home>", "<Desktop>", "<Documents>", "<Downloads>", "<Cache>", "6", "<Downloads>"});
    }
    SUBCASE("a dialog shown without open() is worded after its layout") {
        f.use(german());
        // Its content is made in the constructor, before it is in a window.
        FileDialog& d = f.win.overlay().add<FileDialog>(f.fs, FileDialogOptions{});
        d.setVisible(true);
        REQUIRE(d.title() == "Open");
        f.ctx.update(0);
        CHECK(d.title() == "Datei \u00f6ffnen");
        CHECK(button(d, "Abbrechen") != nullptr);
        CHECK(columnTitles(d.table()).front() == "Bezeichnung");
        CHECK(placeTexts(d).front() == "Pers\u00f6nlich");
    }
    SUBCASE("each mode has its words") {
        f.use(marked());
        FileDialog& save = f.open({.mode = FileDialogMode::Save});
        CHECK(save.title() == "<Save>");
        CHECK(button(save, "<Save>") != nullptr);
        CHECK(button(save, "<New Folder>") != nullptr);
        save.reject();
        FileDialog& folder = f.open({.mode = FileDialogMode::SelectFolder});
        CHECK(folder.title() == "<Select Folder>");
        CHECK(button(folder, "<Select Folder>") != nullptr);
        for (const wb::Button* b : all<wb::Button>(folder)) {
            CAPTURE(b->text());
            CHECK((b->text().empty() || b->text().front() == '<'));
        }
    }
    SUBCASE("a dialog made outside a window is translated when it opens") {
        f.ctx.setStrings(german());
        auto made = std::make_unique<FileDialog>(f.fs, FileDialogOptions{.startDirectory = "/home/u"});
        CHECK(made->title() == "Open");
        FileDialog& d = f.win.overlay().add<FileDialog>(f.fs, FileDialogOptions{.startDirectory = "/home/u"});
        d.open();
        CHECK(d.title() == "Datei \u00f6ffnen");
        CHECK(button(d, "Abbrechen") != nullptr);
        CHECK(sizeOf(d, "a.txt") == "12 Byte");
        CHECK(columnTitles(d.table()).front() == "Bezeichnung");
    }
    SUBCASE("the app's texts stay") {
        FileDialog& d = f.open({.title = "Open"});
        std::vector<wb::TableColumn> columns;
        for (std::size_t i = 0; i < d.table().columnCount(); ++i) columns.push_back(d.table().column(i));
        d.table().setColumns(std::move(columns));  // its titles are the app's from here
        button(d, "Refresh")->setText("Refresh");
        all<wb::Checkbox>(d).at(0)->setText("Show hidden");
        d.pathField().setAccessibleName("Location");
        button(d, "Forward")->remove();
        f.ctx.update(0);
        f.use(marked());
        CHECK(d.title() == "Open");
        CHECK(columnTitles(d.table()) == Names{"Name", "Size", "Modified"});
        CHECK(button(d, "Refresh") != nullptr);
        CHECK(all<wb::Checkbox>(d).at(0)->text() == "Show hidden");
        CHECK(nameOf(d.pathField()) == "Location");
        CHECK(button(d, "<Up>") != nullptr);
        CHECK(placeTexts(d).at(2) == "Home");
    }
    SUBCASE("a title set later, and an added column, stay") {
        FileDialog& d = f.open();
        static_cast<wb::Dialog&>(d).setTitle("Open");
        d.table().addColumn({.title = "Name", .modelColumn = 0, .id = "mine"});
        d.table().moveColumn(0, 2);
        f.use(marked());
        CHECK(d.title() == "Open");
        CHECK(columnTitles(d.table()) == Names{"<Size>", "<Modified>", "<Name>", "Name"});
    }
    SUBCASE("a label the app gave the dialog stays") {
        FileDialog& d = f.open();
        d.setLabel("Open");
        f.use(marked());
        CHECK(d.title() == "<Open>");
        CHECK(nameOf(d) == "Open");
    }
    SUBCASE("a file that is not there") {
        FileDialog& d = f.open();
        d.nameField().setText("{path} {name}");
        d.acceptCurrent();
        CHECK(d.errorText() == "No such file: {path} {name}");
        f.use(german());
        CHECK(d.errorText() == "Keine Datei: {path} {name}");
        CHECK(errorShown(d) == d.errorText());
    }
    SUBCASE("the question before replacing a file") {
        FileDialog& d = f.open({.mode = FileDialogMode::Save});
        d.nameField().setText("{name}.txt");
        d.acceptCurrent();
        f.ctx.update(0);
        wb::Dialog& q = f.above(d);
        CHECK(q.title() == "Replace File");
        CHECK(hasLabel(q, "\"{name}.txt\" already exists. Do you want to replace it?"));
        CHECK(buttonTexts(q) == Names{"Replace", "Cancel"});
        CHECK(button(q, "Cancel")->hasFocus());
        f.use(german());
        CHECK(q.title() == "Datei ersetzen");
        CHECK(hasLabel(q, "{name}.txt gibt es schon. Ersetzen?"));
        CHECK(buttonTexts(q) == Names{"Ersetzen", "Abbrechen"});
        f.click(button(q, "Ersetzen"));
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].paths == Names{"/home/u/{name}.txt"});
    }
}

namespace {

// The texts of the file dialog's bar as long as a language may have them.
Strings longBar() {
    Strings s;
    s.setLanguage("fr");
    put(s, StringId::FileBack, "Dossier pr\u00e9c\u00e9dent");
    put(s, StringId::FileForward, "Dossier suivant");
    put(s, StringId::FileUp, "Dossier parent");
    put(s, StringId::FileRefresh, "Actualiser");
    put(s, StringId::FileNewFolder, "Nouveau dossier");
    put(s, StringId::FileShowHidden, "Fichiers masqu\u00e9s");
    return s;
}

// The parts of the bar whose text is cut, by their text.
Names cutParts(FileDialog& d) {
    Names out;
    constexpr float inf = std::numeric_limits<float>::infinity();
    for (const auto& c : d.pathField().parent()->children()) {
        if (c.get() == &d.pathField() || !(c->measure({inf, inf}).w > c->bounds().w + 0.5f)) continue;
        if (const auto* b = dynamic_cast<const wb::Button*>(c.get())) out.push_back(b->text());
        else if (const auto* box = dynamic_cast<const wb::Checkbox*>(c.get())) out.push_back(box->text());
    }
    return out;
}

}  // namespace

TEST_CASE("the file dialog is as wide as its bar needs") {
    FileFixture f;
    f.win.resize({1400, 700});
    for (const FileDialogMode mode : {FileDialogMode::Open, FileDialogMode::OpenMultiple, FileDialogMode::Save,
                                      FileDialogMode::SelectFolder}) {
        CAPTURE(static_cast<int>(mode));
        f.use({});
        FileDialog& d = f.open({.mode = mode});
        const float width = d.cardRect().w;
        const bool folders = mode == FileDialogMode::Save || mode == FileDialogMode::SelectFolder;
        if (!folders) CHECK(width == doctest::Approx(720));
        const float path = d.pathField().bounds().w;
        CHECK(cutParts(d).empty());
        f.use(longBar());  // while it is open
        CHECK(d.cardRect().w > width + 1);
        CHECK(d.cardRect().h == doctest::Approx(480));
        CHECK(cutParts(d).empty());
        CHECK(d.pathField().bounds().w >= 139.5f);
        CHECK(d.cardRect().x + d.cardRect().w / 2 == doctest::Approx(700));
        REQUIRE(d.cardSize().has_value());
        CHECK(d.cardSize()->w == doctest::Approx(d.cardRect().w));
        f.use({});
        CHECK(d.cardRect().w == doctest::Approx(width));
        CHECK(d.pathField().bounds().w == doctest::Approx(path));
        d.reject();
        f.ctx.update(0);
    }
}

TEST_CASE("a file dialog that the app or the user sized keeps its size in another language") {
    FileFixture f;
    f.win.resize({1400, 700});
    FileDialog& d = f.open();

    SUBCASE("the app, also with the default size") {
        d.setCardSize(wb::Size{720, 480});
        f.use(longBar());
        CHECK(d.cardRect().w == doctest::Approx(720));
        CHECK_FALSE(cutParts(d).empty());
    }
    SUBCASE("the app, back to the content's size") {
        d.setCardSize(std::nullopt);
        f.use(longBar());
        CHECK_FALSE(d.cardSize().has_value());
    }
    const wb::Rect card = d.cardRect();
    const wb::Vec2 corner{card.x + card.w - 2, card.y + card.h - 2};
    const auto pointer = [&](wb::PointerAction a, wb::Vec2 at) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{.action = a, .pos = at, .button = 0});
        f.ctx.update(0);
    };
    SUBCASE("the user") {
        pointer(wb::PointerAction::Move, corner);
        pointer(wb::PointerAction::Down, corner);
        pointer(wb::PointerAction::Move, {corner.x - 30, corner.y});
        pointer(wb::PointerAction::Up, {corner.x - 30, corner.y});
        CHECK(d.cardRect().w == doctest::Approx(690));
        f.use(longBar());
        CHECK(d.cardRect().w == doctest::Approx(690));
    }
    SUBCASE("a resize given up with Escape sizes nothing") {
        pointer(wb::PointerAction::Move, corner);
        pointer(wb::PointerAction::Down, corner);
        pointer(wb::PointerAction::Move, {corner.x - 30, corner.y});
        f.press(wb::Key::Escape);
        pointer(wb::PointerAction::Up, {corner.x - 30, corner.y});
        REQUIRE(d.isOpen());
        CHECK(d.cardRect().w == doctest::Approx(720));
        f.use(longBar());
        CHECK(cutParts(d).empty());
    }
    SUBCASE("a card the user moved to the side grows inside the window") {
        const wb::Vec2 title{card.x + 100, card.y + 6};
        pointer(wb::PointerAction::Move, title);
        pointer(wb::PointerAction::Down, title);
        pointer(wb::PointerAction::Move, {title.x + 340, title.y});
        pointer(wb::PointerAction::Up, {title.x + 340, title.y});
        REQUIRE(d.cardRect().x + d.cardRect().w == doctest::Approx(1400));
        f.use(longBar());
        CHECK(d.cardRect().w > 721);
        CHECK(d.cardRect().x + d.cardRect().w <= 1400.5f);
    }
}

TEST_CASE("a cut text of the file dialog's bar has a tooltip") {
    FileFixture f;
    f.win.resize({500, 400});
    f.use(longBar());
    FileDialog& d = f.open({.mode = FileDialogMode::Save});
    CHECK(d.cardRect().w == doctest::Approx(450));
    const Names cut = cutParts(d);
    REQUIRE_FALSE(cut.empty());
    wb::Button* back = button(d, "Dossier pr\u00e9c\u00e9dent");
    wb::Button* refresh = button(d, "Actualiser");
    REQUIRE(back != nullptr);
    REQUIRE(refresh != nullptr);
    CHECK(back->tooltip() == "Dossier pr\u00e9c\u00e9dent");
    wb::Checkbox* hidden = all<wb::Checkbox>(d).at(0);
    CHECK(hidden->tooltip() == "Fichiers masqu\u00e9s");
    // A screen reader hears it once.
    for (const wb::Widget* w : {static_cast<const wb::Widget*>(back), static_cast<const wb::Widget*>(hidden)}) {
        wb::AccessInfo info;
        w->describeAccessibilityInto(info);
        CHECK_FALSE(info.name.empty());
        CHECK(info.description.empty());
    }

    // The app's own tooltip stays, and an uncut text has none.
    refresh->setTooltip("mine");
    f.win.resize({1400, 700});
    f.ctx.update(0);
    CHECK(cutParts(d).empty());
    CHECK(back->tooltip().empty());
    CHECK(hidden->tooltip().empty());
    CHECK(refresh->tooltip() == "mine");
    f.win.resize({500, 400});
    f.ctx.update(0);
    CHECK(back->tooltip() == "Dossier pr\u00e9c\u00e9dent");
    CHECK(refresh->tooltip() == "mine");
    f.use({});
    CHECK(back->tooltip() == (cutParts(d).empty() ? "" : "Back"));
}

TEST_CASE("a new folder gets a translated name") {
    FileFixture f;
    // Makes two folders; whether both names are there afterwards.
    const auto makes = [&](const std::string& first, const std::string& second) {
        FileDialog& d = f.open({.mode = FileDialogMode::Save});
        wb::Button* make = button(d, f.ctx.strings().get(StringId::FileNewFolder));
        f.click(make);
        f.click(make);
        CAPTURE(d.errorText());
        const auto there = [&](const std::string& name) {
            const auto info = f.fs->stat("/home/u/" + name);
            return info && info->kind == wb::FileKind::Directory;
        };
        CHECK(there(first));
        CHECK(there(second));
        CHECK(f.fs->stat("/home/u")->kind == wb::FileKind::Directory);
        CHECK_FALSE(f.fs->stat("/home/Neu").has_value());
    };
    const auto use = [&](std::string first, std::string numbered) {
        Strings s = german();
        put(s, StringId::FileNewFolderName, std::move(first));
        put(s, StringId::FileNewFolderNameNumbered, std::move(numbered));
        f.use(std::move(s));
    };
    SUBCASE("English") { makes("New Folder", "New Folder 2"); }
    SUBCASE("the text places the number") {
        f.use(german());
        makes("Neuer Ordner", "Neuer (2) Ordner");
    }
    SUBCASE("blanks around it go, as from a typed name") {
        use(" Neu ", " Neu {number} ");
        makes("Neu", "Neu 2");
    }
    SUBCASE("a separator") {
        use("Neu/Ordner", "Neu {number}");
        makes("New Folder", "New Folder 2");
    }
    SUBCASE("a separator in the numbered one") {
        use("Neu", "../Neu {number}");
        makes("New Folder", "New Folder 2");
    }
    SUBCASE("the parent") {
        use("..", "Neu {number}");
        makes("New Folder", "New Folder 2");
    }
    SUBCASE("empty") {
        use("  ", "Neu {number}");
        makes("New Folder", "New Folder 2");
    }
    SUBCASE("a control character") {
        use("Neu\n", "Neu {number}");
        makes("New Folder", "New Folder 2");
    }
    SUBCASE("no number") {
        use("Neu", "Neu mehr");
        makes("New Folder", "New Folder 2");
    }
    SUBCASE("refused") {
        struct Refuse : ErrorFileSystem {
            bool makeDirectory(std::string_view) override { return false; }
        };
        f.fs = std::make_shared<Refuse>();
        f.fs->addDirectory("/home/u");
        FileDialog& d = f.open({.mode = FileDialogMode::Save});
        f.click(button(d, "New Folder"));
        CHECK(d.errorText() == "Cannot create folder");
        f.use(german());
        CHECK(d.errorText() == "Ordner nicht angelegt");
    }
}

TEST_CASE("a new folder's name follows Windows rules there") {
    struct WindowsFiles : wb::FileSystem {
        Names made;
        wb::PathStyle pathStyle() const override { return wb::PathStyle::Windows; }
        std::optional<wb::FileInfo> stat(std::string_view) override { return std::nullopt; }
        void listDirectory(std::string_view, std::function<void(wb::DirectoryListing)> done) override {
            done({.ok = true});
        }
        bool makeDirectory(std::string_view path) override {
            made.emplace_back(path);
            return true;
        }
    };
    const auto madeFor = [](std::string name) {
        Fixture f;
        Strings s;
        put(s, StringId::FileNewFolderName, std::move(name));
        f.use(std::move(s));
        auto fs = std::make_shared<WindowsFiles>();
        FileDialog* d = wb::openFileDialog(f.win, fs, {.mode = FileDialogMode::Save, .startDirectory = "C:\\w"}, {});
        f.click(button(*d, "New Folder"));
        REQUIRE(fs->made.size() == 1);
        return fs->made.front();
    };
    CHECK(madeFor("Neu") == "C:\\w\\Neu");
    for (const char* bad : {"a\\b", "a/b", "C:x", "a:b", "CON", "nul.txt", "Neu?", "Neu*", "<Neu>", "a|b", "\"Neu\"",
                            "Neu."}) {
        CAPTURE(bad);
        CHECK(madeFor(bad) == "C:\\w\\New Folder");
    }
}

TEST_CASE("file errors are translated by code") {
    FileFixture f;
    f.fs->path = "/locked";
    const auto check = [&](FileError code, std::string message, const std::string& english,
                           const std::string& translated) {
        CAPTURE(english);
        f.use(Strings());
        f.fs->code = code;
        f.fs->message = std::move(message);
        FileDialog& d = f.open();
        d.navigate("/locked");
        CHECK(d.errorText() == english);
        CHECK(errorShown(d) == english);
        f.use(german());
        CHECK(d.errorText() == translated);
        CHECK(errorShown(d) == translated);
        CHECK(d.directory() == "/home/u");
        d.navigate("/home/u/docs");
        CHECK(d.errorText().empty());
        f.use(Strings());
        CHECK(d.errorText().empty());
        d.reject();
        f.ctx.update(0);
    };
    // In English the file system's own words, which say more.
    check(FileError::NotFound, "ENOENT /locked", "ENOENT /locked", "Kein Ordner: /locked");
    check(FileError::NoAccess, "Permission denied", "Permission denied", "Kein Zugriff: /locked");
    check(FileError::Other, "Disk on fire", "Disk on fire", "Nicht lesbar: /locked");
    // Without a message.
    check(FileError::NotFound, "", "No such folder: /locked", "Kein Ordner: /locked");
    check(FileError::NoAccess, "", "No access to the folder: /locked", "Kein Zugriff: /locked");
    check(FileError::NoError, "", "Cannot list /locked", "Nicht lesbar: /locked");
    // A host's own message, without a code.
    check(FileError::NoError, "Server {path} away", "Server {path} away", "Server {path} away");

    // The in-memory file system says its code.
    std::optional<wb::DirectoryListing> got;
    const auto keep = [&](wb::DirectoryListing l) { got = std::move(l); };
    f.fs->MemoryFileSystem::listDirectory("/nope", keep);
    CHECK(got->code == FileError::NotFound);
    CHECK(got->error == "No such folder: /nope");
    f.fs->MemoryFileSystem::listDirectory("/home", keep);
    CHECK(got->code == FileError::NoError);
    f.fs->setListError("/home", "Mine");
    f.fs->MemoryFileSystem::listDirectory("/home", keep);
    CHECK(got->code == FileError::NoError);
    CHECK(got->error == "Mine");
}

TEST_CASE("a refused edit is explained") {
    Fixture f;
    auto model = std::make_shared<RefusingModel>(Names{"one", ""});
    auto& list = f.win.root().add<wb::ListView>();
    list.setModel(model);
    list.setEditable(true);
    f.ctx.update(0);
    const auto field = [&]() -> wb::TextField* {
        for (wb::TextField* t : all<wb::TextField>(list))
            if (t->tag() == "item-editor") return t;
        return nullptr;
    };
    // What the tooltip over the editor says.
    const auto tip = [&]() -> std::string {
        if (f.win.tooltipAnchor() != field()) return "no tooltip";
        for (const auto& c : f.win.overlay().children())
            if (c->role() == wb::Role::Tooltip && c->visible()) return std::string(c->label());
        return "no tooltip";
    };
    const auto refuse = [&](std::string message) {
        model->message = std::move(message);
        REQUIRE(list.beginEdit(0));
        f.type("x");
        CHECK_FALSE(list.commitEditor());
        f.ctx.update(0);
    };
    const std::string english = "This item cannot be edited.";
    SUBCASE("the library's words") {
        SUBCASE("for an empty message") { refuse(""); }
        SUBCASE("for its own refusal") { refuse(*wb::StringListModel().commitEdit(0, 0, "")); }
        CHECK(field()->invalidReason() == english);
        CHECK(tip() == english);
        f.use(german());
        CHECK(field()->invalidReason() == "Das geht hier nicht.");
        CHECK(tip() == "Das geht hier nicht.");
        f.type("y");
        CHECK(field()->invalidReason().empty());
        f.use(Strings());
        CHECK(field()->invalidReason().empty());
        CHECK(tip() == "no tooltip");
    }
    SUBCASE("the language set before") {
        f.use(german());
        refuse("");
        CHECK(tip() == "Das geht hier nicht.");
    }
    SUBCASE("a model's own message") {
        refuse("Mine");
        f.use(german());
        CHECK(field()->invalidReason() == "Mine");
        CHECK(tip() == "Mine");
    }
    SUBCASE("a reason the app gives instead stays") {
        std::string given = "App";
        SUBCASE("in its own words") {}
        SUBCASE("in the library's") { given = english; }
        f.ctx.feedback.connect([&](wb::UiFeedback kind, wb::Widget* w) {
            if (kind == wb::UiFeedback::Error && w) w->setInvalidReason(given);
        });
        refuse("");
        CHECK(field()->invalidReason() == given);
        f.use(german());
        CHECK(field()->invalidReason() == given);
        CHECK(tip() == "Das geht hier nicht.");  // still the library's
    }
    SUBCASE("another tooltip over the editor stays") {
        refuse("");
        f.win.showTooltip(*field(), "App");
        f.use(german());
        CHECK(tip() == "App");
    }
    SUBCASE("the name of an editor without a text") {
        REQUIRE(list.beginEdit(1));
        CHECK(nameOf(*field()) == "Text");
        f.use(german());
        CHECK(nameOf(*field()) == "Eintrag");
        field()->setLabel("Text");
        CHECK(nameOf(*field()) == "Text");
    }
}
