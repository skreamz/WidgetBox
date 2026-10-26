// Editor shell: the Layer 2a editor chrome around a Layer 2c dock space, at the editor density
// (themes::editorDark()).
//
// - A menu bar with mnemonics (Alt+F, Alt+E, Alt+V, Alt+W; F10 enters the bar): File (New,
//   Open..., Save on Primary+S, Save As..., a Recent submenu, Quit), Edit (Undo and Redo, bound to an UndoStack), View
//   (a checkable Show Toolbar, Save Layout, Load Layout, Reset Layout and a radio group of four
//   themes) and Window (a checkable item per panel: checked shows it, unchecked closes it; and
//   Dock To... for the active panel: move into any window and click a dock target).
// - A toolbar of the same commands, so menus, toolbar buttons and shortcuts share one state. It
//   sits in a narrow panel, so the commands that do not fit go to its overflow menu (the chevron
//   at its end, also reached with the arrow keys).
// - A DockSpace with Unity's default panels: Hierarchy (a TreeView) on the left, Scene and Game
//   tabbed in the centre, Project and Console tabbed below them, Inspector on the right.
//   Hierarchy and Inspector can be closed from their tabs (or the Window menu), Scene cannot.
//   Drag a tab onto a stack (its tab bar, its centre or one of its sides, or the markers) to
//   re-dock it, off every target to float it in a frame (drag the frame by its empty tab strip,
//   resize it by its edges), double-click a tab to maximise it, right-click a tab for its menu
//   (Maximize, Float, Dock Back, Dock To..., Close).
// - Inspector, Console and Project are detachable: dropped off every target (outside the window
//   too) they tear off into their own OS window where the platform has more than one (a
//   window-sized ghost follows the pointer outside the windows), and their tabs drag back into
//   any window's stacks. Closing such a window closes its panels (Window brings them back). On
//   Wayland the compositor places the window, and a tab dragged out of it continues as the pick
//   mode of Dock To....
//   Phones and hosts without extra windows float them in frames instead.
// - The Inspector holds a text field (with a context menu). The text field does not consume
//   Alt+V, so the View menu's mnemonic works with it focused (not in Apple modifier mode, where
//   menu mnemonics are off). Whether the platform also types the "v" into the field is unchecked
//   for SDL3 on Linux (see the "From Layer 2a" section of
//   docs/superpowers/notes/2026-10-21-layer1a-followups.md).
// - Below it, a Transform form of the Layer 2d-1 editing widgets (2d-2 replaces it with the
//   property grid): Position X, Y and Z number fields (drag one sideways to scrub it, Shift
//   faster, Alt slower; click it to type a number or an expression such as 2*8; Escape restores),
//   a Rotation field scrubbed by dragging its label, a Tint colour button (its picker in a popup:
//   Escape there cancels the whole colour edit), a Layer combo box (type to filter, Down and
//   Enter to choose), a password-masked API key field and an indeterminate Static checkbox.
// - Open... and Save As... show WidgetBox's file dialog over the desktop file system
//   (App::fileSystem; Scenes *.scene and All files filters; the dialog moves by its title and
//   resizes by its edges); a toast names the chosen path. Nothing is read or written.
// - Save posts a success toast; Quit asks for confirmation in a modal dialog (showMessage).
// - Save Layout writes DockSpace::saveLayout()'s text to layout.wbdock in
//   SDL_GetPrefPath("WidgetBox", "editor_shell") (OS windows with their desktop positions); Load
//   Layout restores it from there (an OS window saved on a display that is gone comes back on the
//   nearest one); Reset Layout restores the layout the example started with.
//
// New adds an object to the Hierarchy through the undo stack, so Undo and Redo (from the menu,
// the toolbar or Primary+Z / Primary+Shift+Z while the text field is not focused; the text field
// has its own undo) take it away and bring it back.
#include <cstddef>
#include <cstdio>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_stdinc.h>

#include <widgetbox/app.hpp>
#include <widgetbox/color.hpp>
#include <widgetbox/color_picker.hpp>
#include <widgetbox/combo_box.hpp>
#include <widgetbox/command.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/dialog.hpp>
#include <widgetbox/dock.hpp>
#include <widgetbox/event.hpp>
#include <widgetbox/file_dialog.hpp>
#include <widgetbox/file_system.hpp>
#include <widgetbox/geometry.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/number_field.hpp>
#include <widgetbox/splitter.hpp>
#include <widgetbox/table_view.hpp>
#include <widgetbox/tab_bar.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/toast.hpp>
#include <widgetbox/toolbar.hpp>
#include <widgetbox/tree_view.hpp>
#include <widgetbox/undo.hpp>
#include <widgetbox/widgets.hpp>

namespace {

// Where Save Layout and Load Layout keep the layout (empty when SDL has no pref path).
std::string layoutPath() {
    char* dir = SDL_GetPrefPath("WidgetBox", "editor_shell");
    if (!dir) return {};
    std::string path = std::string(dir) + "layout.wbdock";
    SDL_free(dir);
    return path;
}

std::optional<std::string> loadText(const std::string& path) {
    std::size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) return std::nullopt;
    std::string text(static_cast<const char*>(data), size);
    SDL_free(data);
    return text;
}

}  // namespace

int main() try {
    // Outlives the App: the Undo and Redo commands' handlers reach it until the Context goes.
    wb::UndoStack history;
    const char* smokeEnv = SDL_getenv("WIDGETBOX_APP_SMOKE_ITERATIONS");
    const bool smoke = smokeEnv && *smokeEnv;

    wb::App app{"Editor shell", {1100, 720}};
    wb::Context& ctx = app.context();
    wb::Window& win = app.window();
    ctx.setTheme(wb::themes::editorDark());

    // Commands: menus, the toolbar and shortcuts all show and trigger these.
    wb::CommandRegistry& reg = ctx.commands();
    auto key = [](const char* text) { return wb::Shortcut::parse(text); };
    wb::Command& newCmd = reg.add("file.new", "&New", key("Primary+N"));
    wb::Command& openCmd = reg.add("file.open", "&Open...", key("Primary+O"));
    wb::Command& saveCmd = reg.add("file.save", "&Save", key("Primary+S"));
    wb::Command& saveAsCmd = reg.add("file.save-as", "Save &As...", key("Primary+Shift+S"));
    wb::Command& quitCmd = reg.add("file.quit", "&Quit", key("Primary+Q"));
    wb::Command& undoCmd = reg.add("edit.undo", "&Undo", key("Primary+Z"));
    wb::Command& redoCmd = reg.add("edit.redo", "&Redo", key("Primary+Shift+Z"));
    wb::Command& toolbarCmd = reg.add("view.toolbar", "Show &Toolbar");
    toolbarCmd.setCheckable(true).setChecked(true);
    wb::Command& saveLayoutCmd = reg.add("view.layout.save", "Sa&ve Layout");
    wb::Command& loadLayoutCmd = reg.add("view.layout.load", "&Load Layout");
    wb::Command& resetLayoutCmd = reg.add("view.layout.reset", "&Reset Layout");

    struct ThemeChoice {
        const char* id;
        const char* label;
        std::shared_ptr<const wb::Theme> (*theme)();
    };
    const ThemeChoice choices[] = {
        {"view.theme.dark", "&Dark", wb::themes::dark},
        {"view.theme.light", "Lig&ht", wb::themes::light},
        {"view.theme.editor-dark", "&Editor Dark", wb::themes::editorDark},
        {"view.theme.editor-light", "Ed&itor Light", wb::themes::editorLight},
    };
    std::vector<wb::Command*> themeCmds;
    for (const ThemeChoice& c : choices) {
        wb::Command& cmd = reg.add(c.id, c.label);
        cmd.setGroup("theme");
        cmd.onTriggered([&ctx, theme = c.theme] { ctx.setTheme(theme()); });
        themeCmds.push_back(&cmd);
    }
    themeCmds[2]->setChecked(true);  // editor dark, set above

    const wb::UndoBinding undoBinding = wb::bindUndoCommands(history, undoCmd, redoCmd);

    // The page: menu bar, the toolbar row, the dock space, a status line.
    auto& page = win.root().add<wb::Column>();

    auto& bar = page.add<wb::MenuBar>();
    wb::Menu& fileMenu = bar.addMenu("&File");
    fileMenu.addCommand(newCmd);
    fileMenu.addCommand(openCmd);
    fileMenu.addCommand(saveCmd);
    fileMenu.addCommand(saveAsCmd);
    wb::Menu& recent = fileMenu.addSubmenu("&Recent");
    fileMenu.addSeparator();
    fileMenu.addCommand(quitCmd);
    wb::Menu& editMenu = bar.addMenu("&Edit");
    editMenu.addCommand(undoCmd);
    editMenu.addCommand(redoCmd);
    wb::Menu& viewMenu = bar.addMenu("&View");
    viewMenu.addCommand(toolbarCmd);
    viewMenu.addSeparator();
    viewMenu.addCommand(saveLayoutCmd);
    viewMenu.addCommand(loadLayoutCmd);
    viewMenu.addCommand(resetLayoutCmd);
    viewMenu.addSeparator();
    for (wb::Command* c : themeCmds) viewMenu.addCommand(*c);
    wb::Menu& windowMenu = bar.addMenu("&Window");

    // The toolbar in a narrow panel: what does not fit goes to its overflow menu.
    auto& toolRow = page.add<wb::Row>();
    auto& toolHost = toolRow.add<wb::Panel>();
    toolHost.layout().preferred.w = 190;
    toolHost.layout().maxSize.w = 190;
    auto& toolbar = toolHost.add<wb::Toolbar>();
    toolbar.addCommand(newCmd);
    toolbar.addCommand(openCmd);
    wb::ToolButton& saveButton = toolbar.addCommand(saveCmd);
    toolbar.addSeparator();
    toolbar.addCommand(undoCmd);
    toolbar.addCommand(redoCmd);
    toolbarCmd.onTriggered([&toolHost, &toolbarCmd] { toolHost.setVisible(toolbarCmd.checked()); });

    // The dock space and Unity's default panels.
    auto& space = page.add<wb::DockSpace>();
    space.layout().stretch = 1;

    wb::DockPanel& scene = space.addPanel("scene", "Scene");
    scene.setClosable(false);
    auto& sceneView = scene.add<wb::Panel>();
    sceneView.setTag("frame");
    sceneView.layout().stretch = 1;
    sceneView.add<wb::Label>("Scene view");

    wb::DockPanel& game = space.addPanel("game", "Game", {"scene", wb::DockSide::Center});
    auto& gameView = game.add<wb::Panel>();
    gameView.setTag("frame");
    gameView.layout().stretch = 1;
    gameView.add<wb::Label>("Game view");

    wb::DockPanel& hierarchy =
        space.addPanel("hierarchy", "Hierarchy", {"scene", wb::DockSide::Left, 0.2f});
    hierarchy.layout().minSize.w = 120;
    auto store = std::make_shared<wb::TreeStore>();
    const wb::ItemKey sceneRoot = store->add(wb::kRootItem, "SampleScene");
    store->add(sceneRoot, "Main Camera");
    store->add(sceneRoot, "Directional Light");
    const wb::ItemKey player = store->add(sceneRoot, "Player");
    store->add(player, "Model");
    store->add(player, "Weapon");
    auto& tree = hierarchy.add<wb::TreeView>();
    tree.setModel(store);
    tree.layout().stretch = 1;
    tree.expand(sceneRoot);

    wb::DockPanel& inspector =
        space.addPanel("inspector", "Inspector", {"", wb::DockSide::Right, 0.25f});
    inspector.layout().minSize.w = 140;
    inspector.setDetachable(true);
    auto& inspectorBody = inspector.add<wb::Column>();
    inspectorBody.setSpacing(6).setPadding({6, 6, 6, 6});
    inspectorBody.add<wb::Label>("Name (right-click for its context menu)");
    auto& field = inspectorBody.add<wb::TextField>();
    field.setPlaceholder("Alt+V opens the View menu (not on Apple)");
    auto& layoutInfo = inspectorBody.add<wb::Label>("");
    layoutInfo.setWrap(true);

    // The Transform form: a label column and a stretching field column.
    inspectorBody.add<wb::Label>("Transform").setTag("heading");
    auto& form = inspectorBody.add<wb::Grid>();
    form.setColumns({0, 1}).setSpacing({8, 6});
    int formRow = 0;
    auto cell = [&formRow](wb::Widget& w, int column) -> wb::Widget& {
        w.layout().gridRow = formRow;
        w.layout().gridColumn = column;
        return w;
    };
    cell(form.add<wb::Label>("Position"), 0);
    auto& positionRow = form.add<wb::Row>();
    positionRow.setSpacing(4);
    cell(positionRow, 1);
    // X, Y and Z share the row's width equally (each measured at no width, then stretched).
    auto axis = [&positionRow](const char* name, double v) -> wb::NumberField& {
        auto& f = positionRow.add<wb::NumberField>(v);
        f.setPrefix(name).setDecimals(2).setTooltip(std::string("Position ") + name);
        f.layout().preferred.w = 0;
        f.layout().stretch = 1;
        return f;
    };
    wb::NumberField& posX = axis("X", 0);
    wb::NumberField& posY = axis("Y", 1.5);
    wb::NumberField& posZ = axis("Z", -4);
    ++formRow;
    auto& rotation = form.add<wb::NumberField>(0);
    rotation.setRange(-360, 360).setDecimals(1).setDragSpeed(1);
    cell(form.add<wb::DragLabel>("Rotation", &rotation), 0)
        .setTooltip("Drag sideways to change the rotation");
    cell(rotation, 1);
    ++formRow;
    cell(form.add<wb::Label>("Tint"), 0);
    auto& tint = form.add<wb::ColorButton>(wb::ColorF{0.85f, 0.55f, 0.3f, 1});
    tint.setTooltip("Tint");
    cell(tint, 1);
    ++formRow;
    cell(form.add<wb::Label>("Layer"), 0);
    auto& layer = form.add<wb::ComboBox>(
        std::vector<std::string>{"Default", "Enemy", "Player", "UI", "Water"}, "Default");
    layer.setCustomTextAllowed(false);
    cell(layer, 1);
    ++formRow;
    cell(form.add<wb::Label>("API key"), 0);
    auto& apiKey = form.add<wb::TextField>();
    apiKey.setPassword(true);
    apiKey.setText("not-a-real-key");
    cell(apiKey, 1);
    ++formRow;
    auto& isStatic = form.add<wb::Checkbox>("Static");
    isStatic.setIndeterminate(true);
    isStatic.setTooltip("Mixed: some selected objects are static");
    cell(isStatic, 1);

    wb::DockPanel& project =
        space.addPanel("project", "Project", {"scene", wb::DockSide::Bottom, 0.3f});
    project.setDetachable(true);
    project.add<wb::Label>("Assets");

    wb::DockPanel& console =
        space.addPanel("console", "Console", {"project", wb::DockSide::Center});
    console.setDetachable(true);
    auto& log = console.add<wb::Label>("Ready");
    log.setWrap(true);
    scene.activate();

    auto& status = page.add<wb::Label>("Ready");
    status.setTag("muted");
    auto say = [&status, &log](const std::string& text) {
        status.setText(text);
        log.setText(text);
    };

    // The Window menu: a checkable item per panel. Scene cannot be closed.
    struct PanelCommand {
        wb::DockPanel* panel;
        wb::Command* cmd;
    };
    std::vector<PanelCommand> panelCmds;
    for (wb::DockPanel* p : space.panels()) {
        wb::Command& cmd = reg.add("window." + p->id(), p->title());
        cmd.setCheckable(true).setChecked(true).setEnabled(p->closable());
        windowMenu.addCommand(cmd);
        panelCmds.push_back({p, &cmd});
    }
    auto syncWindowMenu = [&panelCmds] {
        for (const PanelCommand& pc : panelCmds) {
            pc.cmd->setChecked(pc.panel->isOpen());
            pc.cmd->setEnabled(pc.panel->closable() || !pc.panel->isOpen());
        }
    };
    for (const PanelCommand& pc : panelCmds) {
        wb::DockPanel* p = pc.panel;
        pc.cmd->onTriggered([&space, &syncWindowMenu, p, cmd = pc.cmd] {
            if (cmd->checked())
                space.showPanel(*p);
            else
                space.closePanel(*p);
            syncWindowMenu();
        });
        p->onClosed(syncWindowMenu).onOpened(syncWindowMenu);
    }
    // Dock To... for the active panel: the pick mode (move into any window, click a target).
    wb::Command& dockToCmd = reg.add("window.dock-to", "&Dock To...");
    dockToCmd.onTriggered([&space] {
        if (wb::DockPanel* p = space.activePanel()) space.beginDockTo(*p);
    });
    windowMenu.addSeparator();
    windowMenu.addCommand(dockToCmd);
    space.onLayoutChanged([&] {
        syncWindowMenu();
        const wb::DockPanel* m = space.maximized();
        const std::string max = m ? ", " + m->title() + " maximised" : "";
        layoutInfo.setText("Layout: " + std::to_string(space.frames().size()) +
                           " floating frame(s)" + max);
    });

    // Layouts: the starting one (Reset), and the saved text (a file, or in memory for the smoke
    // run, which must not write the user's preferences).
    const std::string defaultLayout = space.saveLayout();
    std::string savedLayout;
    saveLayoutCmd.onTriggered([&] {
        savedLayout = space.saveLayout();
        if (smoke) return;
        const std::string path = layoutPath();
        if (!path.empty() && SDL_SaveFile(path.c_str(), savedLayout.data(), savedLayout.size()))
            wb::notify(win, "Layout saved to " + path + ".", {.kind = wb::ToastKind::Success});
        else
            wb::notify(win, "The layout could not be saved.", {.kind = wb::ToastKind::Error});
    });
    loadLayoutCmd.onTriggered([&] {
        std::optional<std::string> text;
        if (smoke) {
            if (!savedLayout.empty()) text = savedLayout;
        } else if (const std::string path = layoutPath(); !path.empty()) {
            text = loadText(path);
        }
        if (!text) {
            wb::notify(win, "No saved layout.", {.kind = wb::ToastKind::Info});
            return;
        }
        std::vector<wb::DockParseError> errors;
        if (space.restoreLayout(*text, &errors)) {
            say("Layout loaded");
        } else {
            const std::string first =
                errors.empty() ? std::string("unreadable")
                               : "line " + std::to_string(errors.front().line) + ": " +
                                     errors.front().message;
            wb::notify(win, "The saved layout was refused (" + first + ").",
                       {.kind = wb::ToastKind::Error});
        }
    });
    resetLayoutCmd.onTriggered([&] {
        space.restoreLayout(defaultLayout);
        say("Layout reset");
    });

    // The text field's context menu (right click, the Menu key or Shift+F10 on it).
    auto& fieldMenu = win.overlay().add<wb::Menu>();
    fieldMenu.addAction("Select &All", [&field] { field.selectAll(); });
    fieldMenu.addAction("&Clear", [&field] { field.setText(""); });
    fieldMenu.addSeparator();
    fieldMenu.addCommand(undoCmd);
    fieldMenu.addCommand(redoCmd);
    field.setContextMenu(&fieldMenu);

    // Objects: New adds one to the Hierarchy through the undo stack.
    std::vector<wb::ItemKey> objects;
    int nextObject = 1;
    newCmd.onTriggered([&] {
        std::string name = "GameObject " + std::to_string(nextObject++);
        history.push(
            "New " + name,
            [&objects, store, sceneRoot, name] { objects.push_back(store->add(sceneRoot, name)); },
            [&objects, store] {
                store->remove(objects.back());
                objects.pop_back();
            });
        say("Created " + name);
    });
    // Open... and Save As...: WidgetBox's file dialog over the desktop file system. The smoke run
    // swaps in an in-memory project, so it never lists the user's folders. The example reads and
    // writes no scenes: a toast names the chosen path.
    std::shared_ptr<wb::FileSystem> files;
    if (smoke) {
        auto memory = std::make_shared<wb::MemoryFileSystem>();
        memory->addFile("/project/scenes/main.scene", 4096)
            .addFile("/project/scenes/level2.scene", 8192)
            .addFile("/project/textures/stone.png", 65536)
            .addFile("/project/readme.txt", 120)
            .setPlaces({{"Project", "/project"}});
        files = memory;
    } else {
        files = app.fileSystem();
    }
    std::string sceneFolder = smoke ? "/project" : "";  // empty: the first place (home)
    std::optional<wb::FileDialogResult> lastFileResult;  // read by the smoke run
    std::string lastToast;                               // read by the smoke run
    auto toast = [&win, &lastToast](std::string text, wb::ToastKind kind) {
        lastToast = text;
        wb::notify(win, std::move(text), {.kind = kind});
    };
    auto showFileDialog = [&](wb::FileDialogMode mode) {
        const bool save = mode == wb::FileDialogMode::Save;
        wb::FileDialogOptions options;
        options.title = save ? "Save Scene As" : "Open Scene";
        options.mode = mode;
        options.startDirectory = sceneFolder;
        options.filters = {{"Scenes", {"*.scene"}}, {"All files", {}}};
        if (save) {
            options.defaultName = "Untitled";
            options.defaultExtension = ".scene";
        }
        return wb::openFileDialog(
            win, files, std::move(options),
            [&lastFileResult, &sceneFolder, &toast, &say, save](const wb::FileDialogResult& r) {
                lastFileResult = r;
                if (!r.accepted || r.paths.empty()) {
                    say(save ? "Save As cancelled" : "Open cancelled");
                    return;
                }
                sceneFolder = r.directory;
                toast((save ? "Saved as " : "Opened ") + r.paths.front() + " (pretend).",
                      wb::ToastKind::Info);
            });
    };
    // The Transform form reports each committed edit on the status line.
    struct NamedField {
        wb::NumberField* field;
        const char* name;
    };
    for (const NamedField& nf : {NamedField{&posX, "Position X"}, NamedField{&posY, "Position Y"},
                                 NamedField{&posZ, "Position Z"}, NamedField{&rotation, "Rotation"}})
        nf.field->onEditEnded([&say, nf](bool committed) {
            if (committed) say(std::string(nf.name) + " = " + nf.field->text());
        });
    tint.onEditEnded([&say, &tint](bool committed) {
        if (committed) say("Tint = " + wb::formatHexColor(tint.color(), true));
    });
    layer.onCommit([&say](const std::string& text) { say("Layer = " + text); });

    openCmd.onTriggered([&showFileDialog] { showFileDialog(wb::FileDialogMode::Open); });
    saveAsCmd.onTriggered([&showFileDialog] { showFileDialog(wb::FileDialogMode::Save); });
    for (const char* name : {"scene.level", "player.prefab", "materials.wbtheme"})
        recent.addAction(name, [&win, file = std::string(name)] {
            wb::notify(win, "Opened " + file + " (pretend).", {.kind = wb::ToastKind::Info});
        });
    saveCmd.onTriggered([&win, &history, &say] {
        history.setClean();
        say("Saved");
        wb::notify(win, "Saved.", {.kind = wb::ToastKind::Success});
    });
    quitCmd.onTriggered([&app, &win] {
        wb::showMessage(win, "Quit", "Quit the editor shell?",
                        {{"Quit", wb::Dialog::Accepted}, {"Cancel", wb::Dialog::Rejected}},
                        [&app](int result) {
                            if (result == wb::Dialog::Accepted) app.quit();
                        });
    });

    // The smoke test (WIDGETBOX_APP_SMOKE_ITERATIONS) drives the example before its headless
    // frames, through queued input events where the wiring matters: Alt+V with the text field
    // focused, a right press on the field, a drag of a dock splitter handle and a click on the
    // Save tool button; then New twice, Undo, Redo, the toolbar toggle and a theme through the
    // commands. Then docking by real input: Console's tab onto the Scene stack's centre,
    // Inspector onto the Project stack's left zone, Game floated over the menu bar, its frame
    // moved by its strip and Game docked back onto the Scene stack's bar, a tab double-clicked
    // twice, Escape in the middle of a drag; the Window menu; Save, Reset and Load Layout; OS
    // windows (Inspector torn off, dragged back from its window, torn off again, the layout saved,
    // its window closed, the layout loaded, Dock To..., Escape in a tear-off drag; the layout stays
    // in memory); the toolbar's overflow menu from the keyboard. Then, with the layout reset, the
    // Transform form and the file dialogs by real input: the Rotation label dragged, Escape in a
    // scrub of Position X, an expression typed into Position Y, "pl" typed into Layer and chosen
    // with Down and Enter, the Tint popup's colour area pressed and the edit cancelled with
    // Escape, Open... into a folder and onto a file, Save As... with a typed name, Open...
    // cancelled with Escape, and the dialog resized by its corner (all over the in-memory file
    // system). Last Quit (the confirmation dialog stays open for the frames). A failed check
    // returns 1.
    //
    // On purpose, the menu items' commands (View, Window, the layout commands, Quit) run through
    // Command::trigger() rather than menu input: a menu item and its command share one path, and
    // the menu wiring is covered by Alt+V and the context menu above. The pointer positions
    // assume the default 1100 x 720 window and the editor density; each step's failure message
    // names it.
    if (smoke) {
        bool ok = true;
        auto check = [&ok](bool pass, const char* what) {
            if (!pass) std::fprintf(stderr, "editor_shell smoke: %s\n", what);
            ok = ok && pass;
        };
        // Queued positions are platform logical units: layout units times the UI zoom. A Down
        // counts as a single click unless `clicks` says otherwise (the queued events share one
        // instant, so the window would count nearby presses as double clicks).
        auto pointer = [&](wb::PointerAction a, wb::Vec2 p, int button, int clicks = 0) {
            const float z = ctx.userScale();
            wb::PointerEvent e{a, wb::PointerType::Mouse, {p.x * z, p.y * z}, button};
            e.clicks = a == wb::PointerAction::Down ? (clicks > 0 ? clicks : 1) : 0;
            ctx.queueEvent(win.id(), e);
            ctx.update(0);
        };
        auto press = [&](wb::Vec2 p, int button) {
            pointer(wb::PointerAction::Down, p, button);
            pointer(wb::PointerAction::Up, p, button);
        };
        auto sendKey = [&](wb::Key k, wb::Modifiers m) {
            ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
            ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
            ctx.update(0);
        };
        auto centre = [](wb::Rect b) { return wb::Vec2{b.x + b.w / 2, b.y + b.h / 2}; };
        auto centreOf = [&centre](const wb::Widget& w) { return centre(w.bounds()); };
        auto stackOf = [](const wb::DockPanel& p) {
            return dynamic_cast<wb::DockStack*>(p.parent());
        };
        // A stack's content: its bounds below its tab bar.
        auto content = [](const wb::DockStack& s) {
            const wb::Rect b = s.bounds();
            const wb::Rect tb = s.bar().bounds();
            const float top = tb.y + tb.h;
            return wb::Rect{b.x, top, b.w, b.y + b.h - top};
        };
        // A point on the empty part of a stack's tab strip (after its last tab).
        auto stripSpot = [](const wb::DockStack& s) {
            const wb::Rect strip = s.bar().stripRect();
            const wb::Rect last = s.bar().tabRect(s.bar().count() - 1);
            const float right = last.x + last.w;
            return wb::Vec2{right + (strip.x + strip.w - right) / 2, strip.y + strip.h / 2};
        };
        // Presses p's tab and drags it 40 below its bar: a dock drag starts.
        auto startTabDrag = [&](const wb::DockPanel& p) {
            wb::DockStack* s = stackOf(p);
            if (!s) return false;
            const wb::Vec2 c = centre(s->bar().tabRect(s->indexOfPage(p)));
            pointer(wb::PointerAction::Down, c, 0);
            pointer(wb::PointerAction::Move, {c.x, c.y + 40}, 0);
            return ctx.dragActive();
        };
        auto dropAt = [&](wb::Vec2 p) {
            pointer(wb::PointerAction::Move, p, 0);
            pointer(wb::PointerAction::Up, p, 0);
        };
        // Double-clicks p's tab: two presses, the second counted as a double click.
        auto doubleClickTab = [&](const wb::DockPanel& p) {
            wb::DockStack* s = stackOf(p);
            if (!s) return false;
            const wb::Vec2 tab = centre(s->bar().tabRect(s->indexOfPage(p)));
            pointer(wb::PointerAction::Down, tab, 0, 1);
            pointer(wb::PointerAction::Up, tab, 0);
            pointer(wb::PointerAction::Down, tab, 0, 2);
            pointer(wb::PointerAction::Up, tab, 0);
            ctx.update(0);
            return true;
        };
        ctx.update(0);

        // Alt+V with the text field focused opens View from the keyboard (mnemonics are off in
        // Apple modifier mode, so there it must not open); Escape closes it and focus returns.
        field.focus();
        sendKey(wb::Key::V, {.alt = true});
        if (ctx.appleModifiers())
            check(!viewMenu.isOpen(), "Alt+V opened the View menu in Apple modifier mode");
        else
            check(viewMenu.isOpen(),
                  "Alt+V with the text field focused did not open the View menu");
        sendKey(wb::Key::Escape, {});
        check(!viewMenu.isOpen() && field.hasFocus(),
              "Escape did not close View back to the field");

        // A right press on the field opens its context menu.
        press(centreOf(field), 2);
        check(fieldMenu.isOpen(), "a right press on the text field did not open its context menu");
        sendKey(wb::Key::Escape, {});
        check(!fieldMenu.isOpen(), "Escape did not close the context menu");

        // Dragging the dock splitter handle right of the Hierarchy 40 to the right widens it,
        // and the layout's weights follow.
        if (wb::DockStack* hs = stackOf(hierarchy);
            hs && dynamic_cast<wb::Splitter*>(hs->parent())) {
            auto& split = static_cast<wb::Splitter&>(*hs->parent());
            const std::string weightsBefore = space.saveLayout();
            const wb::Rect hb = hs->bounds();
            const float before = hb.w;
            const wb::Vec2 handle{hb.x + hb.w + split.handleThickness() / 2, hb.y + hb.h / 2};
            pointer(wb::PointerAction::Down, handle, 0);
            pointer(wb::PointerAction::Move, {handle.x + 40, handle.y}, 0);
            pointer(wb::PointerAction::Up, {handle.x + 40, handle.y}, 0);
            ctx.update(0);
            check(hs->bounds().w > before + 30,
                  "dragging the dock splitter handle did not resize the panes");
            check(space.saveLayout() != weightsBefore,
                  "dragging the dock splitter handle did not change the weights");
        } else {
            check(false, "the Hierarchy is not in a dock splitter");
        }

        // Commands: New twice, Undo, Redo.
        newCmd.trigger();
        newCmd.trigger();
        undoCmd.trigger();
        check(objects.size() == 1 && store->childCount(sceneRoot) == 4,
              "Undo did not remove the second object");
        redoCmd.trigger();
        check(objects.size() == 2 && undoCmd.enabled() && !redoCmd.enabled(),
              "Redo did not restore the object");

        // A click on the Save tool button saves (a toast) and marks the history clean.
        ctx.update(0);
        check(!saveButton.visibleBounds().empty(),
              "the Save tool button does not fit its narrow panel");
        press(centreOf(saveButton), 0);
        check(history.isClean(), "clicking the Save tool button did not save");

        toolbarCmd.trigger();
        check(!toolHost.visible(), "Show Toolbar did not hide the toolbar");
        toolbarCmd.trigger();
        wb::Command* light = reg.find("view.theme.light");
        wb::Command* editorDark = reg.find("view.theme.editor-dark");
        check(light && editorDark, "the theme commands are missing");
        if (light && editorDark) {
            light->trigger();
            check(&ctx.theme() == wb::themes::light().get(), "the Light theme was not applied");
            editorDark->trigger();
            check(!light->checked() && &ctx.theme() == wb::themes::editorDark().get(),
                  "the theme radio group did not switch back to Editor Dark");
        }
        ctx.update(0);

        // Console's tab onto the Scene stack's centre (off its markers): tabbed there.
        if (wb::DockStack* ss = stackOf(scene); ss && startTabDrag(console)) {
            const wb::Vec2 c = centre(content(*ss));
            dropAt({c.x + 30, c.y + 30});
            check(stackOf(console) == stackOf(scene) && stackOf(scene)->currentPanel() == &console,
                  "dropping Console on the Scene stack's centre did not tab it there");
        } else {
            check(false, "dragging Console's tab did not start a dock drag");
        }
        ctx.update(0);

        // Inspector onto the Project stack's left zone: split beside it.
        if (wb::DockStack* ps = stackOf(project); ps && startTabDrag(inspector)) {
            const wb::Rect c = content(*ps);
            dropAt({c.x + c.w * 0.1f, c.y + c.h * 0.6f});
            ctx.update(0);
            wb::DockStack* is = stackOf(inspector);
            ps = stackOf(project);
            check(is && ps && is != ps && is->parent() == ps->parent() &&
                      is->bounds().x + is->bounds().w <= ps->bounds().x + 1,
                  "dropping Inspector on the Project stack's left zone did not split it there");
        } else {
            check(false, "dragging Inspector's tab did not start a dock drag");
        }
        ctx.update(0);

        // Game out over the menu bar: no target there, so it floats in a frame.
        if (startTabDrag(game)) {
            dropAt(centreOf(bar));
            ctx.update(0);
            check(game.isFloating() && space.frames().size() == 1,
                  "dropping Game over the menu bar did not float it");
        } else {
            check(false, "dragging Game's tab did not start a dock drag");
        }
        ctx.update(0);

        // The frame's empty tab strip moves it.
        if (space.frames().size() == 1 && stackOf(game)) {
            wb::DockFrame& frame = *space.frames().front();
            const wb::Rect before = frame.frameRect();
            const wb::Vec2 grab = stripSpot(*stackOf(game));
            pointer(wb::PointerAction::Down, grab, 0);
            pointer(wb::PointerAction::Move, {grab.x + 40, grab.y + 60}, 0);
            pointer(wb::PointerAction::Move, {grab.x + 80, grab.y + 200}, 0);
            pointer(wb::PointerAction::Up, {grab.x + 80, grab.y + 200}, 0);
            ctx.update(0);
            const wb::Rect after = frame.frameRect();
            check(space.frames().size() == 1 && after.x == before.x + 80 &&
                      after.y == before.y + 200,
                  "dragging the frame's strip did not move it");
        }
        ctx.update(0);

        // Game's tab back onto the Scene stack's bar: docked there, the frame gone.
        if (wb::DockStack* ss = stackOf(scene); ss && game.isFloating() && startTabDrag(game)) {
            const wb::Vec2 target = stripSpot(*ss);
            const wb::Rect fr =
                space.frames().empty() ? wb::Rect{} : space.frames().front()->frameRect();
            check(!fr.contains(target), "the frame covers the Scene stack's tab bar");
            dropAt(target);
            ctx.update(0);
            check(stackOf(game) == stackOf(scene) && !game.isFloating() && space.frames().empty(),
                  "dropping Game on the Scene stack's bar did not dock it back");
        } else {
            check(false, "dragging Game's tab out of its frame did not start a dock drag");
        }
        ctx.update(0);

        // A double click on a tab maximises its panel; another restores the layout.
        if (doubleClickTab(scene))
            check(space.maximized() == &scene && !stackOf(hierarchy),
                  "a double click on the Scene tab did not maximise it");
        if (doubleClickTab(scene))
            check(space.maximized() == nullptr && stackOf(hierarchy) != nullptr,
                  "a second double click on the Scene tab did not restore the layout");
        ctx.update(0);

        // Escape in the middle of a drag of the current Scene tab (a press on another tab would
        // select it) cancels it: the layout stays as it was.
        {
            const std::string before = space.saveLayout();
            if (wb::DockStack* hs = stackOf(hierarchy); hs && startTabDrag(scene)) {
                pointer(wb::PointerAction::Move, centre(content(*hs)), 0);
                sendKey(wb::Key::Escape, {});
                check(!ctx.dragActive(), "Escape did not end the dock drag");
                pointer(wb::PointerAction::Up, centre(content(*hs)), 0);
                ctx.update(0);
                check(space.saveLayout() == before && !scene.isFloating(),
                      "Escape in the middle of a dock drag changed the layout");
            } else {
                check(false, "dragging Scene's tab did not start a dock drag");
            }
        }

        // The Window menu: unchecking Hierarchy closes it, checking it shows it again; Scene
        // cannot be closed.
        if (wb::Command* hc = reg.find("window.hierarchy"); hc && reg.find("window.scene")) {
            hc->trigger();
            ctx.update(0);
            check(!hierarchy.isOpen() && !hc->checked(), "Window > Hierarchy did not close it");
            hc->trigger();
            ctx.update(0);
            check(hierarchy.isOpen() && hc->checked(), "Window > Hierarchy did not show it again");
            check(!reg.find("window.scene")->enabled(),
                  "Window > Scene is enabled although Scene cannot close");
        } else {
            check(false, "the Window menu's commands are missing");
        }

        // Save Layout, Reset Layout, Load Layout: the loaded layout is the saved one.
        saveLayoutCmd.trigger();
        const std::string saved = savedLayout;
        resetLayoutCmd.trigger();
        ctx.update(0);
        check(space.saveLayout() == defaultLayout && space.saveLayout() != saved,
              "Reset Layout did not restore the starting layout");
        loadLayoutCmd.trigger();
        ctx.update(0);
        check(!saved.empty() && space.saveLayout() == saved,
              "Load Layout did not restore the saved layout");

        // OS windows (offscreen knows window positions; a window shows after its first frame,
        // and offscreen re-centres a window when it shows, so positions are read back with
        // windowOrigin rather than assumed). Inspector is torn off into an OS window by a drag
        // out of the main window, dragged back onto the Scene stack from that window, torn off
        // again, the layout saved, the window closed (its panel closes), the layout loaded (the
        // window is back), Dock To... clicked onto the Project stack, and Escape pressed in the
        // middle of a tear-off drag.
        {
            wb::PlatformBackend* plat = ctx.platform();
            // Frames until every window shows (at most a few).
            auto showWindows = [&] {
                for (int i = 0; i < 4; ++i) app.iterate(false);
                ctx.update(0);
            };
            // How many windows other than the main one are open (preview windows included).
            auto otherWindows = [&] {
                std::size_t n = 0;
                for (wb::Window* w : ctx.windows())
                    if (w != &win) ++n;
                return n;
            };
            auto previewShown = [&] {
                for (wb::Window* w : ctx.windows())
                    if (w->kind() == wb::WindowKind::Preview) return true;
                return false;
            };
            // Window w's layout point p in the desktop space, and back.
            auto toDesktop = [&](const wb::Window& w, wb::Vec2 p) -> std::optional<wb::Vec2> {
                const std::optional<wb::Vec2> o = plat->windowOrigin(w.id());
                if (!o) return std::nullopt;
                const float k = ctx.userScale() * plat->windowScale(w.id());
                return wb::Vec2{o->x + p.x * k, o->y + p.y * k};
            };
            // Queues a mouse event in window w at the desktop point d.
            auto pointerAt = [&](wb::Window& w, wb::PointerAction a, wb::Vec2 d) {
                const wb::Vec2 o = plat->windowOrigin(w.id()).value_or(wb::Vec2{});
                const float s = plat->windowScale(w.id());
                wb::PointerEvent e{a, wb::PointerType::Mouse, {(d.x - o.x) / s, (d.y - o.y) / s},
                                   0};
                e.clicks = a == wb::PointerAction::Down ? 1 : 0;
                ctx.queueEvent(w.id(), e);
                ctx.update(0);
            };
            auto overlayHas = [](wb::Window& w, std::string_view type) {
                for (const auto& c : w.overlay().children())
                    if (c->typeName() == type) return true;
                return false;
            };
            // A point right of the main window, outside every window.
            const wb::Vec2 outside{win.size().w / ctx.userScale() + 300, 200};
            // Inspector's tab dragged out of the main window: an OS window takes it.
            auto tearOff = [&] {
                if (!startTabDrag(inspector)) return false;
                pointer(wb::PointerAction::Move, outside, 0);
                check(previewShown(),
                      "a tear-off drag outside the window showed no preview window");
                pointer(wb::PointerAction::Up, outside, 0);
                ctx.update(0);
                return true;
            };
            showWindows();
            check(plat->windowOrigin(win.id()).has_value(),
                  "the main window reports no position under offscreen");

            if (tearOff()) {
                check(space.floatWindows().size() == 1 && otherWindows() == 1 &&
                          inspector.window() == space.floatWindows().front() &&
                          inspector.window() != &win,
                      "dragging Inspector out of the main window did not tear it off");
            } else {
                check(false, "dragging Inspector's tab did not start a dock drag");
            }
            showWindows();

            // Its tab, from its window, onto the Scene stack: re-docked, the window gone.
            wb::Window* fw = space.floatWindows().empty() ? nullptr : space.floatWindows().front();
            const std::optional<wb::Vec2> fo = fw ? plat->windowOrigin(fw->id()) : std::nullopt;
            check(fo.has_value(), "the torn-off window reports no position once shown");
            if (fw && fo && stackOf(inspector) && stackOf(scene)) {
                // A point of the Scene stack's content that the float window does not cover.
                const float fs = plat->windowScale(fw->id());
                const wb::Rect fr{fo->x, fo->y, fw->size().w * fs, fw->size().h * fs};
                const wb::Rect sc = content(*stackOf(scene));
                std::optional<wb::Vec2> target;
                for (float fy : {0.5f, 0.2f, 0.8f})
                    for (float fx : {0.5f, 0.2f, 0.8f}) {
                        const auto d = toDesktop(win, {sc.x + sc.w * fx, sc.y + sc.h * fy});
                        if (!target && d && !fr.contains(*d)) target = d;
                    }
                check(target.has_value(), "the torn-off window covers the whole Scene stack");
                wb::DockStack& is = *stackOf(inspector);
                const auto tab =
                    toDesktop(*fw, centre(is.bar().tabRect(is.indexOfPage(inspector))));
                if (target && tab) {
                    pointerAt(*fw, wb::PointerAction::Down, *tab);
                    pointerAt(*fw, wb::PointerAction::Move, {tab->x, tab->y + 40});
                    check(ctx.dragActive(),
                          "dragging Inspector's tab in its window started no drag");
                    pointerAt(*fw, wb::PointerAction::Move, *target);
                    check(overlayHas(win, "DockDropOverlay"),
                          "dragging Inspector over the Scene stack showed no drop preview there");
                    pointerAt(*fw, wb::PointerAction::Up, *target);
                    ctx.update(0);
                    ctx.update(0);
                    check(inspector.window() == &win && space.floatWindows().empty() &&
                              otherWindows() == 0,
                          "dropping Inspector on the Scene stack from its window did not dock it");
                }
            }
            ctx.update(0);

            // Torn off again; Save Layout; closing its window closes Inspector (ClosePanels);
            // Load Layout brings the window back with Inspector.
            if (tearOff()) {
                showWindows();
                saveLayoutCmd.trigger();
                check(savedLayout.find(" os") != std::string::npos,
                      "Save Layout did not write the OS window");
                wb::Window* w =
                    space.floatWindows().empty() ? nullptr : space.floatWindows().front();
                check(w && w->requestClose(), "the torn-off window has no close handler");
                ctx.update(0);
                ctx.update(0);
                check(!inspector.isOpen() && space.floatWindows().empty() && otherWindows() == 0,
                      "closing the torn-off window did not close Inspector");
                loadLayoutCmd.trigger();
                ctx.update(0);
                check(inspector.isOpen() && space.floatWindows().size() == 1 &&
                          inspector.window() == space.floatWindows().front(),
                      "Load Layout did not bring back Inspector's OS window");
            } else {
                check(false, "dragging Inspector's tab did not start a second tear-off");
            }
            ctx.update(0);

            // Window > Dock To... for the active panel, then a click on the Project stack.
            inspector.activate();
            ctx.update(0);
            wb::Command* dockTo = reg.find("window.dock-to");
            check(dockTo != nullptr, "the Window menu has no Dock To...");
            if (dockTo && stackOf(project)) {
                dockTo->trigger();
                check(ctx.dragSticky(), "Dock To... did not start the pick mode");
                const wb::Vec2 c = centre(content(*stackOf(project)));
                pointer(wb::PointerAction::Move, c, 0);
                press(c, 0);
                ctx.update(0);
                ctx.update(0);
                check(!ctx.dragActive() && inspector.window() == &win &&
                          stackOf(inspector) == stackOf(project) && space.floatWindows().empty() &&
                          otherWindows() == 0,
                      "Dock To... and a click on the Project stack did not dock Inspector there");
            }
            ctx.update(0);

            // Escape in the middle of a tear-off drag: no window is left but the main one.
            {
                const std::string before = space.saveLayout();
                if (startTabDrag(inspector)) {
                    pointer(wb::PointerAction::Move, outside, 0);
                    sendKey(wb::Key::Escape, {});
                    pointer(wb::PointerAction::Up, outside, 0);
                    ctx.update(0);
                    ctx.update(0);
                    check(!ctx.dragActive() && otherWindows() == 0 &&
                              space.saveLayout() == before,
                          "Escape in the middle of a tear-off drag left a window or changed the "
                          "layout");
                } else {
                    check(false, "dragging Inspector's tab did not start a third dock drag");
                }
            }
        }

        // The toolbar's overflow menu from the keyboard: focus its button, Enter opens the
        // menu on its first item (Undo), Enter triggers it.
        ctx.update(0);
        wb::ToolbarOverflow* more = toolbar.overflowButton();
        check(more && more->visible() && !toolbar.overflowItems().empty(),
              "the toolbar in its narrow panel shows no overflow button");
        if (more && more->visible()) {
            int undone = 0;
            wb::ScopedConnection watch = undoCmd.triggered.connect([&undone] { ++undone; });
            more->focus();
            sendKey(wb::Key::Enter, {});
            wb::Menu* menu = toolbar.overflowMenu();
            check(menu && menu->isOpen(), "Enter on the overflow button did not open its menu");
            sendKey(wb::Key::Enter, {});
            check(undone == 1 && !(menu && menu->isOpen()),
                  "Enter in the overflow menu did not trigger Undo");
        }

        // The Transform form and the file dialogs, with the Inspector back on the right.
        resetLayoutCmd.trigger();
        inspector.activate();
        ctx.update(0);
        ctx.update(0);
        auto type = [&](std::string text) {
            ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(text)});
            ctx.update(0);
        };
        // Counts a widget's editEnded(true) and editEnded(false).
        struct Ends {
            int committed = 0, cancelled = 0;
        };
        auto watchEnds = [](auto& w, Ends& ends) {
            return wb::ScopedConnection(w.editEnded.connect(
                [&ends](bool c) { ++(c ? ends.committed : ends.cancelled); }));
        };
        check(!rotation.visibleBounds().empty() && !tint.visibleBounds().empty(),
              "the Transform form is not shown after Reset Layout");

        // Dragging the Rotation label 40 to the right scrubs the field up: one committed session.
        {
            Ends ends;
            const wb::ScopedConnection watch = watchEnds(rotation, ends);
            wb::Widget* rotationLabel = nullptr;
            for (const auto& c : form.children())
                if (auto* l = dynamic_cast<wb::DragLabel*>(c.get())) rotationLabel = l;
            const double before = rotation.value();
            if (rotationLabel) {
                const wb::Vec2 at = centreOf(*rotationLabel);
                pointer(wb::PointerAction::Down, at, 0);
                pointer(wb::PointerAction::Move, {at.x + 20, at.y}, 0);
                pointer(wb::PointerAction::Move, {at.x + 40, at.y}, 0);
                pointer(wb::PointerAction::Up, {at.x + 40, at.y}, 0);
            }
            check(rotationLabel && rotation.value() > before && ends.committed == 1 &&
                      ends.cancelled == 0,
                  "dragging the Rotation label did not raise the rotation in one session");
        }

        // Escape in the middle of a scrub of Position X restores its value.
        {
            Ends ends;
            const wb::ScopedConnection watch = watchEnds(posX, ends);
            const double before = posX.value();
            const wb::Vec2 at = centreOf(posX);
            pointer(wb::PointerAction::Down, at, 0);
            pointer(wb::PointerAction::Move, {at.x + 30, at.y}, 0);
            const bool moved = posX.value() != before;
            sendKey(wb::Key::Escape, {});
            pointer(wb::PointerAction::Up, {at.x + 30, at.y}, 0);
            check(moved && posX.value() == before && ends.cancelled == 1 && ends.committed == 0,
                  "Escape during a scrub of Position X did not restore it");
        }

        // A click on Position Y selects its number for typing; 2*8 and Enter give 16.
        press(centreOf(posY), 0);
        check(posY.hasFocus(), "a click on Position Y did not focus it");
        type("2*8");
        sendKey(wb::Key::Enter, {});
        check(posY.value() == 16, "typing 2*8 and Enter into Position Y did not give 16");

        // "pl" typed into Layer filters its list to Player; Down highlights it, Enter chooses it.
        {
            int chosen = -1;
            const wb::ScopedConnection watch =
                layer.itemChosen.connect([&chosen](int i) { chosen = i; });
            press(centreOf(layer), 0);
            check(layer.hasFocus() && !layer.isOpen(), "a click on Layer did not focus it");
            layer.selectAll();
            type("pl");
            check(layer.isOpen() && layer.shownItems() == std::vector<int>{2},
                  "typing pl into Layer did not show Player alone");
            sendKey(wb::Key::Down, {});
            check(layer.highlighted() == 2, "Down in Layer's list did not highlight Player");
            sendKey(wb::Key::Enter, {});
            check(!layer.isOpen() && chosen == 2 && layer.text() == "Player" &&
                      layer.currentIndex() == 2,
                  "Enter in Layer's list did not choose Player");
        }

        // The Tint popup: a press in the colour area's top-right corner gives full saturation
        // and value; Escape closes the popup and restores the tint.
        {
            const wb::ColorF before = tint.color();
            press(centreOf(tint), 0);
            ctx.update(0);
            wb::ColorPicker* picker = tint.picker();
            check(tint.isOpen() && picker, "a click on Tint did not open its picker");
            if (tint.isOpen() && picker) {
                const wb::Rect a = picker->areaRect();
                press({a.x + a.w - 0.25f, a.y + 0.25f}, 0);
                const wb::Hsv hsv = wb::toHsv(tint.color());
                check(hsv.s > 0.99f && hsv.v > 0.99f,
                      "a press in the colour area's top-right did not give s 1 and v 1");
                sendKey(wb::Key::Escape, {});
                check(!tint.isOpen() && tint.color() == before,
                      "Escape in the Tint popup did not restore the tint");
            }
        }
        ctx.update(0);

        // The file dialog that is open (null when none).
        auto openDialog = [&]() -> wb::FileDialog* {
            for (const auto& c : win.overlay().children())
                if (auto* d = dynamic_cast<wb::FileDialog*>(c.get()); d && d->isOpen()) return d;
            return nullptr;
        };
        // The centre of the shown entry named `name` in d's table.
        auto entryAt = [](wb::FileDialog& d, std::string_view name) -> std::optional<wb::Vec2> {
            const auto& e = d.entries();
            for (std::size_t i = 0; i < e.size(); ++i)
                if (e[i].name == name) {
                    const wb::Rect r = d.table().body().itemRect(i);
                    return wb::Vec2{r.x + r.w / 2, r.y + r.h / 2};
                }
            return std::nullopt;
        };
        auto doubleClick = [&](wb::Vec2 p) {
            pointer(wb::PointerAction::Down, p, 0, 1);
            pointer(wb::PointerAction::Up, p, 0);
            pointer(wb::PointerAction::Down, p, 0, 2);
            pointer(wb::PointerAction::Up, p, 0);
            ctx.update(0);
        };

        // File > Open...: a double click on a folder enters it, one on a file opens it.
        openCmd.trigger();
        ctx.update(0);
        if (wb::FileDialog* d = openDialog()) {
            if (const auto folder = entryAt(*d, "scenes")) doubleClick(*folder);
            check(d->directory() == "/project/scenes",
                  "a double click on the scenes folder did not enter it");
            if (const auto file = entryAt(*d, "main.scene")) doubleClick(*file);
            ctx.update(0);
            check(!openDialog() && lastFileResult && lastFileResult->accepted &&
                      lastToast.find("/project/scenes/main.scene") != std::string::npos,
                  "a double click on main.scene did not open it with a toast naming it");
        } else {
            check(false, "File > Open... showed no file dialog");
        }
        ctx.update(0);

        // Save As...: a typed name and Enter save it with the .scene extension.
        lastFileResult.reset();
        saveAsCmd.trigger();
        ctx.update(0);
        if (wb::FileDialog* d = openDialog()) {
            press(centreOf(d->nameField()), 0);
            d->nameField().selectAll();
            type("level3");
            sendKey(wb::Key::Enter, {});
            ctx.update(0);
            check(!openDialog() && lastFileResult && lastFileResult->accepted &&
                      lastFileResult->paths.size() == 1 &&
                      lastFileResult->paths.front().ends_with(".scene") &&
                      lastToast.find(lastFileResult->paths.front()) != std::string::npos,
                  "Save As with a typed name did not save a .scene path");
        } else {
            check(false, "File > Save As... showed no file dialog");
        }
        ctx.update(0);

        // Open... and Escape: cancelled.
        lastFileResult.reset();
        openCmd.trigger();
        ctx.update(0);
        check(openDialog() != nullptr, "File > Open... showed no file dialog a second time");
        sendKey(wb::Key::Escape, {});
        ctx.update(0);
        check(!openDialog() && lastFileResult && !lastFileResult->accepted,
              "Escape in the file dialog did not cancel it");
        ctx.update(0);

        // Open... again: dragging the card's bottom-right corner makes it larger.
        openCmd.trigger();
        ctx.update(0);
        if (wb::FileDialog* d = openDialog()) {
            const wb::Rect before = d->cardRect();
            const wb::Vec2 corner{before.x + before.w - 2, before.y + before.h - 2};
            pointer(wb::PointerAction::Move, corner, 0);
            pointer(wb::PointerAction::Down, corner, 0);
            pointer(wb::PointerAction::Move, {corner.x + 30, corner.y + 20}, 0);
            pointer(wb::PointerAction::Move, {corner.x + 60, corner.y + 40}, 0);
            pointer(wb::PointerAction::Up, {corner.x + 60, corner.y + 40}, 0);
            ctx.update(0);
            const wb::Rect after = d->cardRect();
            check(after.w > before.w + 30 && after.h > before.h + 20,
                  "dragging the file dialog's corner did not resize its card");
            sendKey(wb::Key::Escape, {});
            ctx.update(0);
            check(!openDialog(), "Escape did not close the resized file dialog");
        } else {
            check(false, "File > Open... showed no file dialog a third time");
        }
        ctx.update(0);

        quitCmd.trigger();
        if (!ok) return 1;
    }

    return app.run();
} catch (const std::exception& e) {
    std::fprintf(stderr, "editor_shell: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n",
                 e.what());
    return 1;
}
