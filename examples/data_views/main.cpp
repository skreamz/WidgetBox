// Data views: the Layer 2b-1 virtualized views in one window, at the editor density
// (themes::editorDark()).
//
// - A horizontal splitter with a TreeView on the left: a TreeStore "Project" of folders three
//   levels deep (Project, modules, packages) holding 2000 files. Right and Left expand and
//   collapse, a double click on a folder toggles it, and a double click (or Enter) on any item
//   activates it.
// - On the right a ListView of 100 000 StringListModel rows with multi-selection: click, Shift
//   and Primary (Ctrl, or Cmd on Apple) clicks, the arrow keys, Home/End, PageUp/PageDown,
//   type-ahead, the wheel and touch pans (with kinetic flings). Only the visible rows exist as
//   widgets, however long the list.
// - The list's context menu (a right click, the Menu key or Shift+F10 at the current row) holds
//   Copy Name and Delete, bound to commands with shortcuts (Primary+C and Delete, scoped to the
//   list). Delete removes the selected rows from the model.
// - A status line shows the list's selection count and the last activated item.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL_stdinc.h>

#include <widgetbox/app.hpp>
#include <widgetbox/backend.hpp>
#include <widgetbox/command.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/event.hpp>
#include <widgetbox/geometry.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/item_selection.hpp>
#include <widgetbox/list_view.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/splitter.hpp>
#include <widgetbox/tree_view.hpp>
#include <widgetbox/widgets.hpp>

namespace {

constexpr std::size_t kListRows = 100000;
constexpr int kModules = 10, kPackages = 10, kFilesPerPackage = 20;  // 2000 files

// "Item 000001" ... "Item 100000".
std::vector<std::string> listRows() {
    std::vector<std::string> rows;
    rows.reserve(kListRows);
    char buf[32];
    for (std::size_t i = 1; i <= kListRows; ++i) {
        std::snprintf(buf, sizeof buf, "Item %06zu", i);
        rows.emplace_back(buf);
    }
    return rows;
}

// Project / Module m / package_p / file_f.cpp. Returns the "Project" item.
wb::ItemKey fillProject(wb::TreeStore& store) {
    const wb::ItemKey project = store.add(wb::kRootItem, "Project");
    for (int m = 1; m <= kModules; ++m) {
        const wb::ItemKey module = store.add(project, "Module " + std::to_string(m));
        for (int p = 1; p <= kPackages; ++p) {
            const wb::ItemKey package = store.add(module, "package_" + std::to_string(p));
            for (int f = 1; f <= kFilesPerPackage; ++f)
                store.add(package, "file_" + std::to_string(f) + ".cpp");
        }
    }
    return project;
}

}  // namespace

int main() try {
    wb::App app{"Data views", {1100, 720}};
    wb::Context& ctx = app.context();
    wb::Window& win = app.window();
    ctx.setTheme(wb::themes::editorDark());

    auto store = std::make_shared<wb::TreeStore>();
    fillProject(*store);
    auto rows = std::make_shared<wb::StringListModel>(listRows());

    auto& page = win.root().add<wb::Column>();
    auto& split = page.add<wb::Splitter>(wb::Orientation::Horizontal);
    split.layout().stretch = 1;

    auto& tree = split.add<wb::TreeView>();
    tree.setModel(store);
    tree.layout().preferred.w = 300;
    tree.layout().minSize.w = 140;

    auto& list = split.add<wb::ListView>();
    list.setModel(rows).setSelectionMode(wb::SelectionMode::Multi);
    list.layout().stretch = 1;
    list.layout().minSize.w = 200;

    auto& status = page.add<wb::Label>("");
    status.setTag("muted");
    std::string lastActivated = "(none)";
    auto showStatus = [&] {
        status.setText(std::to_string(list.selection().count()) + " selected | last activated: " +
                       lastActivated);
    };
    showStatus();

    // Commands: the list's context menu and its shortcuts share them. Enabled while the list
    // has a selection.
    wb::CommandRegistry& reg = ctx.commands();
    wb::Command& copyCmd =
        reg.add("list.copy-name", "&Copy Name", wb::Shortcut::parse("Primary+C"));
    wb::Command& deleteCmd = reg.add("list.delete", "&Delete", wb::Shortcut::parse("Delete"));
    copyCmd.setScope(wb::ShortcutScope::of(list));
    deleteCmd.setScope(wb::ShortcutScope::of(list));
    auto syncCommands = [&] {
        const bool any = !list.selection().empty();
        copyCmd.setEnabled(any);
        deleteCmd.setEnabled(any);
    };
    syncCommands();

    // Copy Name: the selected rows' names, one per line, to the clipboard.
    copyCmd.onTriggered([&] {
        std::string text;
        bool first = true;  // not text.empty(): an empty first name still gets its line
        for (const wb::ItemSelection::Range& r : list.selection().ranges())
            for (wb::ItemKey k = r.first; k <= r.last && k < rows->rowCount(); ++k) {
                if (!std::exchange(first, false)) text += '\n';
                text += rows->at(k);
            }
        if (wb::PlatformBackend* p = ctx.platform()) p->setClipboardText(text);
    });
    // Delete: the selected rows leave the model, last range first so the earlier rows keep
    // their indices.
    deleteCmd.onTriggered([&] {
        const std::vector<wb::ItemSelection::Range> ranges(list.selection().ranges().begin(),
                                                           list.selection().ranges().end());
        for (auto it = ranges.rbegin(); it != ranges.rend(); ++it) {
            if (it->first >= rows->rowCount()) continue;
            const std::size_t last = std::min<std::size_t>(it->last, rows->rowCount() - 1);
            rows->remove(it->first, last - it->first + 1);
        }
    });

    auto& listMenu = win.overlay().add<wb::Menu>();
    listMenu.addCommand(copyCmd);
    wb::MenuItem& deleteItem = listMenu.addCommand(deleteCmd);
    list.setContextMenu(&listMenu);

    list.onSelectionChanged([&] {
        syncCommands();
        showStatus();
    });
    list.onActivated([&](wb::ItemKey k) {
        if (k < rows->rowCount()) lastActivated = rows->at(k);
        showStatus();
    });
    tree.onActivated([&](wb::ItemKey k) {
        lastActivated = store->text(k, 0);
        showStatus();
    });

    // The smoke test (WIDGETBOX_APP_SMOKE_ITERATIONS) drives the example before its headless
    // frames through queued real input: a click on the tree's first row, Right to expand it and a
    // double click on a child; a click and a Shift-click in the list, ten wheel notches,
    // Primary+End, the Menu key and a click on Delete in the context menu, and a touch pan. A
    // failed check returns 1.
    if (const char* smoke = SDL_getenv("WIDGETBOX_APP_SMOKE_ITERATIONS"); smoke && *smoke) {
        bool ok = true;
        auto check = [&ok](bool pass, const char* what) {
            if (!pass) std::fprintf(stderr, "data_views smoke: %s\n", what);
            ok = ok && pass;
        };
        // Queued positions are platform logical units: layout units times the UI zoom.
        const float s = ctx.userScale();
        auto pointer = [&](wb::PointerAction a, wb::Vec2 p,
                           wb::PointerType type = wb::PointerType::Mouse, int clicks = 0,
                           wb::Modifiers mods = {}, double dt = 0) {
            wb::PointerEvent e{a, type, {p.x * s, p.y * s}, 0};
            e.pointerId = type == wb::PointerType::Touch ? 1 : 0;
            e.clicks = clicks;
            e.mods = mods;
            ctx.queueEvent(win.id(), e);
            ctx.update(dt);
        };
        auto click = [&](wb::Vec2 p, wb::Modifiers mods = {}) {
            pointer(wb::PointerAction::Down, p, wb::PointerType::Mouse, 0, mods);
            pointer(wb::PointerAction::Up, p, wb::PointerType::Mouse, 0, mods);
        };
        auto sendKey = [&](wb::Key k, wb::Modifiers m = {}) {
            ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
            ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
            ctx.update(0);
        };
        auto centreOf = [](wb::Rect b) { return wb::Vec2{b.x + b.w / 2, b.y + b.h / 2}; };
        const wb::Modifiers primary =
            ctx.appleModifiers() ? wb::Modifiers{.super = true} : wb::Modifiers{.ctrl = true};
        ctx.update(0);

        // The tree: a click on the first row ("Project") makes it current, Right expands it,
        // and a double click on its first child ("Module 1", a folder) expands and activates
        // it.
        check(tree.count() == 1, "the tree does not show one top-level row");
        click(centreOf(tree.itemRect(0)));
        check(tree.hasFocus() && tree.currentIndex() == 0u,
              "a click on the tree's first row did not make it current");
        sendKey(wb::Key::Right);
        const std::optional<wb::ItemKey> project = tree.current();
        check(project && tree.isExpanded(*project) && tree.count() == 1u + kModules,
              "Right did not expand the tree's first row");
        const wb::Vec2 child = centreOf(tree.itemRect(1));
        pointer(wb::PointerAction::Down, child, wb::PointerType::Mouse, 1);
        pointer(wb::PointerAction::Up, child);
        ctx.update(0.05);
        pointer(wb::PointerAction::Down, child, wb::PointerType::Mouse, 2);
        pointer(wb::PointerAction::Up, child);
        check(lastActivated == "Module 1", "a double click on a tree child did not activate it");
        const std::optional<wb::ItemKey> module1 = tree.current();
        check(module1 && store->text(*module1, 0) == "Module 1" && tree.isExpanded(*module1) &&
                  tree.count() == 1u + kModules + kPackages,
              "a double click on a tree folder did not expand it");

        // The list: a click on row 3 and a Shift-click on row 6 select rows 3 to 6.
        click(centreOf(list.itemRect(3)));
        click(centreOf(list.itemRect(6)), {.shift = true});
        check(list.hasFocus() && list.selection().count() == 4 && list.isSelected(3) &&
                  list.isSelected(6),
              "a click and a Shift-click did not select four list rows");
        check(status.text().starts_with("4 selected"),
              "the status line does not show the selection count");

        // Ten wheel notches scroll the list.
        const wb::Vec2 listCentre = centreOf(list.bounds());
        for (int i = 0; i < 10; ++i) {
            const wb::Vec2 at{listCentre.x * s, listCentre.y * s};
            ctx.queueEvent(win.id(), wb::ScrollEvent{at, {0, -1}});
            ctx.update(0);
        }
        check(list.scrollOffset().y >= 10 * wb::ScrollArea::kWheelStep - 1,
              "ten wheel notches did not scroll the list");

        // Primary+End makes the last row current (keeping the selection) and shows it.
        sendKey(wb::Key::End, primary);
        const std::size_t last = kListRows - 1;
        const wb::Rect lb = list.bounds();
        const wb::Rect lastRect = list.itemRect(last);
        check(list.currentIndex() == last && list.itemAt(last) != nullptr &&
                  lastRect.y >= lb.y - 0.5f && lastRect.y + lastRect.h <= lb.y + lb.h + 0.5f,
              "Primary+End did not make the last row current and shown");
        check(list.selection().count() == 4, "Primary+End changed the selection");

        // The Menu key opens the list's context menu at the current row; Delete in it removes
        // the four selected rows.
        sendKey(wb::Key::Menu);
        check(listMenu.isOpen(), "the Menu key did not open the list's context menu");
        if (listMenu.isOpen()) click(centreOf(deleteItem.bounds()));
        check(!listMenu.isOpen(), "clicking Delete did not close the context menu");
        check(rows->rowCount() == kListRows - 4 && list.count() == kListRows - 4 &&
                  rows->at(3) == "Item 000008",
              "Delete did not remove the four selected rows");
        check(list.selection().empty() && status.text().starts_with("0 selected"),
              "the deleted rows stayed selected");

        // A touch pan (Down, Moves, Up) scrolls the list. It sits at its end, so the finger
        // moves down.
        ctx.update(0);
        const float before = list.scrollOffset().y;
        wb::Vec2 at{listCentre.x, lb.y + lb.h / 4};
        pointer(wb::PointerAction::Down, at, wb::PointerType::Touch, 0, {}, 0.016);
        for (int i = 0; i < 8; ++i) {
            at.y += 20;
            pointer(wb::PointerAction::Move, at, wb::PointerType::Touch, 0, {}, 0.016);
        }
        pointer(wb::PointerAction::Up, at, wb::PointerType::Touch, 0, {}, 0.016);
        check(list.scrollOffset().y < before - 100, "a touch pan did not scroll the list");
        check(list.selection().empty(), "a touch pan selected a row");
        list.stopFling();

        if (!ok) return 1;
    }

    return app.run();
} catch (const std::exception& e) {
    std::fprintf(stderr, "data_views: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n",
                 e.what());
    return 1;
}
