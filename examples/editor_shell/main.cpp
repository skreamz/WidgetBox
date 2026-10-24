// Editor shell: the Layer 2a editor chrome in one window, at the editor density
// (themes::editorDark()).
//
// - A menu bar with mnemonics (Alt+F, Alt+E, Alt+V; F10 enters the bar): File (New, Open, Save
//   on Primary+S, a Recent submenu, Quit), Edit (Undo and Redo, bound to an UndoStack) and View
//   (a checkable Show Toolbar and a radio group of four themes).
// - A toolbar of the same commands, so menus, toolbar buttons and shortcuts share one state.
// - A horizontal splitter of three panels (the side panels keep their width, the centre one
//   stretches), the centre one holding a text field (with a context menu) above a vertical
//   splitter. The text field does not consume Alt+V, so the View menu's mnemonic works with it
//   focused (not in Apple modifier mode, where menu mnemonics are off). Whether the platform
//   also types the "v" into the field is unchecked for SDL3 on Linux (see the "From Layer 2a"
//   section of docs/superpowers/notes/2026-10-21-layer1a-followups.md).
// - Save posts a success toast; Quit asks for confirmation in a modal dialog (showMessage).
//
// New adds a document to the left panel's list through the undo stack, so Undo and Redo (from
// the menu, the toolbar or Primary+Z / Primary+Shift+Z while the text field is not focused; the
// text field has its own undo) take it away and bring it back.
#include <cstdio>
#include <exception>
#include <memory>
#include <string>
#include <vector>

#include <SDL3/SDL_stdinc.h>

#include <widgetbox/app.hpp>
#include <widgetbox/command.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/dialog.hpp>
#include <widgetbox/event.hpp>
#include <widgetbox/geometry.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/splitter.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/toast.hpp>
#include <widgetbox/toolbar.hpp>
#include <widgetbox/undo.hpp>
#include <widgetbox/widgets.hpp>

namespace {

std::string sizesText(const wb::Splitter& s) {
    std::string out;
    for (float v : s.sizes()) {
        if (!out.empty()) out += " | ";
        out += std::to_string(static_cast<int>(v));
    }
    return out;
}

}  // namespace

int main() try {
    // Outlives the App: the Undo and Redo commands' handlers reach it until the Context goes.
    wb::UndoStack history;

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

    struct ThemeChoice {
        const char* id;
        const char* label;
        std::shared_ptr<const wb::Theme> (*theme)();
    };
    const ThemeChoice choices[] = {
        {"view.theme.dark", "&Dark", wb::themes::dark},
        {"view.theme.light", "&Light", wb::themes::light},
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

    // The page: menu bar, toolbar, the splitters, a status line.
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
    for (wb::Command* c : themeCmds) viewMenu.addCommand(*c);

    auto& toolbar = page.add<wb::Toolbar>();
    toolbar.addCommand(newCmd);
    toolbar.addCommand(openCmd);
    wb::ToolButton& saveButton = toolbar.addCommand(saveCmd);
    toolbar.addSeparator();
    toolbar.addCommand(undoCmd);
    toolbar.addCommand(redoCmd);
    toolbarCmd.onTriggered([&toolbar, &toolbarCmd] { toolbar.setVisible(toolbarCmd.checked()); });

    // Left panel, centre panel, right panel: the side panels keep their width as the window
    // resizes, the centre one (stretch 1) takes the change.
    auto& split = page.add<wb::Splitter>(wb::Orientation::Horizontal);
    split.layout().stretch = 1;

    auto& left = split.add<wb::Panel>();
    left.layout().preferred.w = 200;
    left.layout().minSize.w = 120;
    left.setSpacing(4);
    left.add<wb::Label>("Documents");
    auto& docList = left.add<wb::Label>("(none)");
    docList.setWrap(true);

    auto& centre = split.add<wb::Panel>();
    centre.layout().stretch = 1;
    centre.layout().minSize.w = 200;
    centre.setSpacing(6);
    centre.add<wb::Label>("Editor (right-click the field for its context menu)");
    auto& field = centre.add<wb::TextField>();
    field.setPlaceholder("Type here; Alt+V opens the View menu (not on Apple)");

    auto& inner = centre.add<wb::Splitter>(wb::Orientation::Vertical);
    inner.layout().stretch = 1;
    auto& canvas = inner.add<wb::Panel>();
    canvas.setTag("frame");
    canvas.layout().stretch = 1;
    canvas.add<wb::Label>("Viewport");
    auto& output = inner.add<wb::Panel>();
    output.setTag("frame");
    output.layout().preferred.h = 120;
    output.layout().minSize.h = 40;
    output.add<wb::Label>("Output");

    auto& right = split.add<wb::Panel>();
    right.layout().preferred.w = 220;
    right.layout().minSize.w = 120;
    right.setSpacing(4);
    right.add<wb::Label>("Inspector");
    auto& sizes = right.add<wb::Label>("");
    sizes.setWrap(true);
    split.sizesChanged.connect([&sizes, &split] { sizes.setText("Panes: " + sizesText(split)); });

    auto& status = page.add<wb::Label>("Ready");
    status.setTag("muted");

    // The text field's context menu (right click, the Menu key or Shift+F10 on it).
    auto& fieldMenu = win.overlay().add<wb::Menu>();
    fieldMenu.addAction("Select &All", [&field] { field.selectAll(); });
    fieldMenu.addAction("&Clear", [&field] { field.setText(""); });
    fieldMenu.addSeparator();
    fieldMenu.addCommand(undoCmd);
    fieldMenu.addCommand(redoCmd);
    field.setContextMenu(&fieldMenu);

    // Documents: New pushes onto the undo stack.
    std::vector<std::string> docs;
    auto showDocs = [&docList, &docs] {
        std::string text;
        for (const std::string& d : docs) text += (text.empty() ? "" : "\n") + d;
        docList.setText(text.empty() ? "(none)" : text);
    };
    int nextDoc = 1;
    newCmd.onTriggered([&] {
        std::string name = "Untitled " + std::to_string(nextDoc++);
        history.push(
            "New " + name,
            [&docs, &showDocs, name] { docs.push_back(name); showDocs(); },
            [&docs, &showDocs] { docs.pop_back(); showDocs(); });
        status.setText("Created " + name);
    });
    openCmd.onTriggered([&win] {
        wb::notify(win, "Open is not part of this example.", {.kind = wb::ToastKind::Info});
    });
    for (const char* name : {"scene.level", "player.prefab", "materials.wbtheme"})
        recent.addAction(name, [&win, file = std::string(name)] {
            wb::notify(win, "Opened " + file + " (pretend).", {.kind = wb::ToastKind::Info});
        });
    saveCmd.onTriggered([&win, &history, &status] {
        history.setClean();
        status.setText("Saved");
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
    // focused, a right press on the field, a drag of the first splitter handle and a click on the
    // Save tool button. Then New twice, Undo, Redo, the toolbar toggle and a theme through the
    // commands, and Quit (the confirmation dialog stays open for the frames). A failed check
    // returns 1.
    if (const char* smoke = SDL_getenv("WIDGETBOX_APP_SMOKE_ITERATIONS"); smoke && *smoke) {
        bool ok = true;
        auto check = [&ok](bool pass, const char* what) {
            if (!pass) std::fprintf(stderr, "editor_shell smoke: %s\n", what);
            ok = ok && pass;
        };
        // Queued positions are platform logical units: layout units times the UI zoom.
        auto pointer = [&](wb::PointerAction a, wb::Vec2 p, int button) {
            ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse,
                                                     {p.x * ctx.userScale(), p.y * ctx.userScale()},
                                                     button});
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
        auto centreOf = [](const wb::Widget& w) {
            const wb::Rect b = w.bounds();
            return wb::Vec2{b.x + b.w / 2, b.y + b.h / 2};
        };
        ctx.update(0);

        // Alt+V with the text field focused opens View from the keyboard (mnemonics are off in
        // Apple modifier mode, so there it must not open); Escape closes it and focus returns.
        field.focus();
        sendKey(wb::Key::V, {.alt = true});
        if (ctx.appleModifiers())
            check(!viewMenu.isOpen(), "Alt+V opened the View menu in Apple modifier mode");
        else
            check(viewMenu.isOpen(), "Alt+V with the text field focused did not open the View menu");
        sendKey(wb::Key::Escape, {});
        check(!viewMenu.isOpen() && field.hasFocus(), "Escape did not close View back to the field");

        // A right press on the field opens its context menu.
        press(centreOf(field), 2);
        check(fieldMenu.isOpen(), "a right press on the text field did not open its context menu");
        sendKey(wb::Key::Escape, {});
        check(!fieldMenu.isOpen(), "Escape did not close the context menu");

        // Dragging the first handle 40 to the right widens the left pane.
        const float before = split.sizes().at(0);
        const wb::Rect lb = left.bounds();
        const wb::Vec2 handle{lb.x + lb.w + split.handleThickness() / 2, lb.y + lb.h / 2};
        pointer(wb::PointerAction::Down, handle, 0);
        pointer(wb::PointerAction::Move, {handle.x + 40, handle.y}, 0);
        pointer(wb::PointerAction::Up, {handle.x + 40, handle.y}, 0);
        check(split.sizes().at(0) > before + 30, "dragging the splitter handle did not resize the panes");

        // Commands: New twice, Undo, Redo.
        newCmd.trigger();
        newCmd.trigger();
        undoCmd.trigger();
        check(docs.size() == 1, "Undo did not remove the second document");
        redoCmd.trigger();
        check(docs.size() == 2 && undoCmd.enabled() && !redoCmd.enabled(),
              "Redo did not restore the document");

        // A click on the Save tool button saves (a toast) and marks the history clean.
        ctx.update(0);
        press(centreOf(saveButton), 0);
        check(history.isClean(), "clicking the Save tool button did not save");

        toolbarCmd.trigger();
        check(!toolbar.visible(), "Show Toolbar did not hide the toolbar");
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
        quitCmd.trigger();
        if (!ok) return 1;
    }

    return app.run();
} catch (const std::exception& e) {
    std::fprintf(stderr, "editor_shell: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
    return 1;
}
