// Editor shell: the Layer 2a editor chrome in one window, at the editor density
// (themes::editorDark()).
//
// - A menu bar with mnemonics (Alt+F, Alt+E, Alt+V; F10 enters the bar): File (New, Open, Save
//   on Primary+S, a Recent submenu, Quit), Edit (Undo and Redo, bound to an UndoStack) and View
//   (a checkable Show Toolbar and a radio group of four themes).
// - A toolbar of the same commands, so menus, toolbar buttons and shortcuts share one state.
// - A horizontal splitter of three panels (the side panels keep their width, the centre one
//   stretches), the centre one holding a text field (with a context menu) above a vertical
//   splitter. With the text field focused, Alt+V still opens the View menu.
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
#include <widgetbox/dialog.hpp>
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
    toolbar.addCommand(saveCmd);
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
    field.setPlaceholder("Type here; Alt+V still opens the View menu");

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

    // The smoke test (WIDGETBOX_APP_SMOKE_ITERATIONS) drives the commands once before its
    // headless frames: New twice, Undo, Redo, the toolbar toggle, a theme, Save (a toast), the
    // text field's context menu, then Quit (the confirmation dialog stays open for the frames).
    if (const char* smoke = SDL_getenv("WIDGETBOX_APP_SMOKE_ITERATIONS"); smoke && *smoke) {
        auto check = [](bool ok, const char* what) {
            if (!ok) std::fprintf(stderr, "editor_shell smoke: %s\n", what);
            return ok;
        };
        ctx.update(0);
        newCmd.trigger();
        newCmd.trigger();
        undoCmd.trigger();
        bool ok = check(docs.size() == 1, "Undo did not remove the second document");
        redoCmd.trigger();
        ok &= check(docs.size() == 2 && undoCmd.enabled() && !redoCmd.enabled(),
                    "Redo did not restore the document");
        toolbarCmd.trigger();
        ok &= check(!toolbar.visible(), "Show Toolbar did not hide the toolbar");
        toolbarCmd.trigger();
        themeCmds[1]->trigger();
        ok &= check(&ctx.theme() == wb::themes::light().get(), "the Light theme was not applied");
        themeCmds[2]->trigger();
        ok &= check(!themeCmds[1]->checked(), "the theme radio group did not uncheck Light");
        saveCmd.trigger();
        ok &= check(history.isClean(), "Save did not mark the history clean");
        ctx.update(0);
        fieldMenu.showBelow(field, true);
        ok &= check(fieldMenu.isOpen(), "the text field's context menu did not open");
        fieldMenu.close();
        quitCmd.trigger();
        if (!ok) return 1;
    }

    return app.run();
} catch (const std::exception& e) {
    std::fprintf(stderr, "editor_shell: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
    return 1;
}
