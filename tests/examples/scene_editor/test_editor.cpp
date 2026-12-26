#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <system_error>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

#include "core/editor.hpp"
#include "core/format.hpp"
#include "core/scene_view.hpp"
#include "core/skin_art.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/toolbar.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/widgets.hpp"

using namespace scene_editor;
using wb::Key;
using wb::PointerAction;

namespace {

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// ctest runs each case on its own and all of them again in one process
// (widgetbox_scene_editor_all), at the same time: a folder per process keeps one run from
// deleting the files of another.
const std::string& processSuffix() {
    static const std::string suffix = std::to_string(std::random_device{}());
    return suffix;
}

// The text with every '\r' dropped: what a TextEdit holds of a CRLF file.
std::string withoutCr(std::string text) {
    std::erase(text, '\r');
    return text;
}

void writeFile(const std::string& path, std::string_view text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
}

template <class T>
void collect(const wb::Widget& w, std::vector<T*>& out) {
    for (const auto& c : w.children()) {
        if (auto* t = dynamic_cast<T*>(c.get())) out.push_back(t);
        collect(*c, out);
    }
}

template <class T>
std::vector<T*> widgetsIn(const wb::Widget& w) {
    std::vector<T*> out;
    collect(w, out);
    return out;
}

Node* named(Node& n, std::string_view name) {
    if (n.name == name) return &n;
    for (auto& c : n.children)
        if (Node* f = named(*c, name)) return f;
    return nullptr;
}

wb::Vec2 centreOf(wb::Rect r) { return {r.x + r.w / 2, r.y + r.h / 2}; }

// A 1600 x 900 window holding an editor of the sample scene, with the skin art installed and a
// copy of the skin file in a folder of its own (so a save never touches the example's asset).
struct Fixture {
    wb::Context ctx;
    SkinArt art{ctx};
    wb::Window& win = ctx.createWindow({.size{1600, 900}});
    std::string dir;
    std::string skinPath;
    std::unique_ptr<Editor> editor;
    std::vector<std::string> titles;
    int quits = 0;

    // `withQuit`: File > Quit is enabled and counts in `quits`.
    explicit Fixture(const std::string& name, bool withQuit = false) {
        ctx.setAppleModifiers(false);
        ctx.setTextureResolver(art.resolver());
        dir = std::string(WB_SCENE_EDITOR_TEST_TMP) + "/" + name + "-" + processSuffix();
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        skinPath = dir + "/skin.wbtheme";
        std::filesystem::copy_file(skinThemePath(), skinPath);
        auto files = std::make_shared<wb::MemoryFileSystem>();
        files->addDirectory("/scenes");
        std::function<void()> quit;
        if (withQuit) quit = [this] { ++quits; };
        editor = std::make_unique<Editor>(win, EditorOptions{.files = files, .skinPath = skinPath, .quit = quit});
        editor->titleChanged.connect([this](const std::string& t) { titles.push_back(t); });
        step();
    }
    ~Fixture() {
        editor.reset();
        ctx.setTextureResolver({});
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    Document& doc() { return editor->document(); }
    void step(double dt = 1.0 / 60) { ctx.update(dt); }
    void send(const wb::Event& e) {
        ctx.queueEvent(win.id(), e);
        step();
    }
    void mouse(PointerAction a, wb::Vec2 p, int clicks = 0, wb::Modifiers mods = {}) {
        send(wb::PointerEvent{.action = a, .pos = p, .clicks = clicks, .mods = mods});
    }
    void click(wb::Vec2 p) {
        mouse(PointerAction::Move, p);
        mouse(PointerAction::Down, p);
        mouse(PointerAction::Up, p);
    }
    void drag(wb::Vec2 from, wb::Vec2 to) {
        mouse(PointerAction::Move, from);
        mouse(PointerAction::Down, from);
        for (int i = 1; i <= 8; ++i) mouse(PointerAction::Move, from + (to - from) * (static_cast<float>(i) / 8));
        mouse(PointerAction::Up, to);
    }
    void key(Key k, wb::Modifiers mods = {}) {
        send(wb::KeyEvent{.key = k, .down = true, .mods = mods});
        send(wb::KeyEvent{.key = k, .down = false, .mods = mods});
    }
    void type(std::string text) { send(wb::TextInputEvent{std::move(text)}); }
    Node& node(std::string_view name) {
        Node* n = named(doc().scene().root(), name);
        REQUIRE(n);
        return *n;
    }
    // The centre of a node on the plain canvas, in the window.
    wb::Vec2 onCanvas(std::string_view name) {
        return centreOf(editor->plainView().designToView(nodeRect(node(name))));
    }
    // The centre of a row of an item view (realised: in its viewport).
    wb::Vec2 row(wb::ItemView& view, std::size_t index) {
        view.scrollToIndex(index);
        step();
        wb::ViewItem* item = view.itemAt(index);
        REQUIRE(item);
        return centreOf(item->bounds());
    }
    // A point of an item view's row at `fraction` of its height (0.15: the top quarter, a drop
    // before the row; 0.85: the bottom quarter, a drop after it).
    wb::Vec2 rowAt(wb::ItemView& view, std::size_t index, float fraction) {
        view.scrollToIndex(index);
        step();
        wb::ViewItem* item = view.itemAt(index);
        REQUIRE(item);
        const wb::Rect b = item->bounds();
        return {b.x + b.w / 2, b.y + b.h * fraction};
    }
    std::vector<std::string> childNames(std::string_view parent) {
        std::vector<std::string> out;
        for (const auto& c : node(parent).children) out.push_back(c->name);
        return out;
    }
    std::size_t paletteIndex(std::string_view type) {
        auto* model = dynamic_cast<wb::ListModel*>(editor->palette().model());
        REQUIRE(model);
        for (std::size_t i = 0; i < model->rowCount(); ++i)
            if (model->text(i, 0) == type) return i;
        FAIL("no palette row ", type);
        return 0;
    }
    std::size_t treeIndex(NodeId id) {
        wb::TreeView& tree = editor->hierarchy();
        for (std::size_t i = 0; i < tree.count(); ++i)
            if (tree.keyOfIndex(i) == id) return i;
        FAIL("no hierarchy row for node ", id);
        return 0;
    }
    bool consoleHas(std::string_view text) { return editor->consoleText().find(text) != std::string::npos; }
    // The open dialogs.
    std::vector<wb::Dialog*> dialogs() { return widgetsIn<wb::Dialog>(win.overlay()); }
    // The text of the one open dialog's labels, joined with newlines.
    std::string dialogText() {
        auto open = dialogs();
        REQUIRE(open.size() == 1);
        std::string text;
        for (wb::Label* l : widgetsIn<wb::Label>(*open.front())) text += l->text() + "\n";
        return text;
    }
    // Clicks the button labelled `label` of the one open dialog.
    void answer(std::string_view label) {
        auto open = dialogs();
        REQUIRE(open.size() == 1);
        wb::Button* button = nullptr;
        for (wb::Button* b : widgetsIn<wb::Button>(*open.front()))
            if (b->text() == label) button = b;
        REQUIRE(button);
        button->clicked.emit();
        step();
        step();
    }
};

std::size_t inspected(Editor& e) { return e.inspector().properties().objects; }

}  // namespace

TEST_CASE("the editor builds its menus, toolbar and every panel") {
    Fixture f("builds");
    for (const char* id : {"palette", "hierarchy", "canvas", "inspector", "skin", "console"}) {
        CAPTURE(id);
        wb::DockPanel* p = f.editor->dockSpace().panel(id);
        REQUIRE(p);
        CHECK(p->isOpen());
    }
    // Every command, with its shortcut, in a menu and on the toolbar.
    const std::vector<std::pair<const char*, const char*>> shortcuts = {
        {"file.new", "Primary+N"},      {"file.open", "Primary+O"},       {"file.save", "Primary+S"},
        {"file.save-as", "Primary+Shift+S"}, {"edit.undo", "Primary+Z"}, {"edit.redo", "Primary+Shift+Z"},
        {"edit.cut", "Primary+X"},      {"edit.copy", "Primary+C"},       {"edit.paste", "Primary+V"},
        {"edit.duplicate", "Primary+D"}, {"edit.select-all", "Primary+A"}, {"edit.delete", "Delete"},
        {"edit.rename", "F2"},          {"view.play", "F5"}};
    for (const auto& [id, keys] : shortcuts) {
        CAPTURE(id);
        CHECK(f.editor->command(id).shortcut() == wb::Shortcut::parse(keys));
    }
    CHECK(f.editor->command("edit.redo-alt").shortcut() == wb::Shortcut::parse("Primary+Y"));
    std::vector<const wb::Command*> inMenus, onToolbar;
    for (wb::MenuItem* item : widgetsIn<wb::MenuItem>(f.win.overlay()))
        if (item->command()) inMenus.push_back(item->command());
    for (wb::MenuItem* item : widgetsIn<wb::MenuItem>(f.win.root()))
        if (item->command()) inMenus.push_back(item->command());
    for (wb::ToolButton* b : widgetsIn<wb::ToolButton>(f.win.root())) onToolbar.push_back(b->command());
    for (const char* id : {"file.new", "file.open", "file.save", "file.save-as", "file.quit", "edit.undo",
                           "edit.redo", "edit.cut", "edit.copy", "edit.paste", "edit.duplicate", "edit.delete",
                           "edit.select-all", "view.grid", "view.snap", "view.play", "look.plain",
                           "look.skinned", "look.both"}) {
        CAPTURE(id);
        const wb::Command* c = &f.editor->command(id);
        CHECK(std::ranges::find(inMenus, c) != inMenus.end());
        if (std::string_view(id) != "file.quit" && std::string_view(id) != "edit.select-all")
            CHECK(std::ranges::find(onToolbar, c) != onToolbar.end());
    }
    // The menu bar's four menus.
    std::vector<std::string> titles;
    for (wb::MenuBarItem* t : widgetsIn<wb::MenuBarItem>(f.win.root())) titles.push_back(t->text());
    CHECK(titles == std::vector<std::string>{"File", "Edit", "View", "Look"});

    CHECK(f.editor->title() == "Untitled — WidgetBox Scene Editor");
    // It starts with both looks, so the skin shows at once.
    CHECK(f.editor->look() == Look::Both);
    CHECK(f.editor->plainView().visibleBounds().w > 0);
    CHECK(f.editor->skinnedView().visibleBounds().w > 0);
    CHECK(f.editor->command("look.both").checked());
    // The sample scene is in the hierarchy, expanded.
    CHECK(f.editor->hierarchy().count() == 1 + 14);
    // The skin parsed: the skinned canvas has its theme.
    CHECK(f.editor->skinTheme());
}

TEST_CASE("the tour passes") {
    Fixture f("tour");
    CHECK(runTour(*f.editor, f.ctx, f.dir) == 0);
}

TEST_CASE("the title marks unsaved changes until the scene is saved") {
    Fixture f("title");
    f.titles.clear();
    f.editor->addNode(NodeType::Button);
    CHECK(f.editor->title() == "Untitled* — WidgetBox Scene Editor");
    CHECK(f.win.title() == f.editor->title());
    REQUIRE(f.titles.size() == 1);
    const std::string path = f.dir + "/menu.wbscene";
    REQUIRE(f.editor->saveFile(path));
    CHECK(f.editor->title() == "menu.wbscene — WidgetBox Scene Editor");
    CHECK(readFile(path) == writeScene(f.doc().scene()));
    CHECK(f.consoleHas("Saved " + path));
    f.editor->command("edit.undo").trigger();
    CHECK(f.editor->title() == "menu.wbscene* — WidgetBox Scene Editor");
    f.editor->command("edit.redo").trigger();
    CHECK(f.editor->title() == "menu.wbscene — WidgetBox Scene Editor");
    // Primary+S saves to the same file again.
    f.editor->addNode(NodeType::Label);
    f.key(Key::S, {.ctrl = true});
    CHECK(f.editor->title() == "menu.wbscene — WidgetBox Scene Editor");
    CHECK(readFile(path) == writeScene(f.doc().scene()));
}

TEST_CASE("opening a broken file keeps the scene and names the line") {
    Fixture f("broken");
    const std::string before = writeScene(f.doc().scene());
    const std::string path = f.dir + "/broken.wbscene";
    writeFile(path, "wbscene 1\nPanel \"Screen\"\n  Button \"Go\" bogus=1\n");
    CHECK_FALSE(f.editor->openFile(path));
    CHECK(writeScene(f.doc().scene()) == before);
    CHECK(f.consoleHas("line 3"));
    CHECK(f.editor->path().empty());
    CHECK(f.editor->title() == "Untitled — WidgetBox Scene Editor");

    CHECK_FALSE(f.editor->openFile(f.dir + "/missing.wbscene"));
    CHECK(writeScene(f.doc().scene()) == before);
    CHECK(f.consoleHas("missing.wbscene"));

    // A good file opens, and replaces the hierarchy and the canvases.
    writeFile(path, "wbscene 1\nPanel \"Screen\"\n  Button \"Go\" text=\"Go\"\n");
    CHECK(f.editor->openFile(path));
    CHECK(f.doc().scene().root().children.size() == 1);
    CHECK(f.editor->hierarchy().count() == 2);
    CHECK(f.editor->title() == "broken.wbscene — WidgetBox Scene Editor");
    auto* button = dynamic_cast<wb::Button*>(f.editor->plainView().widgetFor(f.node("Go").id));
    REQUIRE(button);
    CHECK(button->text() == "Go");
}

TEST_CASE("a skin broken while typing keeps the last good theme until it is fixed") {
    Fixture f("skin-typing");
    const auto good = f.editor->skinTheme();
    REQUIRE(good);
    wb::TextEdit& edit = f.editor->skinEditor();
    f.editor->dockSpace().showPanel(*f.editor->dockSpace().panel("skin"));
    f.step();
    edit.focus();
    edit.selectAll();
    f.type("@base dark;\nButton {");
    f.step(0.1);
    CHECK_FALSE(f.consoleHas("line 2"));  // not parsed yet: 0.3 s after the last edit
    f.step(0.25);
    CHECK(f.consoleHas("line 2"));
    CHECK(f.editor->skinTheme() == good);
    // Fixed: parsed again 0.3 s after the last key, and applied.
    f.type(" color: #FF0000 }");
    f.step(0.35);
    CHECK(f.editor->skinTheme() != good);
    CHECK(f.editor->skinTheme()->resolve("Button", "", wb::WidgetState::Normal).foreground == wb::Color{0xFF, 0, 0, 0xFF});
    CHECK(f.consoleHas("Skin applied"));

    // setSkinSource takes the same path at once.
    CHECK_FALSE(f.editor->setSkinSource("Button {"));
    CHECK(f.consoleHas("line 1"));
    const auto fixed = f.editor->skinTheme();
    CHECK(f.editor->setSkinSource("@base dark;"));
    CHECK(f.editor->skinTheme() != fixed);
}

TEST_CASE("Primary+S in the Skin panel saves the skin file, not the scene") {
    Fixture f("skin-save");
    f.editor->dockSpace().showPanel(*f.editor->dockSpace().panel("skin"));
    f.step();
    REQUIRE(f.editor->setSkinSource("@base dark;\nLabel { color: #00FF00 }\n"));
    f.editor->skinEditor().focus();
    f.key(Key::S, {.ctrl = true});
    // Saved with the file's own line endings: CRLF in a Windows checkout.
    CHECK(withoutCr(readFile(f.skinPath)) == "@base dark;\nLabel { color: #00FF00 }\n");
    CHECK(f.editor->path().empty());
    CHECK(f.consoleHas("Saved the skin"));
    // No file dialog opened for the scene.
    CHECK(widgetsIn<wb::Dialog>(f.win.overlay()).empty());
}

TEST_CASE("undo that removes the selected node clears the inspector and the hierarchy") {
    Fixture f("undo-selection");
    const NodeId id = f.editor->addNode(NodeType::Button);
    REQUIRE(id);
    CHECK(f.doc().selection() == std::vector<NodeId>{id});
    CHECK(inspected(*f.editor) == 1);
    CHECK(f.editor->hierarchy().isSelected(id));
    f.editor->command("edit.undo").trigger();
    f.step();
    CHECK(f.doc().selection().empty());
    CHECK(inspected(*f.editor) == 0);
    CHECK(f.editor->hierarchy().selection().empty());
    for (std::size_t i = 0; i < f.editor->hierarchy().count(); ++i) CHECK(f.editor->hierarchy().keyOfIndex(i) != id);
    f.editor->command("edit.redo").trigger();
    f.step();
    CHECK(f.editor->hierarchy().count() == 1 + 15);
}

TEST_CASE("a deleted node restored by undo can be edited in the inspector and undone") {
    Fixture f("restore-edit");
    const NodeId play = f.node("Play").id;
    // An earlier edit, so that the history holds an entry before the deletion.
    f.doc().setGeometry(play, {0, 32}, {240, 48});
    f.doc().select({play});
    f.editor->command("edit.delete").trigger();
    CHECK_FALSE(f.doc().scene().find(play));
    CHECK(inspected(*f.editor) == 0);
    f.editor->command("edit.undo").trigger();
    REQUIRE(f.doc().scene().find(play));
    f.doc().select({play});
    REQUIRE(inspected(*f.editor) == 1);
    wb::PropertyRow* text = f.editor->inspector().rowFor({"text"});
    REQUIRE(text);
    text->context().apply(wb::PropertyValue(std::string("Go")));
    f.step();
    CHECK(f.node("Play").text == "Go");
    CHECK(dynamic_cast<wb::Button*>(f.editor->plainView().widgetFor(play))->text() == "Go");
    // Undo twice: the text, then the earlier move (the edit replaced the deletion's redo).
    f.editor->command("edit.undo").trigger();
    CHECK(f.node("Play").text == "Play");
    f.editor->command("edit.undo").trigger();
    CHECK(f.node("Play").offset == wb::Vec2{0, 24});
    CHECK(inspected(*f.editor) == 1);
    CHECK(f.editor->inspector().rowFor({"text"}) != nullptr);
    f.editor->command("edit.redo").trigger();
    f.editor->command("edit.redo").trigger();
    CHECK(f.node("Play").text == "Go");
    CHECK(f.node("Play").offset == wb::Vec2{0, 32});
    f.step();
}

TEST_CASE("with nothing selected the inspector shows only its hint") {
    Fixture f("inspector-empty");
    f.doc().select({});
    f.step();
    CHECK_FALSE(f.editor->inspector().visible());
    CHECK(f.editor->inspector().rowFor({"name"}) == nullptr);
    CHECK(widgetsIn<wb::PropertyRow>(f.editor->inspector()).empty());
    f.doc().select({f.node("Play").id});
    f.step();
    CHECK(f.editor->inspector().visible());
    REQUIRE(f.editor->inspector().rowFor({"offset"}));
    f.doc().select({});
    f.step();
    CHECK_FALSE(f.editor->inspector().visible());
    CHECK(widgetsIn<wb::PropertyRow>(f.editor->inspector()).empty());
}

TEST_CASE("the inspector edits every selected node and moves an anchored node nowhere") {
    Fixture f("inspector");
    Node& play = f.node("Play");
    Node& quit = f.node("Quit");
    f.doc().select({play.id, quit.id});
    f.step();
    REQUIRE(inspected(*f.editor) == 2);
    CHECK(f.editor->inspector().rowFor({"value"}) == nullptr);  // a Button has no value
    f.editor->inspector().rowFor({"enabled"})->context().apply(wb::PropertyValue(false));
    CHECK_FALSE(play.enabled);
    CHECK_FALSE(quit.enabled);
    CHECK(f.doc().undo().undoLabel().find("Enabled") != std::string::npos);
    // Changing the anchor keeps the node where it is on the screen.
    f.doc().select({play.id});
    f.step();
    const wb::Rect before = nodeRect(play);
    f.editor->inspector().rowFor({"anchor"})->context().apply(
        wb::PropertyValue(static_cast<std::int64_t>(Anchor::BottomRight)));
    CHECK(play.anchor == Anchor::BottomRight);
    CHECK(nodeRect(play).x == doctest::Approx(before.x));
    CHECK(nodeRect(play).y == doctest::Approx(before.y));
    f.editor->command("edit.undo").trigger();
    CHECK(play.anchor == Anchor::Top);
    CHECK(play.offset == wb::Vec2{0, 24});
}

TEST_CASE("the palette adds nodes centred in the selected panel or at a drop point") {
    Fixture f("palette");
    Node& menu = f.node("Menu");
    f.doc().select({menu.id});
    f.step();
    // A double click on the Checkbox row.
    const wb::Vec2 p = f.row(f.editor->palette(), f.paletteIndex("Checkbox"));
    f.mouse(PointerAction::Move, p);
    f.mouse(PointerAction::Down, p, 1);
    f.mouse(PointerAction::Up, p);
    f.mouse(PointerAction::Down, p, 2);
    f.mouse(PointerAction::Up, p);
    REQUIRE(f.doc().selection().size() == 1);
    Node* added = f.doc().scene().find(f.doc().selection().front());
    REQUIRE(added);
    CHECK(added->type == NodeType::Checkbox);
    CHECK(added->parent == &menu);
    CHECK(centreOf(nodeRect(*added)).x == doctest::Approx(centreOf(nodeRect(menu)).x));
    CHECK(centreOf(nodeRect(*added)).y == doctest::Approx(centreOf(nodeRect(menu)).y));

    // A drag of the Slider row onto the canvas, over the Menu panel.
    const wb::Vec2 from = f.row(f.editor->palette(), f.paletteIndex("Slider"));
    const wb::Vec2 to = f.editor->plainView().designToView(wb::Vec2{640, 420});
    f.drag(from, to);
    REQUIRE(f.doc().selection().size() == 1);
    added = f.doc().scene().find(f.doc().selection().front());
    REQUIRE(added);
    CHECK(added->type == NodeType::Slider);
    CHECK(added->parent == &menu);
    CHECK(centreOf(nodeRect(*added)).x == doctest::Approx(640).epsilon(0.01));
    CHECK(centreOf(nodeRect(*added)).y == doctest::Approx(420).epsilon(0.01));
    CHECK(f.doc().undo().undoLabel() == "Add Slider");

    // Outside every panel: into the root.
    f.drag(f.row(f.editor->palette(), f.paletteIndex("Label")), f.editor->plainView().designToView(wb::Vec2{200, 300}));
    added = f.doc().scene().find(f.doc().selection().front());
    REQUIRE(added);
    CHECK(added->type == NodeType::Label);
    CHECK(added->parent == &f.doc().scene().root());
}

TEST_CASE("the selection follows between the hierarchy and the canvas") {
    Fixture f("selection");
    f.click(f.onCanvas("Title"));
    const NodeId title = f.node("Title").id;
    CHECK(f.doc().selection() == std::vector<NodeId>{title});
    CHECK(f.editor->hierarchy().isSelected(title));
    // A click on a hierarchy row selects its node.
    const NodeId quit = f.node("Quit").id;
    f.click(f.row(f.editor->hierarchy(), f.treeIndex(quit)));
    CHECK(f.doc().selection() == std::vector<NodeId>{quit});
    CHECK_FALSE(f.editor->hierarchy().isSelected(title));
    // The root row selects nothing.
    f.click(f.row(f.editor->hierarchy(), 0));
    CHECK(f.doc().selection().empty());
    CHECK(f.editor->hierarchy().selection().empty());
}

TEST_CASE("a hierarchy drag moves a node into a panel and reorders siblings") {
    Fixture f("hierarchy-drag");
    const NodeId title = f.node("Title").id;
    const NodeId menu = f.node("Menu").id;
    f.click(f.row(f.editor->hierarchy(), f.treeIndex(title)));
    f.drag(f.row(f.editor->hierarchy(), f.treeIndex(title)), f.row(f.editor->hierarchy(), f.treeIndex(menu)));
    CHECK(f.node("Title").parent == &f.node("Menu"));
    CHECK(f.doc().undo().undoLabel() == "Move in Hierarchy");
    CHECK(f.editor->hierarchy().parentOf(title) == menu);
    f.editor->command("edit.undo").trigger();
    f.step();
    CHECK(f.node("Title").parent == &f.doc().scene().root());
    CHECK(f.editor->hierarchy().parentOf(title) == f.doc().scene().root().id);
}

TEST_CASE("a hierarchy drag between rows reorders siblings downward and upward") {
    Fixture f("hierarchy-reorder");
    using Names = std::vector<std::string>;
    REQUIRE(f.childNames("Menu") == Names{"Play", "Options", "Quit"});
    const std::size_t entries = f.doc().undo().count();
    // Play dropped after Options (the bottom quarter of its row): downward, past one sibling.
    const NodeId play = f.node("Play").id;
    f.click(f.row(f.editor->hierarchy(), f.treeIndex(play)));
    f.drag(f.row(f.editor->hierarchy(), f.treeIndex(play)),
           f.rowAt(f.editor->hierarchy(), f.treeIndex(f.node("Options").id), 0.85f));
    CHECK(f.childNames("Menu") == Names{"Options", "Play", "Quit"});
    CHECK(f.doc().undo().count() == entries + 1);
    CHECK(f.doc().undo().undoLabel() == "Move in Hierarchy");
    // Quit dropped before Options (the top quarter of its row): upward, to the first place.
    const NodeId quit = f.node("Quit").id;
    f.click(f.row(f.editor->hierarchy(), f.treeIndex(quit)));
    f.drag(f.row(f.editor->hierarchy(), f.treeIndex(quit)),
           f.rowAt(f.editor->hierarchy(), f.treeIndex(f.node("Options").id), 0.15f));
    CHECK(f.childNames("Menu") == Names{"Quit", "Options", "Play"});
    CHECK(f.doc().undo().count() == entries + 2);
    // The rows follow the document.
    const std::size_t menuRow = f.treeIndex(f.node("Menu").id);
    CHECK(f.editor->hierarchy().keyOfIndex(menuRow + 1) == quit);
    CHECK(f.editor->hierarchy().keyOfIndex(menuRow + 3) == play);
    f.editor->command("edit.undo").trigger();
    CHECK(f.childNames("Menu") == Names{"Options", "Play", "Quit"});
    f.editor->command("edit.undo").trigger();
    CHECK(f.childNames("Menu") == Names{"Play", "Options", "Quit"});
}

TEST_CASE("a hierarchy drag of several rows moves them together as one undo entry") {
    Fixture f("hierarchy-multi");
    using Names = std::vector<std::string>;
    const NodeId play = f.node("Play").id, options = f.node("Options").id;
    const std::size_t entries = f.doc().undo().count();
    // Play and Options selected (Primary+click adds), dropped after Quit.
    f.click(f.row(f.editor->hierarchy(), f.treeIndex(play)));
    const wb::Vec2 o = f.row(f.editor->hierarchy(), f.treeIndex(options));
    f.mouse(PointerAction::Down, o, 0, {.ctrl = true});
    f.mouse(PointerAction::Up, o, 0, {.ctrl = true});
    REQUIRE(f.doc().selection().size() == 2);
    f.drag(f.row(f.editor->hierarchy(), f.treeIndex(play)),
           f.rowAt(f.editor->hierarchy(), f.treeIndex(f.node("Quit").id), 0.85f));
    CHECK(f.childNames("Menu") == Names{"Quit", "Play", "Options"});
    CHECK(f.doc().undo().count() == entries + 1);
    CHECK(f.doc().undo().undoLabel() == "Move in Hierarchy");
    // Both dropped before Play's old first place in the root: out of the panel, in order.
    f.drag(f.row(f.editor->hierarchy(), f.treeIndex(play)),
           f.rowAt(f.editor->hierarchy(), f.treeIndex(f.node("Menu").id), 0.15f));
    const auto& top = f.doc().scene().root().children;
    REQUIRE(top.size() == 13);
    CHECK(top[2]->name == "Play");
    CHECK(top[3]->name == "Options");
    CHECK(top[4]->name == "Menu");
    CHECK(f.childNames("Menu") == Names{"Quit"});
    CHECK(f.doc().undo().count() == entries + 2);
    f.editor->command("edit.undo").trigger();
    CHECK(f.childNames("Menu") == Names{"Quit", "Play", "Options"});
    f.editor->command("edit.undo").trigger();
    CHECK(f.childNames("Menu") == Names{"Play", "Options", "Quit"});
}

TEST_CASE("F2 renames the selected node in its hierarchy row") {
    Fixture f("rename");
    const NodeId play = f.node("Play").id;
    const std::size_t entries = f.doc().undo().count();
    wb::TreeView& tree = f.editor->hierarchy();
    SUBCASE("from the tree") { f.click(f.row(tree, f.treeIndex(play))); }
    SUBCASE("from the canvas, with its branch closed before") {
        tree.collapse(f.node("Menu").id);
        f.click(f.onCanvas("Play"));
    }
    f.key(Key::F2);
    REQUIRE(tree.editing());
    auto* field = dynamic_cast<wb::TextField*>(f.win.focusedWidget());
    REQUIRE(field);
    CHECK(field->parent() == &tree);
    CHECK(field->text() == "Play");  // without the type the row shows
    CHECK(field->selectedText() == "Play");
    f.type(" ");
    f.key(Key::Enter);
    REQUIRE(tree.editing());  // refused
    CHECK(field->invalidReason() == "A name cannot be empty");
    CHECK(f.doc().undo().count() == entries);
    field->selectAll();
    f.type("Start");
    f.key(Key::Enter);
    CHECK_FALSE(tree.editing());
    CHECK(tree.hasFocus());
    CHECK(f.doc().selection() == std::vector<NodeId>{play});
    CHECK(tree.current() == play);
    CHECK(f.doc().undo().count() == entries + 1);
    CHECK(f.doc().undo().undoLabel() == "Rename 'Play'");
    CHECK(f.doc().scene().find(play)->name == "Start");
    CHECK(f.editor->hierarchy().model()->text(play, 0).find("Start") != std::string::npos);
    f.editor->command("edit.undo").trigger();
    CHECK(f.doc().scene().find(play)->name == "Play");
}

TEST_CASE("a rename that is cancelled, unchanged or in Play mode leaves the scene alone") {
    Fixture f("rename-none");
    const NodeId play = f.node("Play").id;
    const std::size_t entries = f.doc().undo().count();
    wb::TreeView& tree = f.editor->hierarchy();
    f.doc().select({play});
    f.step();
    f.key(Key::F2);
    f.type("Start");
    f.key(Key::Escape);
    CHECK_FALSE(tree.editing());
    f.key(Key::F2);
    f.key(Key::Enter);
    CHECK_FALSE(tree.editing());
    CHECK(f.doc().undo().count() == entries);
    CHECK(f.doc().scene().find(play)->name == "Play");
    CHECK_FALSE(tree.beginEdit(f.doc().scene().root().id));  // the root keeps its name
    // Play takes the name being typed, then nothing is edited until it ends.
    f.key(Key::F2);
    f.type("Go");
    f.key(Key::F5);
    REQUIRE(f.editor->play());
    CHECK(f.doc().scene().find(play)->name == "Go");
    CHECK_FALSE(tree.editing());
    f.key(Key::F2);
    CHECK_FALSE(tree.editing());
    CHECK_FALSE(tree.beginEdit(play));
}

TEST_CASE("Tab after a new name goes on to the next hierarchy row") {
    Fixture f("rename-tab");
    wb::TreeView& tree = f.editor->hierarchy();
    const NodeId play = f.node("Play").id;
    const std::size_t next = f.treeIndex(play) + 1;
    REQUIRE(next < tree.count());
    const NodeId below = *tree.keyOfIndex(next);
    const std::string name = f.doc().scene().find(below)->name;
    f.click(f.row(tree, f.treeIndex(play)));
    f.key(Key::F2);
    f.type("Start");
    f.key(Key::Tab);
    CHECK(f.doc().scene().find(play)->name == "Start");
    REQUIRE(tree.editing());
    auto* field = dynamic_cast<wb::TextField*>(f.win.focusedWidget());
    REQUIRE(field);
    CHECK(field->text() == name);
    f.type("Leave");
    f.key(Key::Enter);
    CHECK(f.doc().scene().find(below)->name == "Leave");
}

TEST_CASE("a screen reader's text for a hierarchy row is the name, and the same name is no edit") {
    Fixture f("rename-reader");
    const NodeId play = f.node("Play").id;
    const std::size_t entries = f.doc().undo().count();
    wb::TreeModel& model = *f.editor->hierarchy().model();
    CHECK(model.text(play, 0) == "Play  (Button)");
    CHECK(model.editText(play, 0) == "Play");
    CHECK_FALSE(model.commitEdit(play, 0, "Play"));  // accepted
    CHECK(f.doc().undo().count() == entries);
    CHECK_FALSE(model.commitEdit(play, 0, "Start"));
    CHECK(f.doc().undo().count() == entries + 1);
    CHECK(f.doc().scene().find(play)->name == "Start");
}

TEST_CASE("the inspector's Name field renames and refuses what the hierarchy refuses") {
    Fixture f("rename-inspector");
    const NodeId play = f.node("Play").id;
    f.doc().select({play});
    f.step();
    auto* field = dynamic_cast<wb::TextField*>(f.editor->inspector().rowFor({"name"})->editor());
    REQUIRE(field);
    f.click(centreOf(field->bounds()));
    field->selectAll();
    f.type(" ");
    f.key(Key::Enter);
    CHECK(f.doc().scene().find(play)->name == "Play");
    field->selectAll();
    f.type("Start");
    f.key(Key::Enter);
    CHECK(f.doc().scene().find(play)->name == "Start");
}

TEST_CASE("cut, copy, paste, duplicate and select all edit the scene") {
    Fixture f("clipboard");
    const std::size_t count = f.editor->hierarchy().count();
    f.doc().select({f.node("Title").id});
    f.editor->command("edit.copy").trigger();
    f.editor->command("edit.paste").trigger();
    f.step();
    CHECK(f.editor->hierarchy().count() == count + 1);
    CHECK(f.doc().selection().size() == 1);
    f.editor->command("edit.duplicate").trigger();
    f.step();
    CHECK(f.editor->hierarchy().count() == count + 2);
    f.editor->command("edit.cut").trigger();
    f.step();
    CHECK(f.editor->hierarchy().count() == count + 1);
    f.editor->command("edit.select-all").trigger();
    CHECK(f.doc().selection().size() == count);  // every node but the root
}

TEST_CASE("Look Both shows two canvases that share the selection") {
    Fixture f("looks");
    f.editor->command("look.both").trigger();
    f.step();
    CHECK(f.editor->look() == Look::Both);
    CHECK(f.editor->plainView().visibleBounds().w > 0);
    CHECK(f.editor->skinnedView().visibleBounds().w > 0);
    const NodeId play = f.node("Play").id;
    const wb::Rect r = f.editor->skinnedView().designToView(nodeRect(f.node("Play")));
    f.click(centreOf(r));
    CHECK(f.doc().selection() == std::vector<NodeId>{play});
    f.editor->command("look.skinned").trigger();
    f.step();
    CHECK(f.editor->plainView().visibleBounds().empty());
    CHECK_FALSE(f.editor->command("look.both").checked());
    f.editor->setLook(Look::Plain);
    CHECK(f.editor->command("look.plain").checked());
}

TEST_CASE("both looks size the title and subtitle text alike") {
    Fixture f("looks-text");
    for (const char* name : {"Title", "Tagline"}) {
        const NodeId id = f.node(name).id;
        const wb::Widget* plain = f.editor->plainView().widgetFor(id);
        const wb::Widget* skinned = f.editor->skinnedView().widgetFor(id);
        REQUIRE(plain);
        REQUIRE(skinned);
        CHECK(plain->style().fontSize == skinned->style().fontSize);
    }
}

TEST_CASE("play mode reports activity to the console and locks editing") {
    Fixture f("play");
    f.key(Key::F5);
    CHECK(f.editor->play());
    CHECK(f.editor->command("view.play").checked());
    CHECK_FALSE(f.editor->command("edit.delete").enabled());
    CHECK(f.editor->inspector().readOnly());
    CHECK_FALSE(f.editor->palette().enabled());
    CHECK(f.editor->addNode(NodeType::Button) == 0);
    f.click(f.onCanvas("Play"));
    CHECK(f.consoleHas("Button 'Play' clicked"));
    f.editor->command("view.play").trigger();
    CHECK_FALSE(f.editor->play());
    CHECK(f.editor->palette().enabled());
}

TEST_CASE("new asks before discarding unsaved changes") {
    Fixture f("discard");
    f.editor->addNode(NodeType::Button);
    f.editor->command("file.new").trigger();
    f.step();
    // The question is open and the scene is still there.
    CHECK(f.doc().scene().root().children.size() == 12);
    auto dialogs = widgetsIn<wb::Dialog>(f.win.overlay());
    REQUIRE(dialogs.size() == 1);
    wb::Button* discard = nullptr;
    for (wb::Button* b : widgetsIn<wb::Button>(*dialogs.front()))
        if (b->text() == "Discard") discard = b;
    REQUIRE(discard);
    discard->clicked.emit();
    f.step();
    CHECK(f.doc().scene().root().children.empty());
    CHECK(f.editor->title() == "Untitled — WidgetBox Scene Editor");
}

TEST_CASE("quit asks about an unsaved scene or skin and names which") {
    Fixture f("quit", true);
    // Nothing unsaved: quits at once.
    f.editor->command("file.quit").trigger();
    f.step();
    CHECK(f.quits == 1);
    CHECK(f.dialogs().empty());

    SUBCASE("the scene") {
        f.editor->addNode(NodeType::Button);
        f.editor->command("file.quit").trigger();
        f.step();
        CHECK(f.quits == 1);
        const std::string text = f.dialogText();
        CHECK(text.find("The scene has unsaved changes") != std::string::npos);
        CHECK(text.find("skin") == std::string::npos);
        f.answer("Cancel");
        CHECK(f.quits == 1);
        f.editor->command("file.quit").trigger();
        f.step();
        f.answer("Discard");
        CHECK(f.quits == 2);
    }
    SUBCASE("the skin") {
        REQUIRE(f.editor->setSkinSource("@base dark;\n"));
        f.editor->command("file.quit").trigger();
        f.step();
        CHECK(f.quits == 1);
        CHECK(f.dialogText().find("The skin has unsaved changes") != std::string::npos);
        f.answer("Discard");
        CHECK(f.quits == 2);
    }
    SUBCASE("both") {
        f.editor->addNode(NodeType::Button);
        REQUIRE(f.editor->setSkinSource("@base dark;\n"));
        f.editor->command("file.quit").trigger();
        f.step();
        CHECK(f.dialogText().find("The scene and the skin have unsaved changes") != std::string::npos);
        f.answer("Cancel");
        CHECK(f.quits == 1);
    }
    SUBCASE("New and Open ask about the scene only") {
        REQUIRE(f.editor->setSkinSource("@base dark;\n"));
        f.editor->command("file.new").trigger();
        f.step();
        CHECK(f.dialogs().empty());
        CHECK(f.doc().scene().root().children.empty());
    }
}

TEST_CASE("closing the window runs the quit question") {
    Fixture f("close", true);
    f.editor->addNode(NodeType::Button);
    CHECK(f.win.requestClose());
    f.step();
    CHECK(f.quits == 0);
    CHECK(f.dialogText().find("The scene has unsaved changes") != std::string::npos);
    // A second close while the question is open asks nothing more.
    CHECK(f.win.requestClose());
    f.step();
    CHECK(f.dialogs().size() == 1);
    f.answer("Discard");
    CHECK(f.quits == 1);

    // Without a quit callback the editor leaves the window's close to its owner.
    Fixture g("close-none");
    CHECK_FALSE(g.win.requestClose());
}

TEST_CASE("reloading an edited skin asks first") {
    Fixture f("skin-reload");
    const std::string onDisk = readFile(f.skinPath);
    REQUIRE(f.editor->setSkinSource("@base dark;\n"));
    wb::DockPanel& skin = *f.editor->dockSpace().panel("skin");
    CHECK(skin.title() == "Skin*");
    REQUIRE(f.win.context().commands().find("skin.reload"));
    f.win.context().commands().find("skin.reload")->trigger();
    f.step();
    CHECK(f.editor->skinEditor().text() == "@base dark;\n");
    CHECK(f.dialogText().find("The skin has unsaved changes") != std::string::npos);
    f.answer("Cancel");
    CHECK(f.editor->skinEditor().text() == "@base dark;\n");
    f.win.context().commands().find("skin.reload")->trigger();
    f.step();
    f.answer("Discard");
    CHECK(f.editor->skinEditor().text() == withoutCr(onDisk));  // a CRLF checkout's file holds '\r'
    CHECK(skin.title() == "Skin");
    // Unedited: reloads without asking.
    f.win.context().commands().find("skin.reload")->trigger();
    f.step();
    CHECK(f.dialogs().empty());
}

TEST_CASE("a skin file with CRLF line endings loads unedited and saves with CRLF") {
    Fixture f("skin-crlf", true);
    std::string crlf;
    for (char c : readFile(f.skinPath)) {
        if (c == '\r') continue;
        if (c == '\n') crlf += '\r';
        crlf += c;
    }
    writeFile(f.skinPath, crlf);
    f.win.context().commands().find("skin.reload")->trigger();
    f.step();
    wb::DockPanel& skin = *f.editor->dockSpace().panel("skin");
    CHECK(f.dialogs().empty());
    CHECK(skin.title() == "Skin");
    CHECK(f.editor->skinEditor().text().find('\r') == std::string::npos);

    // Edited and saved, the file keeps its CRLF line endings.
    REQUIRE(f.editor->setSkinSource(f.editor->skinEditor().text() + "// note\n"));
    CHECK(skin.title() == "Skin*");
    f.win.context().commands().find("skin.save")->trigger();
    f.step();
    CHECK(skin.title() == "Skin");
    const std::string saved = readFile(f.skinPath);
    CHECK(saved.ends_with("// note\r\n"));
    CHECK(saved.find("\r\n") != std::string::npos);
    std::size_t bare = 0;
    for (std::size_t i = 0; i < saved.size(); ++i)
        if (saved[i] == '\n' && (i == 0 || saved[i - 1] != '\r')) ++bare;
    CHECK(bare == 0);

    // Nothing unsaved: quit does not ask.
    f.editor->command("file.quit").trigger();
    f.step();
    CHECK(f.quits == 1);
}

TEST_CASE("a document command during a canvas drag cancels the drag first") {
    Fixture f("drag-command");
    // Something to undo.
    Node& title = f.node("Title");
    const wb::Vec2 titleOffset = title.offset;
    f.doc().setGeometry(title.id, titleOffset + wb::Vec2{8, 0}, title.size);
    Node& play = f.node("Play");
    const NodeId id = play.id;
    const wb::Vec2 offset = play.offset, size = play.size;
    const wb::Vec2 from = f.onCanvas("Play");
    f.doc().select({id});
    f.mouse(PointerAction::Move, from);
    f.mouse(PointerAction::Down, from);
    f.mouse(PointerAction::Move, from + wb::Vec2{60, 30});
    REQUIRE(f.editor->plainView().dragging());
    REQUIRE(f.doc().scene().find(id)->offset != offset);
    const std::size_t entries = f.doc().undo().count();

    SUBCASE("duplicate") {
        f.key(Key::D, {.ctrl = true});
        CHECK_FALSE(f.editor->plainView().dragging());
        CHECK(f.doc().scene().find(id)->offset == offset);
        CHECK(f.doc().scene().find(id)->size == size);
        CHECK(f.doc().undo().count() == entries + 1);
        f.mouse(PointerAction::Move, from + wb::Vec2{90, 40});
        f.mouse(PointerAction::Up, from + wb::Vec2{90, 40});
        CHECK(f.doc().undo().count() == entries + 1);  // the release records nothing
        f.editor->command("edit.undo").trigger();
        CHECK(f.doc().scene().find(id)->offset == offset);
    }
    SUBCASE("undo") {
        f.key(Key::Z, {.ctrl = true});
        CHECK_FALSE(f.editor->plainView().dragging());
        CHECK(f.doc().scene().find(id)->offset == offset);
        CHECK(f.node("Title").offset == titleOffset);
        f.mouse(PointerAction::Up, from + wb::Vec2{60, 30});
        CHECK(f.doc().scene().find(id)->offset == offset);
        CHECK_FALSE(f.doc().modified());
    }
}

TEST_CASE("undo and redo are off in play mode") {
    Fixture f("play-undo");
    const NodeId added = f.editor->addNode(NodeType::Button);
    f.editor->command("edit.undo").trigger();
    f.editor->command("edit.redo").trigger();
    REQUIRE(f.doc().scene().find(added));
    f.editor->command("edit.undo").trigger();
    f.key(Key::F5);
    REQUIRE(f.editor->play());
    for (const char* cmd : {"edit.undo", "edit.redo", "edit.redo-alt"}) {
        CAPTURE(cmd);
        f.editor->command(cmd).update();
        CHECK_FALSE(f.editor->command(cmd).enabled());
    }
    f.key(Key::Y, {.ctrl = true});
    f.key(Key::Z, {.shift = true, .ctrl = true});
    CHECK_FALSE(f.doc().scene().find(added));
    f.key(Key::F5);
    REQUIRE_FALSE(f.editor->play());
    CHECK(f.editor->command("edit.redo").enabled());
    f.key(Key::Y, {.ctrl = true});
    CHECK(f.doc().scene().find(added));
}

namespace {

// "Start" typed over Play's name and not committed, in the Inspector or in the Hierarchy.
struct PendingName : Fixture {
    NodeId play = node("Play").id;
    std::string path = dir + "/pending.wbscene";
    explicit PendingName(bool inTree) : Fixture(inTree ? "pending-tree" : "pending-edit", true) {
        REQUIRE(editor->saveFile(path));
        doc().select({play});
        step();
        if (inTree) {
            key(Key::F2);
            REQUIRE(editor->hierarchy().editing());
        } else {
            auto* field = dynamic_cast<wb::TextField*>(editor->inspector().rowFor({"name"})->editor());
            REQUIRE(field);
            click(centreOf(field->bounds()));
            field->selectAll();
        }
        REQUIRE(dynamic_cast<wb::TextField*>(win.focusedWidget()));
        type("Start");
        REQUIRE_FALSE(doc().modified());  // typed, not committed
    }
};

}  // namespace

TEST_CASE("file commands take the uncommitted text of the inspector and the hierarchy first") {
    for (const bool inTree : {false, true}) {
        CAPTURE(inTree);
        {
            PendingName f(inTree);
            f.editor->command("file.save").trigger();
            f.step();
            CHECK(f.doc().scene().find(f.play)->name == "Start");
            CHECK(readFile(f.path).find("\"Start\"") != std::string::npos);
            CHECK_FALSE(f.doc().modified());
        }
        {
            PendingName f(inTree);
            f.editor->command("file.quit").trigger();
            f.step();
            CHECK(f.quits == 0);
            CHECK(f.doc().scene().find(f.play)->name == "Start");
            CHECK(f.dialogText().find("unsaved changes") != std::string::npos);
        }
    }
}

TEST_CASE("a scene saves to and opens from a path that is not ASCII") {
    Fixture f("unicode");
    const std::string path = f.dir + "/sc\xC3\xA8ne \xE6\x97\xA5\xE6\x9C\xAC.wbscene";
    f.editor->addNode(NodeType::Button);
    REQUIRE(f.editor->saveFile(path));
    const std::string written = writeScene(f.doc().scene());
    f.editor->newScene();
    REQUIRE(f.editor->openFile(path));
    CHECK(writeScene(f.doc().scene()) == written);
}

TEST_CASE("a hierarchy drag shows no drop inside the dragged node's own subtree") {
    Fixture f("hierarchy-own-subtree");
    using Names = std::vector<std::string>;
    // A Panel inside Menu, so that the subtree has a Panel to drop on.
    f.doc().select({f.node("Menu").id});
    const NodeId inner = f.editor->addNode(NodeType::Panel);
    REQUIRE(inner);
    f.step();
    wb::TreeView& tree = f.editor->hierarchy();
    const NodeId menu = f.node("Menu").id;
    tree.expand(menu);
    tree.expand(inner);
    f.step();
    const std::string before = writeScene(f.doc().scene());
    const wb::Vec2 from = f.row(tree, f.treeIndex(menu));
    f.mouse(PointerAction::Move, from);
    f.mouse(PointerAction::Down, from);
    for (const auto& [target, fraction] : {std::pair{inner, 0.5f}, std::pair{f.node("Options").id, 0.85f}}) {
        CAPTURE(target);
        const wb::Vec2 to = f.rowAt(tree, f.treeIndex(target), fraction);
        for (int i = 1; i <= 8; ++i) f.mouse(PointerAction::Move, from + (to - from) * (static_cast<float>(i) / 8));
        CHECK_FALSE(tree.dropIndicator().has_value());
    }
    // A drop outside the subtree still shows.
    const wb::Vec2 title = f.rowAt(tree, f.treeIndex(f.node("Title").id), 0.85f);
    f.mouse(PointerAction::Move, title);
    f.mouse(PointerAction::Move, title + wb::Vec2{0, 1});
    CHECK(tree.dropIndicator().has_value());
    f.mouse(PointerAction::Move, f.rowAt(tree, f.treeIndex(inner), 0.5f));
    f.mouse(PointerAction::Up, f.rowAt(tree, f.treeIndex(inner), 0.5f));
    CHECK(writeScene(f.doc().scene()) == before);
    CHECK(f.childNames("Menu") == Names{"Play", "Options", "Quit", "Panel 1"});
}
