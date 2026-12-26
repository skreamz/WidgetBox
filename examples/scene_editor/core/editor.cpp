#include "core/editor.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <stdexcept>
#include <utility>

#include <widgetbox/backend.hpp>
#include <widgetbox/dialog.hpp>
#include <widgetbox/dock.hpp>
#include <widgetbox/file_dialog.hpp>
#include <widgetbox/file_system.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/shortcut.hpp>
#include <widgetbox/splitter.hpp>
#include <widgetbox/theme_file.hpp>
#include <widgetbox/toolbar.hpp>
#include <widgetbox/widgets.hpp>

#include "core/format.hpp"
#include "core/geometry.hpp"
#include "core/panels.hpp"
#include "core/scene_view.hpp"

namespace scene_editor {

namespace {

// The plain canvas's theme: the dark theme plus the title and subtitle sizes the skin uses, so
// both looks lay out the same text and differ only in their art and colours.
std::shared_ptr<const wb::Theme> plainSceneTheme() {
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Label", "title"}, {.fontSize = 64.f});
    t->rule({"Label", "subtitle"}, {.fontSize = 20.f});
    return t;
}

constexpr std::string_view kAppName = "WidgetBox Scene Editor";

std::string fileName(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

std::string folderOf(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash));
}

/// A new node's size and content.
void giveDefaults(Node& n) {
    switch (n.type) {
    case NodeType::Panel: n.size = {320, 200}; break;
    case NodeType::Label:
        n.size = {200, 32};
        n.text = "Label";
        break;
    case NodeType::Button:
        n.size = {160, 44};
        n.text = "Button";
        break;
    case NodeType::Checkbox:
        n.size = {200, 28};
        n.text = "Checkbox";
        break;
    case NodeType::Slider: n.size = {240, 24}; break;
    case NodeType::ProgressBar: n.size = {240, 16}; break;
    case NodeType::TextField: n.size = {240, 36}; break;
    case NodeType::Image: n.size = {64, 64}; break;
    }
}

void collectNames(const Node& n, std::vector<std::string>& out) {
    out.push_back(n.name);
    for (const auto& c : n.children) collectNames(*c, out);
}

void collectIds(const Node& n, std::vector<NodeId>& out) {
    for (const auto& c : n.children) {
        out.push_back(c->id);
        collectIds(*c, out);
    }
}

}  // namespace

Editor::Editor(wb::Window& window, EditorOptions options)
    : window_(window), ctx_(window.context()), options_(std::move(options)) {
    // The status line, the captions and the hints are grey.
    auto theme = std::make_shared<wb::Theme>(*wb::themes::editorDark());
    theme->rule({"Label", "muted"}, {.foreground = theme->tokens().palette.textMuted});
    ctx_.setTheme(theme);
    doc_.load(sampleScene());
    buildCommands();
    buildChrome();
    changed_ = doc_.changed.connect([this] { refreshCommands(); });
    selectionChanged_ = doc_.selectionChanged.connect([this] { refreshCommands(); });
    clean_ = doc_.undo().cleanChanged.connect([this](bool) { refreshTitle(); });
    refreshCommands();
    refreshTitle();
    // Closing the window is File > Quit: it asks about unsaved changes first.
    if (options_.quit) window_.setCloseHandler([this] { quit(); });
    log("Ready. Drag a widget from the Palette onto the canvas; F5 plays the screen.");
}

Editor::~Editor() {
    // Callbacks of dialogs still open find the editor gone.
    *alive_ = false;
    if (options_.quit) window_.setCloseHandler({});
    // The widgets hold the document (the canvases) and the commands (menus, toolbars): they go
    // first, then the commands.
    for (wb::Widget* w : overlays_) w->remove(wb::Transition::Immediate);
    if (page_) page_->remove(wb::Transition::Immediate);
    skin_.reset();
    for (const std::string& id : commandIds_) ctx_.commands().remove(id);
}

// ---- commands ----

wb::Command& Editor::addCommand(std::string id, std::string label, std::string_view keys) {
    wb::Command& c = ctx_.commands().add(id, std::move(label),
                                         keys.empty() ? std::nullopt : wb::Shortcut::parse(keys));
    commandIds_.push_back(std::move(id));
    // Connected first, so it runs before the command's own handlers: a command (a shortcut with
    // the pointer still held) never acts on nodes a canvas drag has moved but not recorded.
    c.onTriggered([this] { cancelDrags(); });
    return c;
}

wb::Command& Editor::command(std::string_view id) const {
    wb::Command* c = ctx_.commands().find(id);
    if (!c) throw std::out_of_range("scene_editor::Editor: no command " + std::string(id));
    return *c;
}

void Editor::buildCommands() {
    // Every file command first takes what is typed but uncommitted (commitPending) into the scene,
    // so it is saved, or asked about.
    addCommand("file.new", "&New", "Primary+N").onTriggered([this] {
        confirmDiscard("New", false, [this] { newScene(); });
    });
    addCommand("file.open", "&Open...", "Primary+O").onTriggered([this] {
        confirmDiscard("Open", false, [this] { showFileDialog(false); });
    });
    addCommand("file.save", "&Save", "Primary+S").onTriggered([this] {
        commitPending();
        if (path_.empty()) showFileDialog(true);
        else saveFile(path_);
    });
    addCommand("file.save-as", "Save &As...", "Primary+Shift+S").onTriggered([this] {
        commitPending();
        showFileDialog(true);
    });
    addCommand("file.quit", "&Quit", "Primary+Q").setEnabled(static_cast<bool>(options_.quit)).onTriggered([this] {
        quit();
    });

    // Undo and redo are off in Play mode, as every edit is: the updaters keep them off there even
    // when the history changes (the binding enables them by the history alone).
    wb::Command& undo = addCommand("edit.undo", "&Undo", "Primary+Z");
    wb::Command& redo = addCommand("edit.redo", "&Redo", "Primary+Shift+Z");
    undoBinding_ = wb::bindUndoCommands(doc_.undo(), undo, redo);
    undo.setUpdater([this](wb::Command& c) { c.setEnabled(!play_ && doc_.undo().canUndo()); });
    redo.setUpdater([this](wb::Command& c) { c.setEnabled(!play_ && doc_.undo().canRedo()); });
    // The other usual Redo key, without a menu entry of its own.
    addCommand("edit.redo-alt", "Redo", "Primary+Y")
        .setUpdater([this](wb::Command& c) { c.setEnabled(!play_ && doc_.undo().canRedo()); })
        .onTriggered([this] {
            if (!play_ && doc_.undo().canRedo()) doc_.undo().redo();
        });
    addCommand("edit.cut", "Cu&t", "Primary+X").onTriggered([this] {
        copySelection();
        doc_.remove(doc_.selection());
    });
    addCommand("edit.copy", "&Copy", "Primary+C").onTriggered([this] { copySelection(); });
    addCommand("edit.paste", "&Paste", "Primary+V").onTriggered([this] { paste(); });
    addCommand("edit.duplicate", "D&uplicate", "Primary+D").onTriggered([this] { doc_.duplicate(doc_.selection()); });
    addCommand("edit.delete", "&Delete", "Delete").onTriggered([this] { doc_.remove(doc_.selection()); });
    addCommand("edit.select-all", "Select &All", "Primary+A").onTriggered([this] {
        std::vector<NodeId> ids;
        collectIds(doc_.scene().root(), ids);
        doc_.select(std::move(ids));
    });
    addCommand("edit.rename", "Re&name", "F2").onTriggered([this] {
        dock_->showPanel(*dock_->panel("hierarchy"));
        hierarchy_->rename();
    });

    addCommand("view.grid", "Show &Grid").setCheckable(true).setChecked(true).onTriggered([this] {
        const bool on = command("view.grid").checked();
        plainView_->setGridVisible(on);
        skinnedView_->setGridVisible(on);
    });
    addCommand("view.snap", "&Snap to Grid").setCheckable(true).setChecked(true).onTriggered([this] {
        const bool on = command("view.snap").checked();
        plainView_->setSnap(on);
        skinnedView_->setSnap(on);
    });
    addCommand("view.play", "&Play", "F5").setCheckable(true).onTriggered([this] {
        setPlay(command("view.play").checked());
    });

    const std::pair<const char*, Look> looks[] = {{"&Plain", Look::Plain}, {"&Skinned", Look::Skinned}, {"&Both", Look::Both}};
    for (const auto& [label, look] : looks) {
        static constexpr const char* ids[] = {"look.plain", "look.skinned", "look.both"};
        wb::Command& c = addCommand(ids[static_cast<int>(look)], label);
        c.setGroup("look");
        c.onTriggered([this, l = look] { setLook(l); });
    }
    command("look.both").setChecked(true);
}

void Editor::refreshCommands() {
    const bool edit = !play_, any = !doc_.selection().empty();
    for (const char* id : {"edit.cut", "edit.copy", "edit.duplicate", "edit.delete", "edit.rename"})
        command(id).setEnabled(edit && any);
    command("edit.paste").setEnabled(edit);
    command("edit.select-all").setEnabled(edit);
    command("edit.undo").setEnabled(edit && doc_.undo().canUndo());
    command("edit.redo").setEnabled(edit && doc_.undo().canRedo());
    command("edit.redo-alt").setEnabled(edit && doc_.undo().canRedo());
    if (modeLabel_) {
        const std::size_t n = doc_.selection().size();
        const std::string selection = n == 0 ? "nothing selected" : n == 1 ? "1 node selected" : std::format("{} nodes selected", n);
        modeLabel_->setText(play_ ? std::string("Play mode: F5 returns to editing") : "Edit mode, " + selection);
    }
}

// ---- the window ----

void Editor::buildChrome() {
    auto& page = window_.root().add<wb::Column>();
    page_ = &page;

    auto& bar = page.add<wb::MenuBar>();
    auto menu = [&](const char* title, std::initializer_list<const char*> ids) {
        wb::Menu& m = bar.addMenu(title);
        overlays_.push_back(&m);
        for (const char* id : ids) {
            if (*id) m.addCommand(command(id));
            else m.addSeparator();
        }
    };
    menu("&File", {"file.new", "file.open", "file.save", "file.save-as", "", "file.quit"});
    menu("&Edit", {"edit.undo", "edit.redo", "", "edit.cut", "edit.copy", "edit.paste", "edit.duplicate", "edit.delete", "",
                   "edit.select-all", "edit.rename"});
    menu("&View", {"view.grid", "view.snap", "", "view.play"});
    menu("&Look", {"look.plain", "look.skinned", "look.both"});

    auto& tools = page.add<wb::Toolbar>();
    tools.setAccessibleName("Tools");
    for (const char* id : {"file.new", "file.open", "file.save", "file.save-as", "", "edit.undo", "edit.redo", "",
                           "edit.cut", "edit.copy", "edit.paste", "edit.duplicate", "edit.delete", "", "view.grid",
                           "view.snap", "view.play", "", "look.plain", "look.skinned", "look.both"}) {
        if (*id) tools.addCommand(command(id));
        else tools.addSeparator();
    }

    dock_ = &page.add<wb::DockSpace>();
    dock_->layout().stretch = 1;

    // Canvas: the plain and the skinned view side by side; the look shows one or both.
    wb::DockPanel& canvas = dock_->addPanel("canvas", "Canvas");
    auto& split = canvas.add<wb::Splitter>();
    split.layout().stretch = 1;
    auto pane = [&](const char* caption, const char* name, wb::Widget*& paneOut) -> SceneView& {
        auto& column = split.add<wb::Column>();
        column.setSpacing(4).setPadding({4, 4, 4, 4});
        column.layout().stretch = 1;
        column.layout().minSize.w = 160;
        column.add<wb::Label>(caption).setTag("muted");
        auto& view = column.add<SceneView>(doc_);
        view.setAccessibleName(name);
        view.layout().stretch = 1;
        view.activity.connect([this](const std::string& what) { log("Play: " + what); });
        paneOut = &column;
        return view;
    };
    plainView_ = &pane("Plain: the dark theme", "Plain canvas", plainPane_);
    plainView_->setSceneTheme(plainSceneTheme());
    skinnedView_ = &pane("Skinned: the skin theme", "Skinned canvas", skinnedPane_);

    wb::DockPanel& palette = dock_->addPanel("palette", "Palette", {"canvas", wb::DockSide::Left, 0.15f});
    wb::DockPanel& hierarchy = dock_->addPanel("hierarchy", "Hierarchy", {"palette", wb::DockSide::Bottom, 0.62f});
    wb::DockPanel& inspector = dock_->addPanel("inspector", "Inspector", {"", wb::DockSide::Right, 0.24f});
    wb::DockPanel& skin = dock_->addPanel("skin", "Skin", {"inspector", wb::DockSide::Center});
    wb::DockPanel& console = dock_->addPanel("console", "Console", {"canvas", wb::DockSide::Bottom, 0.22f});
    for (wb::DockPanel* p : dock_->panels()) {
        p->setClosable(false);
        p->layout().minSize = {140, 80};
    }

    auto& consoleView = console.add<wb::TextEdit>();
    consoleView_ = &consoleView;
    consoleView.setReadOnly(true).setLineLimit(5000).setWrapMode(wb::WrapMode::Viewport);
    consoleView.setAccessibleName("Console");
    consoleView.layout().stretch = 1;

    auto& status = page.add<wb::Row>();
    status.setSpacing(12).setPadding({8, 2, 8, 2});
    status_ = &status.add<wb::Label>("");
    status_->setTag("muted");
    status_->layout().stretch = 1;
    modeLabel_ = &status.add<wb::Label>("");
    modeLabel_->setTag("muted");

    palette_ = std::make_unique<Palette>(*this, palette);
    palette_->acceptDrops(*plainView_);
    palette_->acceptDrops(*skinnedView_);

    auto& treeMenu = window_.overlay().add<wb::Menu>();
    overlays_.push_back(&treeMenu);
    for (const char* id : {"edit.rename", "", "edit.cut", "edit.copy", "edit.paste", "edit.duplicate", "edit.delete"}) {
        if (*id) treeMenu.addCommand(command(id));
        else treeMenu.addSeparator();
    }
    hierarchy_ = std::make_unique<Hierarchy>(doc_, hierarchy, treeMenu);

    inspector_ = std::make_unique<Inspector>(doc_, inspector, [this] {
        // A value the grid wrote shows at once, also while it is being scrubbed.
        plainView_->rebuild();
        skinnedView_->rebuild();
    });

    skin_ = std::make_unique<SkinPanel>(
        ctx_, skin, options_.skinPath,
        [this](std::shared_ptr<const wb::Theme> theme) { skinnedView_->setSceneTheme(std::move(theme)); },
        [this](std::string line) { log(line); });
    skinnedView_->setSceneTheme(skin_->theme());

    dock_->showPanel(inspector);
}

wb::ListView& Editor::palette() const { return palette_->list(); }
wb::TreeView& Editor::hierarchy() const { return hierarchy_->tree(); }
wb::PropertyGrid& Editor::inspector() const { return inspector_->grid(); }
wb::TextEdit& Editor::skinEditor() const { return skin_->edit(); }

void Editor::log(std::string_view line) {
    if (!console_.empty()) console_ += '\n';
    console_ += line;
    if (consoleView_) {
        consoleView_->appendText(consoleView_->document().length() > 0 ? "\n" + std::string(line) : std::string(line));
    }
    if (status_) status_->setText(std::string(line));
}

std::string Editor::title() const {
    return std::format("{}{} — {}", path_.empty() ? std::string("Untitled") : fileName(path_),
                       doc_.modified() ? "*" : "", kAppName);
}

void Editor::refreshTitle() {
    std::string t = title();
    if (t == lastTitle_) return;
    lastTitle_ = t;
    window_.setTitle(t);
    titleChanged.emit(t);
}

// ---- looks and play ----

void Editor::setLook(Look look) {
    look_ = look;
    plainPane_->setVisible(look != Look::Skinned, wb::Transition::Immediate);
    skinnedPane_->setVisible(look != Look::Plain, wb::Transition::Immediate);
    command(look == Look::Plain ? "look.plain" : look == Look::Skinned ? "look.skinned" : "look.both").setChecked(true);
}

void Editor::setPlay(bool play) {
    if (play == play_) return;
    hierarchy_->commitPending();
    play_ = play;
    command("view.play").setChecked(play);
    plainView_->setPlay(play);
    skinnedView_->setPlay(play);
    palette_->setEnabled(!play);
    hierarchy_->setPlay(play);
    inspector_->setPlay(play);
    refreshCommands();
    log(play ? "Play mode: the screen reacts as it would in the game (F5 to edit)" : "Edit mode");
}

bool Editor::setSkinSource(std::string text) { return skin_->setSource(std::move(text)); }

const std::shared_ptr<const wb::Theme>& Editor::skinTheme() const { return skin_->theme(); }

// ---- files ----

void Editor::commitPending() {
    hierarchy_->commitPending();
    inspector_->commitPending();
}

void Editor::loadScene(Scene scene) {
    inspector_->release();
    doc_.load(std::move(scene));
    hierarchy_->expandAll();
}

void Editor::newScene() {
    loadScene(Scene{});
    path_.clear();
    refreshTitle();
    log("New scene");
}

bool Editor::openFile(std::string path) {
    const std::optional<std::string> text = wb::readFileBytes(path);
    if (!text) {
        log(std::format("Could not open {}: the file cannot be read", path));
        return false;
    }
    auto scene = readScene(*text);
    if (!scene) {
        log(std::format("Could not open {}: line {}: {}", path, scene.error().line, scene.error().message));
        return false;
    }
    loadScene(std::move(*scene));
    path_ = std::move(path);
    folder_ = folderOf(path_);
    refreshTitle();
    log("Opened " + path_);
    return true;
}

bool Editor::saveFile(std::string path) {
    commitPending();
    if (!writeFileBytes(path, writeScene(doc_.scene()))) {
        log(std::format("Could not save {}", path));
        return false;
    }
    doc_.markSaved();
    path_ = std::move(path);
    folder_ = folderOf(path_);
    refreshTitle();
    log("Saved " + path_);
    return true;
}

void Editor::quit() {
    if (!options_.quit) return;
    confirmDiscard("Quit", true, [this] { options_.quit(); });
}

void Editor::cancelDrags() {
    for (SceneView* view : {plainView_, skinnedView_})
        if (view && view->dragging()) view->cancelDrag();
}

void Editor::confirmDiscard(std::string action, bool skinToo, std::function<void()> then) {
    if (asking_) return;  // the question is already open
    commitPending();
    const bool scene = doc_.modified(), skin = skinToo && skin_->modified();
    if (!scene && !skin) {
        then();
        return;
    }
    const std::string name = path_.empty() ? std::string("The scene") : fileName(path_);
    const std::string what = scene && skin ? name + " and the skin have"
                             : scene       ? name + " has"
                                           : std::string("The skin has");
    asking_ = true;
    // Cancel is the default: Enter keeps the changes.
    wb::confirm(window_, std::move(action), what + " unsaved changes. Discard them?",
                [this, alive = std::weak_ptr<bool>(alive_), next = std::move(then)](bool discard) {
                    const auto a = alive.lock();
                    if (!a || !*a) return;
                    asking_ = false;
                    if (discard) next();
                },
                "Discard", "Cancel", wb::ConfirmDefault::No);
}

void Editor::showFileDialog(bool save) {
    if (!options_.files) {
        log("No file system to browse");
        return;
    }
    wb::FileDialogOptions o;
    o.title = save ? "Save Scene As" : "Open Scene";
    o.mode = save ? wb::FileDialogMode::Save : wb::FileDialogMode::Open;
    o.startDirectory = folder_;
    o.filters = {{"Scenes", {"*.wbscene"}}, {"All files", {}}};
    if (save) {
        o.defaultName = path_.empty() ? std::string("untitled.wbscene") : fileName(path_);
        o.defaultExtension = ".wbscene";
    }
    wb::openFileDialog(window_, options_.files, std::move(o),
                       [this, save, alive = std::weak_ptr<bool>(alive_)](const wb::FileDialogResult& r) {
                           const auto a = alive.lock();
                           if (!a || !*a || !r.accepted || r.paths.empty()) return;
                           folder_ = r.directory;
                           if (save) saveFile(r.paths.front());
                           else openFile(r.paths.front());
                       });
}

// ---- editing ----

Node& Editor::targetPanel() {
    for (NodeId id : doc_.selection())
        if (Node* n = doc_.scene().find(id); n && n->type == NodeType::Panel) return *n;
    return doc_.scene().root();
}

NodeId Editor::addNodeAt(NodeType type, wb::Vec2 designPoint) {
    if (play_) return 0;
    Node* parent = &doc_.scene().root();
    if (const auto hit = nodeAt(doc_.scene(), designPoint)) {
        for (Node* n = doc_.scene().find(*hit); n; n = n->parent)
            if (n->type == NodeType::Panel) {
                parent = n;
                break;
            }
    }
    return insertCentred(type, *parent, designPoint);
}

NodeId Editor::addNode(NodeType type) {
    if (play_) return 0;
    Node& parent = targetPanel();
    const wb::Rect r = nodeRect(parent);
    return insertCentred(type, parent, {r.x + r.w / 2, r.y + r.h / 2});
}

NodeId Editor::insertCentred(NodeType type, Node& parent, wb::Vec2 designPoint) {
    auto n = std::make_unique<Node>();
    n->type = type;
    giveDefaults(*n);
    // "Button 1", "Button 2", ...: the first number no node's name has.
    std::vector<std::string> names;
    collectNames(doc_.scene().root(), names);
    for (int i = 1;; ++i) {
        std::string name = std::format("{} {}", typeName(type), i);
        if (std::ranges::find(names, name) == names.end()) {
            n->name = std::move(name);
            break;
        }
    }
    // Top-left anchored, its centre on the point.
    const wb::Rect p = nodeRect(parent);
    n->offset = {designPoint.x - p.x - n->size.x / 2, designPoint.y - p.y - n->size.y / 2};
    const NodeId id = doc_.add(parent.id, parent.children.size(), std::move(n));
    if (id) doc_.select({id});
    return id;
}

void Editor::copySelection() {
    if (doc_.selection().empty()) return;
    setClipboard(doc_.copy(doc_.selection()));
}

void Editor::paste() {
    if (play_) return;
    // Into the parent of the first selected node, else into the root, after its other children.
    NodeId parent = doc_.scene().root().id;
    if (!doc_.selection().empty())
        if (const Node* n = doc_.scene().find(doc_.selection().front()); n && n->parent) parent = n->parent->id;
    const auto pasted = doc_.paste(clipboard(), parent);
    if (!pasted) log(std::format("Could not paste: line {}: {}", pasted.error().line, pasted.error().message));
}

void Editor::setClipboard(std::string text) {
    if (wb::PlatformBackend* platform = ctx_.platform()) platform->setClipboardText(text);
    clipboard_ = std::move(text);
}

std::string Editor::clipboard() {
    if (wb::PlatformBackend* platform = ctx_.platform()) return platform->clipboardText();
    return clipboard_;
}

}  // namespace scene_editor
