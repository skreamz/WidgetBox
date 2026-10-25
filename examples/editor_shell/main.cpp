// Editor shell: the Layer 2a editor chrome around a Layer 2c-1 dock space in one window, at the
// editor density (themes::editorDark()).
//
// - A menu bar with mnemonics (Alt+F, Alt+E, Alt+V, Alt+W; F10 enters the bar): File (New, Open,
//   Save on Primary+S, a Recent submenu, Quit), Edit (Undo and Redo, bound to an UndoStack), View
//   (a checkable Show Toolbar, Save Layout, Load Layout, Reset Layout and a radio group of four
//   themes) and Window (a checkable item per panel: checked shows it, unchecked closes it).
// - A toolbar of the same commands, so menus, toolbar buttons and shortcuts share one state. It
//   sits in a narrow panel, so the commands that do not fit go to its overflow menu (the chevron
//   at its end, also reached with the arrow keys).
// - A DockSpace with Unity's default panels: Hierarchy (a TreeView) on the left, Scene and Game
//   tabbed in the centre, Project and Console tabbed below them, Inspector on the right.
//   Hierarchy and Inspector can be closed from their tabs (or the Window menu), Scene cannot.
//   Drag a tab onto a stack (its tab bar, its centre or one of its sides, or the markers) to
//   re-dock it, off every target to float it in a frame (drag the frame by its empty tab strip,
//   resize it by its edges), double-click a tab to maximise it, right-click a tab for its menu.
// - The Inspector holds a text field (with a context menu). The text field does not consume
//   Alt+V, so the View menu's mnemonic works with it focused (not in Apple modifier mode, where
//   menu mnemonics are off). Whether the platform also types the "v" into the field is unchecked
//   for SDL3 on Linux (see the "From Layer 2a" section of
//   docs/superpowers/notes/2026-10-21-layer1a-followups.md).
// - Save posts a success toast; Quit asks for confirmation in a modal dialog (showMessage).
// - Save Layout writes DockSpace::saveLayout()'s text to layout.wbdock in
//   SDL_GetPrefPath("WidgetBox", "editor_shell"); Load Layout restores it from there; Reset Layout
//   restores the layout the example started with.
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
#include <widgetbox/command.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/dialog.hpp>
#include <widgetbox/dock.hpp>
#include <widgetbox/event.hpp>
#include <widgetbox/geometry.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/splitter.hpp>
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
    auto& inspectorBody = inspector.add<wb::Column>();
    inspectorBody.setSpacing(6).setPadding({6, 6, 6, 6});
    inspectorBody.add<wb::Label>("Name (right-click for its context menu)");
    auto& field = inspectorBody.add<wb::TextField>();
    field.setPlaceholder("Alt+V opens the View menu (not on Apple)");
    auto& layoutInfo = inspectorBody.add<wb::Label>("");
    layoutInfo.setWrap(true);

    wb::DockPanel& project =
        space.addPanel("project", "Project", {"scene", wb::DockSide::Bottom, 0.3f});
    project.add<wb::Label>("Assets");

    wb::DockPanel& console =
        space.addPanel("console", "Console", {"project", wb::DockSide::Center});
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
    openCmd.onTriggered([&win] {
        wb::notify(win, "Open is not part of this example.", {.kind = wb::ToastKind::Info});
    });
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
    // twice, Escape in the middle of a drag; the Window menu; Save, Reset and Load Layout; the
    // toolbar's overflow menu from the keyboard. Last Quit (the confirmation dialog stays open
    // for the frames). A failed check returns 1.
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

        quitCmd.trigger();
        if (!ok) return 1;
    }

    return app.run();
} catch (const std::exception& e) {
    std::fprintf(stderr, "editor_shell: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n",
                 e.what());
    return 1;
}
