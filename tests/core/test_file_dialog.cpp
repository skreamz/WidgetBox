// FileDialog and openFileDialog: WidgetBox-drawn open, save and folder dialogs over a FileSystem.
#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/file_dialog.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::FileDialog;
using wb::FileDialogMode;
using wb::FileDialogOptions;
using wb::FileDialogResult;
using wb::Key;
using wb::PointerAction;
using wb::PointerType;
using Names = std::vector<std::string>;

constexpr wb::Modifiers kShift{.shift = true};
constexpr wb::Modifiers kAlt{.alt = true};

// A MemoryFileSystem that records makeDirectory and stat calls and can refuse folders or take
// the request with a system picker.
class TestFileSystem : public wb::MemoryFileSystem {
public:
    std::vector<std::string> made, stats;
    bool refuseMake = false;
    bool throwOnList = false;
    bool systemPicker = false;
    int pickerCalls = 0;

    bool makeDirectory(std::string_view path) override {
        made.emplace_back(path);
        if (refuseMake) return false;
        return MemoryFileSystem::makeDirectory(path);
    }
    void listDirectory(std::string_view path, std::function<void(wb::DirectoryListing)> done) override {
        if (throwOnList) throw std::runtime_error("listing failed");
        MemoryFileSystem::listDirectory(path, std::move(done));
    }
    std::optional<wb::FileInfo> stat(std::string_view path) override {
        stats.emplace_back(path);
        return MemoryFileSystem::stat(path);
    }
    bool showSystemPicker(const FileDialogOptions&, std::function<void(const FileDialogResult&)>) override {
        ++pickerCalls;
        return systemPicker;
    }
};

std::shared_ptr<TestFileSystem> homeFileSystem() {
    auto fs = std::make_shared<TestFileSystem>();
    fs->addDirectory("/home/u/art")
        .addDirectory("/home/u/code")
        .addFile("/home/u/notes.txt", 12)
        .addFile("/home/u/Shot10.PNG", 2048)
        .addFile("/home/u/shot2.png", 512)
        .addFile("/home/u/.hidden", 1);
    return fs;
}

Names names(const std::vector<wb::FileInfo>& entries) {
    Names out;
    for (const auto& e : entries) out.push_back(e.name);
    return out;
}

void collectDialogs(const wb::Widget& w, std::vector<wb::Dialog*>& out) {
    for (auto& c : w.children())
        if (auto* d = dynamic_cast<wb::Dialog*>(c.get())) out.push_back(d);
}

std::vector<wb::Dialog*> dialogsOf(wb::Window& win) {
    std::vector<wb::Dialog*> out;
    collectDialogs(win.overlay(), out);
    return out;
}

wb::Button* findButton(const wb::Widget& w, std::string_view text) {
    for (auto& c : w.children()) {
        if (auto* b = dynamic_cast<wb::Button*>(c.get()); b && b->text() == text) return b;
        if (wb::Button* b = findButton(*c, text)) return b;
    }
    return nullptr;
}

// A 1000 x 700 window (or `size`) and an in-memory home folder.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    std::shared_ptr<TestFileSystem> fs = homeFileSystem();
    std::vector<FileDialogResult> results;
    FileDialog* dialog = nullptr;

    explicit Fixture(wb::Size size = {1000, 700}) : win(ctx.createWindow({.size = size})) {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);
        ctx.update(0);
    }

    FileDialog& open(FileDialogOptions options = {}) {
        if (options.startDirectory.empty()) options.startDirectory = "/home/u";
        dialog = wb::openFileDialog(win, fs, std::move(options),
                                    [this](const FileDialogResult& r) { results.push_back(r); });
        REQUIRE(dialog != nullptr);
        ctx.update(0);
        return *dialog;
    }

    void pointer(PointerAction a, wb::Vec2 p, wb::Modifiers mods = {}) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Mouse, p, 0, 0, 0, mods});
    }
    void click(wb::Vec2 p) {
        pointer(PointerAction::Down, p);
        pointer(PointerAction::Up, p);
        ctx.update(0);
    }
    void doubleClick(wb::Vec2 p) {
        pointer(PointerAction::Down, p);
        pointer(PointerAction::Up, p);
        pointer(PointerAction::Down, p);
        pointer(PointerAction::Up, p);
        ctx.update(0);
    }
    void key(Key k, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void shiftClick(wb::Vec2 p) {
        pointer(PointerAction::Down, p, kShift);
        pointer(PointerAction::Up, p, kShift);
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    // The view index of the shown entry named `name`.
    std::size_t rowOf(std::string_view name) const {
        const auto& e = dialog->entries();
        for (std::size_t i = 0; i < e.size(); ++i)
            if (e[i].name == name) return i;
        FAIL("no row named " << name);
        return 0;
    }
    wb::Vec2 rowAt(std::string_view name) const { return dialog->table().body().itemRect(rowOf(name)).center(); }
    void clickButton(std::string_view text, wb::Widget* in = nullptr) {
        wb::Button* b = findButton(in ? *in : static_cast<wb::Widget&>(*dialog), text);
        REQUIRE(b != nullptr);
        click(b->bounds().center());
    }
    // The names of the selected rows, in view order.
    Names selectedNames() const {
        Names out;
        const auto& table = dialog->table();
        for (std::size_t i = 0; i < table.body().count(); ++i) {
            const auto key = table.body().keyOfIndex(i);
            if (key && table.selection().contains(*key)) out.push_back(dialog->entries()[i].name);
        }
        return out;
    }
};

}  // namespace

TEST_CASE("the dialog lists folders first then files in natural order and hides dot files") {
    Fixture f;
    FileDialog& d = f.open();
    CHECK(d.isOpen());
    CHECK(d.typeName() == "Dialog");
    CHECK(d.tag().empty());
    CHECK(d.directory() == "/home/u");
    CHECK_FALSE(d.loading());
    CHECK(names(d.entries()) == Names{"art", "code", "notes.txt", "shot2.png", "Shot10.PNG"});
    CHECK(d.pathField().text() == "/home/u");
    CHECK(d.pathField().textDirection() == wb::TextDirection::LeftToRight);
    CHECK(d.errorText().empty());
    CHECK(d.movable());
    CHECK(d.resizable());
    CHECK(d.cardRect().w == doctest::Approx(720));
    CHECK(d.cardRect().h == doctest::Approx(480));

    SUBCASE("Show hidden lists the dot file") {
        wb::Checkbox* hidden = nullptr;
        std::function<void(const wb::Widget&)> find = [&](const wb::Widget& w) {
            for (auto& c : w.children()) {
                if (auto* cb = dynamic_cast<wb::Checkbox*>(c.get())) hidden = cb;
                find(*c);
            }
        };
        find(d);
        REQUIRE(hidden != nullptr);
        f.click(hidden->bounds().center());
        CHECK(names(d.entries()) == Names{"art", "code", ".hidden", "notes.txt", "shot2.png", "Shot10.PNG"});
    }
}

TEST_CASE("sorting by Name descending keeps folders first") {
    Fixture f;
    FileDialog& d = f.open();
    const wb::Vec2 name = d.table().header().sectionRect(0).center();
    f.click(name);
    CHECK(d.table().sortOrder() == wb::SortOrder::Ascending);
    CHECK(names(d.entries()) == Names{"art", "code", "notes.txt", "shot2.png", "Shot10.PNG"});
    f.ctx.update(1);  // no double click on the header
    f.click(name);
    CHECK(d.table().sortOrder() == wb::SortOrder::Descending);
    CHECK(names(d.entries()) == Names{"code", "art", "Shot10.PNG", "shot2.png", "notes.txt"});

    SUBCASE("and by Size") {
        d.table().setSort(1, wb::SortOrder::Descending);
        CHECK(names(d.entries()) == Names{"code", "art", "Shot10.PNG", "shot2.png", "notes.txt"});
        d.table().setSort(1, wb::SortOrder::Ascending);
        CHECK(names(d.entries()) == Names{"art", "code", "notes.txt", "shot2.png", "Shot10.PNG"});
    }
}

TEST_CASE("a filter hides files that do not match and never folders") {
    Fixture f;
    FileDialog& d = f.open({.filters = {{"Images", {"*.png"}}, {"Text", {"*.txt"}}}});
    CHECK(names(d.entries()) == Names{"art", "code", "shot2.png", "Shot10.PNG"});
    CHECK(d.filterBox().items() == Names{"Images", "Text"});
    CHECK(d.filterBox().selected() == 0u);
    // Choosing the second filter from the list.
    f.click(d.filterBox().bounds().center());
    REQUIRE(d.filterBox().isOpen());
    f.key(Key::Down);  // to the selected item
    f.key(Key::Down);
    f.key(Key::Enter);
    CHECK(d.filterBox().selected() == 1u);
    CHECK(names(d.entries()) == Names{"art", "code", "notes.txt"});
}

TEST_CASE("double-clicking a folder enters it and Back, Forward and Up navigate") {
    Fixture f;
    FileDialog& d = f.open();
    f.doubleClick(f.rowAt("art"));
    CHECK(d.directory() == "/home/u/art");
    CHECK(d.entries().empty());
    CHECK(d.pathField().text() == "/home/u/art");
    CHECK(d.back());
    CHECK(d.directory() == "/home/u");
    CHECK(d.forward());
    CHECK(d.directory() == "/home/u/art");
    CHECK_FALSE(d.forward());
    CHECK(d.up());
    CHECK(d.directory() == "/home/u");
    // Going up selects the folder it came from.
    CHECK(f.selectedNames() == Names{"art"});
    CHECK(d.up());
    CHECK(d.up());
    CHECK(d.directory() == "/");
    CHECK_FALSE(d.up());  // the root's parent is the root

    // Alt+Left and Alt+Right, with focus in the table.
    d.table().body().focus();
    f.ctx.update(0);
    f.key(Key::Left, kAlt);
    CHECK(d.directory() == "/home");
    f.key(Key::Left, kAlt);
    CHECK(d.directory() == "/home/u");
    f.key(Key::Right, kAlt);
    CHECK(d.directory() == "/home");
    // Alt+Up in the table goes up.
    f.key(Key::Up, kAlt);
    CHECK(d.directory() == "/");
}

TEST_CASE("opening a file returns its absolute path") {
    Fixture f;
    FileDialog& d = f.open();
    int ready = 0;
    d.onResultReady([&](const FileDialogResult&) { ++ready; });
    f.doubleClick(f.rowAt("notes.txt"));
    REQUIRE(f.results.size() == 1);
    CHECK(ready == 1);
    CHECK(f.results[0].accepted);
    CHECK(f.results[0].paths == Names{"/home/u/notes.txt"});
    CHECK(f.results[0].directory == "/home/u");
    CHECK(f.results[0].filterIndex == 0);
    CHECK(f.win.modal() == nullptr);
    f.ctx.update(0);
    CHECK(dialogsOf(f.win).empty());
    CHECK(f.results.size() == 1);
}

TEST_CASE("OpenMultiple returns every selected file") {
    Fixture f;
    FileDialog& d = f.open({.mode = FileDialogMode::OpenMultiple});
    f.click(f.rowAt("notes.txt"));
    CHECK(d.nameField().text() == "notes.txt");
    f.ctx.update(1);
    f.shiftClick(f.rowAt("shot2.png"));
    CHECK(f.selectedNames() == Names{"notes.txt", "shot2.png"});
    CHECK(d.nameField().text() == "\"notes.txt\" \"shot2.png\"");
    f.clickButton("Open");
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].accepted);
    CHECK(f.results[0].paths == Names{"/home/u/notes.txt", "/home/u/shot2.png"});
}

TEST_CASE("Save appends the default extension and asks before replacing") {
    Fixture f;
    FileDialog& d = f.open({.mode = FileDialogMode::Save, .defaultExtension = ".txt"});
    d.nameField().setText("notes");
    f.clickButton("Save");
    CHECK(f.results.empty());
    const auto dialogs = dialogsOf(f.win);
    REQUIRE(dialogs.size() == 2);
    wb::Dialog* ask = dialogs.back();
    CHECK(ask != &d);
    CHECK(ask->isOpen());
    CHECK(f.win.modal() == ask);
    f.ctx.update(0);

    SUBCASE("Replace") {
        f.clickButton("Replace", ask);
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].accepted);
        CHECK(f.results[0].paths == Names{"/home/u/notes.txt"});
        f.ctx.update(0);
        CHECK(dialogsOf(f.win).empty());
    }
    SUBCASE("Cancel") {
        f.clickButton("Cancel", ask);
        CHECK(f.results.empty());
        CHECK(d.isOpen());
        CHECK(f.win.modal() == &d);
        f.ctx.update(0);
        CHECK(dialogsOf(f.win).size() == 1);
    }
    SUBCASE("a new name needs no question") {
        f.clickButton("Cancel", ask);
        f.ctx.update(0);
        d.nameField().setText("fresh");
        f.clickButton("Save");
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].paths == Names{"/home/u/fresh.txt"});
    }
}

TEST_CASE("Save takes the extension from the selected filter and keeps a typed one") {
    Fixture f;
    FileDialog& d = f.open({.mode = FileDialogMode::Save, .filters = {{"Images", {"*.png"}}}});
    SUBCASE("from the filter") {
        d.nameField().setText("pic");
        f.clickButton("Save");
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].paths == Names{"/home/u/pic.png"});
    }
    SUBCASE("typed") {
        d.nameField().setText("pic.jpg");
        f.clickButton("Save");
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].paths == Names{"/home/u/pic.jpg"});
    }
}

TEST_CASE("SelectFolder returns the selected folder or the current one") {
    Fixture f;
    FileDialog& d = f.open({.mode = FileDialogMode::SelectFolder});
    // Only folders are shown.
    CHECK(names(d.entries()) == Names{"art", "code"});
    SUBCASE("selected") {
        f.click(f.rowAt("code"));
        f.clickButton("Select Folder");
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].accepted);
        CHECK(f.results[0].paths == Names{"/home/u/code"});
        CHECK(f.results[0].directory == "/home/u");
    }
    SUBCASE("current") {
        f.clickButton("Select Folder");
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].paths == Names{"/home/u"});
    }
}

TEST_CASE("a path typed into the path field that cannot be listed shows the error and keeps the folder") {
    Fixture f;
    FileDialog& d = f.open();
    const std::size_t lists = f.fs->listCount();
    d.pathField().focus();
    d.pathField().setText("/nope");
    f.key(Key::Enter);
    CHECK(f.fs->stats == Names{"/nope"});
    CHECK(f.fs->listCount() == lists + 1);
    CHECK(d.errorText() == "No such folder: /nope");
    CHECK(d.directory() == "/home/u");
    CHECK(names(d.entries()) == Names{"art", "code", "notes.txt", "shot2.png", "Shot10.PNG"});
    CHECK(f.results.empty());

    SUBCASE("a typed folder is entered and clears the error") {
        d.pathField().setText("/home/u/code");
        f.key(Key::Enter);
        CHECK(d.directory() == "/home/u/code");
        CHECK(d.errorText().empty());
    }
    SUBCASE("a typed file is accepted in Open mode") {
        d.pathField().setText("/home/u/notes.txt");
        f.key(Key::Enter);
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].accepted);
        CHECK(f.results[0].paths == Names{"/home/u/notes.txt"});
    }
}

TEST_CASE("a deferred listing shows loading and the newest answer wins") {
    Fixture f;
    f.fs->setDeferred(&f.ctx);
    FileDialog& d = f.open();  // its update(0) answers the first listing
    CHECK_FALSE(d.loading());
    CHECK(d.directory() == "/home/u");
    f.fs->addFile("/home/u/code/main.cpp");
    d.navigate("/home/u/art");
    CHECK(d.loading());
    d.navigate("/home/u/code");
    CHECK(d.loading());
    CHECK(d.directory() == "/home/u");
    f.ctx.update(0);
    CHECK_FALSE(d.loading());
    CHECK(d.directory() == "/home/u/code");
    CHECK(names(d.entries()) == Names{"main.cpp"});
    // The art answer was dropped: Back returns to /home/u, not to art.
    CHECK(d.back());
    f.ctx.update(0);
    CHECK(d.directory() == "/home/u");
}

TEST_CASE("a listing that answers after the dialog closed is ignored") {
    Fixture f;
    f.fs->setDeferred(&f.ctx);
    FileDialog* d = wb::openFileDialog(f.win, f.fs, {.startDirectory = "/home/u"},
                                       [&](const FileDialogResult& r) { f.results.push_back(r); });
    REQUIRE(d != nullptr);
    CHECK(d->loading());
    f.key(Key::Escape);  // events run before the posted listing answers
    REQUIRE(f.results.size() == 1);
    CHECK_FALSE(f.results[0].accepted);
    CHECK(f.results[0].paths.empty());
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.results.size() == 1);
    CHECK(dialogsOf(f.win).empty());

    SUBCASE("navigate is ignored while closed") {
        auto& bare = f.win.overlay().add<FileDialog>(f.fs, FileDialogOptions{.startDirectory = "/home/u"});
        const std::size_t lists = f.fs->listCount();
        bare.navigate("/home/u/art");
        CHECK(f.fs->listCount() == lists);
        CHECK_FALSE(bare.loading());
    }
}

TEST_CASE("the name field completes from the listed names") {
    Fixture f;
    FileDialog& d = f.open();
    CHECK(d.nameField().items() == Names{"art", "code", "notes.txt", "shot2.png", "Shot10.PNG"});
    d.nameField().focus();
    f.ctx.update(0);
    f.type("sh");
    Names shown;
    for (std::size_t i : d.nameField().shownItems()) shown.push_back(d.nameField().items()[i]);
    CHECK(shown == Names{"shot2.png", "Shot10.PNG"});
}

TEST_CASE("New Folder creates a folder and selects it") {
    Fixture f;
    FileDialog& d = f.open({.mode = FileDialogMode::Save});
    f.clickButton("New Folder");
    CHECK(f.fs->made == Names{"/home/u/New Folder"});
    REQUIRE(f.fs->stat("/home/u/New Folder").has_value());
    CHECK(f.fs->stat("/home/u/New Folder")->kind == wb::FileKind::Directory);
    f.ctx.update(0);
    CHECK(f.selectedNames() == Names{"New Folder"});
    f.clickButton("New Folder");
    CHECK(f.fs->made == Names{"/home/u/New Folder", "/home/u/New Folder 2"});
    f.ctx.update(0);
    CHECK(f.selectedNames() == Names{"New Folder 2"});
    CHECK(d.errorText().empty());

    SUBCASE("refused") {
        f.fs->refuseMake = true;
        f.clickButton("New Folder");
        CHECK(f.fs->made.size() == 3);
        CHECK(d.errorText() == "Cannot create folder");
    }
    SUBCASE("not offered in Open mode") {
        FileDialog& open = *wb::openFileDialog(f.win, f.fs, {.startDirectory = "/home/u"}, {});
        f.ctx.update(0);
        CHECK(findButton(open, "New Folder") == nullptr);
    }
}

TEST_CASE("the file dialog is operable from the keyboard") {
    Fixture f;
    FileDialog& d = f.open();
    for (int i = 0; i < 30 && !d.table().body().hasFocus(); ++i) f.key(Key::Tab);
    REQUIRE(d.table().body().hasFocus());
    f.key(Key::Down);
    CHECK(f.selectedNames() == Names{"art"});
    f.key(Key::Enter);
    CHECK(d.directory() == "/home/u/art");
    CHECK(d.table().body().hasFocus());
    f.key(Key::Backspace);
    CHECK(d.directory() == "/home/u");
    // Escape closes with nothing accepted.
    f.key(Key::Escape);
    REQUIRE(f.results.size() == 1);
    CHECK_FALSE(f.results[0].accepted);

    SUBCASE("Enter on a file opens it") {
        Fixture g;
        FileDialog& e = g.open();
        e.table().body().focus();
        g.ctx.update(0);
        for (int i = 0; i < 3; ++i) g.key(Key::Down);
        CHECK(g.selectedNames() == Names{"notes.txt"});
        g.key(Key::Enter);
        REQUIRE(g.results.size() == 1);
        CHECK(g.results[0].paths == Names{"/home/u/notes.txt"});
    }
}

TEST_CASE("the file dialog fits a 400 by 300 window") {
    Fixture f({400, 300});
    FileDialog& d = f.open();
    CHECK(d.cardRect().w == doctest::Approx(360));
    CHECK(d.cardRect().h == doctest::Approx(270));
    wb::Button* ok = findButton(d, "Open");
    REQUIRE(ok != nullptr);
    const wb::Rect vb = ok->visibleBounds();
    CHECK(vb.w > 0);
    CHECK(vb.h > 0);
    wb::Button* cancel = findButton(d, "Cancel");
    REQUIRE(cancel != nullptr);
    CHECK(cancel->visibleBounds().w > 0);
    f.click(cancel->bounds().center());
    REQUIRE(f.results.size() == 1);
    CHECK_FALSE(f.results[0].accepted);
}

TEST_CASE("a system picker that takes the request draws no dialog") {
    Fixture f;
    f.fs->systemPicker = true;
    FileDialog* d = wb::openFileDialog(f.win, f.fs, {}, [](const FileDialogResult&) {});
    CHECK(d == nullptr);
    CHECK(f.fs->pickerCalls == 1);
    CHECK(dialogsOf(f.win).empty());
    CHECK(f.fs->listCount() == 0);
}

TEST_CASE("openFileDialog offers the request with its window, and showSystemPickerFor falls back to showSystemPicker") {
    struct WindowAware final : TestFileSystem {
        wb::Window* asked = nullptr;
        std::string title;
        std::function<void(const FileDialogResult&)> held;
        bool showSystemPickerFor(wb::Window& w, const FileDialogOptions& o,
                                 std::function<void(const FileDialogResult&)> done) override {
            asked = &w;
            title = o.title;
            held = std::move(done);
            return true;
        }
    };
    Fixture f;
    auto aware = std::make_shared<WindowAware>();
    int calls = 0;
    CHECK(wb::openFileDialog(f.win, aware, {.title = "Pick"}, [&](const FileDialogResult&) { ++calls; }) == nullptr);
    CHECK(aware->asked == &f.win);
    CHECK(aware->title == "Pick");
    CHECK(aware->pickerCalls == 0);
    aware->held({});
    CHECK(calls == 1);

    f.fs->systemPicker = true;
    CHECK(f.fs->showSystemPickerFor(f.win, {}, {}));
    CHECK(f.fs->pickerCalls == 1);
}

TEST_CASE("withSaveExtension adds the default extension, else the filter's, to a name without one") {
    using wb::PathStyle;
    using wb::detail::withSaveExtension;
    FileDialogOptions o;
    CHECK(withSaveExtension("/d/a", o, 0, PathStyle::Posix) == "/d/a");
    o.filters = {{"All", {"*"}}, {"Images", {"*.png", "*.jpg"}}, {"Odd", {"*.p?g"}}};
    CHECK(withSaveExtension("/d/a", o, 0, PathStyle::Posix) == "/d/a");
    CHECK(withSaveExtension("/d/a", o, 1, PathStyle::Posix) == "/d/a.png");
    CHECK(withSaveExtension("/d/a", o, 2, PathStyle::Posix) == "/d/a");
    CHECK(withSaveExtension("/d/a", o, 9, PathStyle::Posix) == "/d/a");
    o.defaultExtension = "txt";
    CHECK(withSaveExtension("/d/a", o, 1, PathStyle::Posix) == "/d/a.txt");
    o.defaultExtension = ".txt";
    CHECK(withSaveExtension("/d.x/a", o, 1, PathStyle::Posix) == "/d.x/a.txt");
    CHECK(withSaveExtension("/d/a.md", o, 1, PathStyle::Posix) == "/d/a.md");
    CHECK(withSaveExtension("C:\\d.x\\a", o, 1, PathStyle::Windows) == "C:\\d.x\\a.txt");
}

TEST_CASE("closing the dialog from its done callback is safe") {
    Fixture f;
    int calls = 0;
    FileDialog* d = nullptr;
    d = wb::openFileDialog(f.win, f.fs, {.startDirectory = "/home/u"}, [&](const FileDialogResult& r) {
        ++calls;
        CHECK_FALSE(r.accepted);
        d->reject();
        d->close(wb::Dialog::Accepted);
        d->remove();
    });
    REQUIRE(d != nullptr);
    f.ctx.update(0);
    f.key(Key::Escape);
    CHECK(calls == 1);
    f.ctx.update(0);
    CHECK(calls == 1);
    CHECK(dialogsOf(f.win).empty());
}

TEST_CASE("removing the window's root during a listing is safe") {
    Fixture f;
    f.fs->setDeferred(&f.ctx);
    FileDialog* d = wb::openFileDialog(f.win, f.fs, {.startDirectory = "/home/u"},
                                       [&](const FileDialogResult& r) { f.results.push_back(r); });
    REQUIRE(d != nullptr);
    REQUIRE(d->loading());
    SUBCASE("the dialog removed") {
        d->remove();
        REQUIRE(f.results.size() == 1);
        CHECK_FALSE(f.results[0].accepted);
        f.ctx.update(0);
        CHECK(f.results.size() == 1);
        CHECK(dialogsOf(f.win).empty());
    }
    SUBCASE("the window destroyed") {
        f.ctx.destroyWindow(f.win);
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(f.results.empty());
    }
}

TEST_CASE("a folder of 100000 files lists and sorts with a bounded number of comparisons") {
    Fixture f;
    constexpr std::size_t n = 100000;
    for (std::size_t i = 0; i < n; ++i) f.fs->addFile("/big/file" + std::to_string(i) + ".dat", i);
    FileDialog& d = f.open({.startDirectory = "/big"});
    REQUIRE(d.entries().size() == n);
    CHECK(d.entries()[0].name == "file0.dat");
    CHECK(d.entries()[1].name == "file1.dat");
    CHECK(d.entries()[n - 1].name == "file99999.dat");
    // Only the rows in view are bound.
    CHECK(d.table().body().children().size() < 100);
    CHECK(d.table().body().itemAt(n / 2) == nullptr);

    // The Name column's comparator, counted, sorting descending.
    std::size_t comparisons = 0;
    std::vector<wb::TableColumn> columns;
    for (std::size_t i = 0; i < d.table().columnCount(); ++i) columns.push_back(d.table().column(i));
    REQUIRE(columns[0].less);
    columns[0].less = [&comparisons, inner = columns[0].less](std::size_t a, std::size_t b) {
        ++comparisons;
        return inner(a, b);
    };
    d.table().setColumns(std::move(columns));
    d.table().setSort(0, wb::SortOrder::Descending);
    f.ctx.update(0);
    CHECK(d.entries()[0].name == "file99999.dat");
    CHECK(d.entries()[n - 1].name == "file0.dat");
    const double bound = 4.0 * static_cast<double>(n) * std::log2(static_cast<double>(n));
    CHECK(static_cast<double>(comparisons) <= bound);
    CHECK(comparisons > 0);
    CHECK(d.table().body().children().size() < 100);
}

TEST_CASE("choosing a place navigates to it and the shown folder's place stays selected") {
    Fixture f;
    f.fs->setPlaces({{"Home", "/home/u"}, {"Code", "/home/u/code"}, {"Root", "/"}});
    FileDialog& d = f.open();
    wb::ListView& places = d.placesView();
    CHECK(places.selection().contains(0));
    f.click(places.itemRect(2).center());
    CHECK(d.directory() == "/");
    CHECK(places.selection().contains(2));
    // Entering a place's folder from the table selects that place.
    d.navigate("/home/u/code");
    CHECK(d.directory() == "/home/u/code");
    CHECK(places.selection().contains(1));
    CHECK(places.selection().count() == 1);
    d.navigate("/home");
    CHECK(places.selection().empty());
}

// The index of the column titled `title` (display order).
std::size_t columnIndex(const wb::TableView& t, std::string_view title) {
    for (std::size_t i = 0; i < t.columnCount(); ++i)
        if (t.column(i).title == title) return i;
    FAIL("no column " << title);
    return 0;
}

TEST_CASE("the Name column stretches wherever it is moved and hidden columns take no room") {
    Fixture f;
    FileDialog& d = f.open();
    wb::TableView& t = d.table();
    const float body0 = t.body().bounds().w;
    CHECK(t.column(columnIndex(t, "Name")).width == doctest::Approx(body0 - 220));
    t.moveColumn(0, 2);
    REQUIRE(t.column(2).title == "Name");
    d.setCardSize(wb::Size{900, 500});
    f.ctx.update(0);
    f.ctx.update(0);
    const float body1 = t.body().bounds().w;
    REQUIRE(body1 != doctest::Approx(body0));
    CHECK(t.column(columnIndex(t, "Size")).width == doctest::Approx(80));
    CHECK(t.column(columnIndex(t, "Modified")).width == doctest::Approx(140));
    CHECK(t.column(columnIndex(t, "Name")).width == doctest::Approx(body1 - 220));
    // A hidden Modified column leaves its room to Name.
    t.setColumnVisible(columnIndex(t, "Modified"), false);
    d.setCardSize(wb::Size{850, 500});
    f.ctx.update(0);
    f.ctx.update(0);
    const float body2 = t.body().bounds().w;
    CHECK(t.column(columnIndex(t, "Name")).width == doctest::Approx(body2 - 80));
}

TEST_CASE("translated column titles keep the Name column stretching") {
    Fixture f;
    FileDialog& d = f.open();
    wb::TableView& t = d.table();
    std::vector<wb::TableColumn> columns;
    for (std::size_t i = 0; i < t.columnCount(); ++i) columns.push_back(t.column(i));
    columns[0].title = "Nom";
    columns[1].title = "Taille";
    columns[2].title = "Modifie";
    t.setColumns(std::move(columns));
    d.setCardSize(wb::Size{900, 500});
    f.ctx.update(0);
    f.ctx.update(0);
    const float body = t.body().bounds().w;
    CHECK(t.column(columnIndex(t, "Taille")).width == doctest::Approx(80));
    CHECK(t.column(columnIndex(t, "Modifie")).width == doctest::Approx(140));
    CHECK(t.column(columnIndex(t, "Nom")).width == doctest::Approx(body - 220));
}

TEST_CASE("the dialog's columns keep their widths in another order and beside a host's column") {
    Fixture f;
    FileDialog& d = f.open();
    wb::TableView& t = d.table();
    // A host's own column showing the size once more comes first; the dialog's follow, reversed.
    std::vector<wb::TableColumn> columns;
    columns.push_back({.title = "Size again", .width = 60, .modelColumn = 1});
    for (std::size_t i = t.columnCount(); i-- > 0;) columns.push_back(t.column(i));
    t.setColumns(std::move(columns));
    d.setCardSize(wb::Size{900, 500});
    f.ctx.update(0);
    f.ctx.update(0);
    const float body = t.body().bounds().w;
    CHECK(t.column(columnIndex(t, "Size again")).width == doctest::Approx(60));
    CHECK(t.column(columnIndex(t, "Size")).width == doctest::Approx(80));
    CHECK(t.column(columnIndex(t, "Modified")).width == doctest::Approx(140));
    CHECK(t.column(columnIndex(t, "Name")).width == doctest::Approx(body - 280));
    // A width the user gives Size is remembered as Size's, one given to the host's column is not.
    t.setColumnWidth(columnIndex(t, "Size again"), 70);
    t.setColumnWidth(columnIndex(t, "Size"), 90);
    d.setCardSize(wb::Size{850, 500});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(t.column(columnIndex(t, "Size again")).width == doctest::Approx(70));
    CHECK(t.column(columnIndex(t, "Size")).width == doctest::Approx(90));
    CHECK(t.column(columnIndex(t, "Name")).width == doctest::Approx(t.body().bounds().w - 300));
}

TEST_CASE("a host's own columns without ids are fitted by what they show") {
    Fixture f;
    FileDialog& d = f.open();
    wb::TableView& t = d.table();
    t.setColumns({{.title = "Date", .width = 50, .modelColumn = 2},
                  {.title = "Bytes", .width = 50, .modelColumn = 1},
                  {.title = "File", .width = 50, .modelColumn = 0}});
    d.setCardSize(wb::Size{900, 500});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(t.column(columnIndex(t, "Bytes")).width == doctest::Approx(80));
    CHECK(t.column(columnIndex(t, "Date")).width == doctest::Approx(140));
    CHECK(t.column(columnIndex(t, "File")).width == doctest::Approx(t.body().bounds().w - 220));
}

TEST_CASE("a host's hidden column does not stand for the shown one of the same kind") {
    Fixture f;
    FileDialog& d = f.open();
    wb::TableView& t = d.table();
    t.setColumns({{.title = "Path", .width = 50, .visible = false, .modelColumn = 0},
                  {.title = "File", .width = 50, .modelColumn = 0},
                  {.title = "Bytes", .width = 50, .modelColumn = 1}});
    d.setCardSize(wb::Size{900, 500});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(t.column(columnIndex(t, "File")).width == doctest::Approx(t.body().bounds().w - 80));
    CHECK(t.column(columnIndex(t, "Path")).width == doctest::Approx(50));
}


TEST_CASE("a column comparator copied out of the table is safe after the dialog is gone") {
    Fixture f;
    FileDialog& d = f.open();
    const auto less = d.table().column(0).less;
    REQUIRE(less);
    // Rows 0 and 2 are art and notes.txt: a folder sorts first.
    CHECK(less(0, 2));
    d.remove();
    f.ctx.update(0);
    CHECK(dialogsOf(f.win).empty());
    CHECK(less(0, 2));  // ascending once the dialog is gone
    CHECK_FALSE(less(2, 0));
}

TEST_CASE("Save enters a typed folder instead of appending the extension") {
    Fixture f;
    FileDialog& d = f.open({.mode = FileDialogMode::Save, .defaultExtension = ".txt"});
    d.nameField().setText("art");
    d.acceptCurrent();
    CHECK(f.results.empty());
    CHECK(d.directory() == "/home/u/art");
    CHECK(d.nameField().text().empty());
}

TEST_CASE("OpenMultiple doubles a quote inside a quoted name and reads it back") {
    Fixture f;
    f.fs->addFile("/home/u/a\"b.txt", 3).addFile("/home/u/\"q.txt", 3);
    FileDialog& d = f.open({.mode = FileDialogMode::OpenMultiple});
    SUBCASE("two names") {
        f.click(f.rowAt("a\"b.txt"));
        f.ctx.update(1);
        f.shiftClick(f.rowAt("notes.txt"));
        CHECK(d.nameField().text() == "\"a\"\"b.txt\" \"notes.txt\"");
        d.acceptCurrent();
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].paths == Names{"/home/u/a\"b.txt", "/home/u/notes.txt"});
    }
    SUBCASE("one name starting with a quote") {
        f.click(f.rowAt("\"q.txt"));
        CHECK(d.nameField().text() == "\"\"\"q.txt\"");
        d.acceptCurrent();
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].paths == Names{"/home/u/\"q.txt"});
    }
    SUBCASE("a typed plain name") {
        d.nameField().setText("notes.txt");
        d.acceptCurrent();
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].paths == Names{"/home/u/notes.txt"});
    }
}

TEST_CASE("in a narrow window the places pane gives way and Name keeps a usable width") {
    Fixture f({400, 300});
    f.fs->setPlaces({{"Home", "/home/u"}});
    FileDialog& d = f.open();
    f.ctx.update(0);
    const float placesW = d.placesView().bounds().w;
    const float tableW = d.table().bounds().w;
    CHECK(placesW <= 0.3f * (placesW + tableW) + 8);  // the handle is part of the splitter
    CHECK(placesW > 0);
    CHECK(d.table().column(columnIndex(d.table(), "Name")).width >= 80);

    SUBCASE("growing the window gives the columns and the places their widths back") {
        f.win.resize({1000, 700});
        f.ctx.update(0);
        f.ctx.update(0);
        CHECK(d.placesView().bounds().w == doctest::Approx(160));
        CHECK(d.table().column(columnIndex(d.table(), "Size")).width == doctest::Approx(80));
        CHECK(d.table().column(columnIndex(d.table(), "Modified")).width == doctest::Approx(140));
    }
}

TEST_CASE("a late listing keeps an edit in the path field and a failed place is not left selected") {
    Fixture f;
    f.fs->setPlaces({{"Home", "/home/u"}, {"Gone", "/nope"}});
    FileDialog& d = f.open();
    SUBCASE("path edit") {
        f.fs->setDeferred(&f.ctx);
        d.navigate("/home/u/art");
        d.pathField().setText("/home/u/co");  // the user is typing
        f.ctx.update(0);
        CHECK(d.directory() == "/home/u/art");
        CHECK(d.pathField().text() == "/home/u/co");
        // A committed path is replaced by the folder listed.
        d.pathField().focus();
        f.ctx.update(0);
        d.pathField().setText("/home/u/code");
        f.key(Key::Enter);
        f.ctx.update(0);
        CHECK(d.directory() == "/home/u/code");
        CHECK(d.pathField().text() == "/home/u/code");
    }
    SUBCASE("failed place") {
        wb::ListView& places = d.placesView();
        CHECK(places.selection().contains(0));
        f.click(places.itemRect(1).center());
        f.ctx.update(0);
        CHECK(d.errorText() == "No such folder: /nope");
        CHECK(d.directory() == "/home/u");
        CHECK(places.selection().contains(0));
        CHECK(places.selection().count() == 1);
    }
}

TEST_CASE("a listing that throws while openFileDialog opens removes the dialog") {
    Fixture f;
    f.fs->throwOnList = true;
    CHECK_THROWS_AS(wb::openFileDialog(f.win, f.fs, {.startDirectory = "/home/u"},
                                       [&](const FileDialogResult& r) { f.results.push_back(r); }),
                    std::runtime_error);
    CHECK(f.win.modal() == nullptr);
    f.ctx.update(0);
    CHECK(dialogsOf(f.win).empty());
    CHECK(f.results.empty());
}
