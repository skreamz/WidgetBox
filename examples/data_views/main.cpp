// Data views: an asset browser composed of the Layer 2b building blocks, at the editor density
// (themes::editorDark()). Nothing in the library knows about assets: the example owns them.
//
// - A horizontal splitter. On the left a folder TreeView (a TreeStore "Project" of folders
//   three levels deep: Project, modules, packages). Right and Left expand and collapse, a double
//   click on a folder toggles it, and a double click (or Enter) activates it. Folders drag:
//   dropped between two folders they move there, dropped on a folder they move into it
//   (TreeStore::move, which keeps their expansion and selection). Assets dropped on a folder
//   move into it in the host's data; the status line counts the current folder's assets.
// - In the middle a Toolbar (a Dropdown "Grid / Details" and a Slider for the cell size) over
//   either a GridView or a TableView of 100 000 generated assets. Their 16 procedural 64x64
//   thumbnails are colour textures (Context::createTexture, Icon::monochrome false). The table
//   has Name, Type and Size columns: a click on a header sorts (Size by its byte count), a drag
//   of a header edge resizes. The grid has marquee selection. Both drag their selected assets.
// - On the right an "Inspector" Panel: a field that takes asset drags (it shows the asset's
//   name) and files dropped from the OS (it shows their paths), and the current asset's details.
//   Below it a ListView of 100 000 StringListModel rows with multi-selection and a
//   context menu holding Copy Name and Delete, bound to commands with shortcuts (Primary+C and
//   Delete, scoped to the list). Delete removes the selected rows from the model.
// - A status line shows the list's selection count, the last activated item and how many
//   assets the tree's current folder holds (directly).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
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
#include <widgetbox/drag_drop.hpp>
#include <widgetbox/event.hpp>
#include <widgetbox/geometry.hpp>
#include <widgetbox/grid_view.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/item_selection.hpp>
#include <widgetbox/list_view.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/splitter.hpp>
#include <widgetbox/table_view.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/toolbar.hpp>
#include <widgetbox/tree_view.hpp>
#include <widgetbox/widgets.hpp>

namespace {

constexpr std::size_t kListRows = 100000;
constexpr std::size_t kAssets = 100000;
constexpr int kModules = 10, kPackages = 10;  // 100 package folders
constexpr int kThumbs = 16, kThumbSize = 64;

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

// Project / Module m / package_p. Returns the package folders.
std::vector<wb::ItemKey> fillProject(wb::TreeStore& store) {
    std::vector<wb::ItemKey> packages;
    const wb::ItemKey project = store.add(wb::kRootItem, "Project");
    for (int m = 1; m <= kModules; ++m) {
        const wb::ItemKey module = store.add(project, "Module " + std::to_string(m));
        for (int p = 1; p <= kPackages; ++p)
            packages.push_back(store.add(module, "package_" + std::to_string(p)));
    }
    return packages;
}

// The host's data: the library never sees these, only the model's texts and icons.
struct Asset {
    std::string name;
    std::uint8_t type = 0;
    std::uint64_t bytes = 0;
    wb::ItemKey folder = wb::kRootItem;
};

constexpr std::array<const char*, 4> kTypeNames{"Texture", "Mesh", "Sound", "Material"};
constexpr std::array<const char*, 4> kTypeExtensions{".png", ".mesh", ".ogg", ".mat"};

// 100 000 assets spread over the package folders, with sizes from a fixed-seed LCG. The first
// asset is large, so a sort by size moves another one to the top.
std::vector<Asset> makeAssets(const std::vector<wb::ItemKey>& folders) {
    std::vector<Asset> assets(kAssets);
    std::uint32_t seed = 0x2b2u;
    char buf[48];
    for (std::size_t i = 0; i < kAssets; ++i) {
        seed = seed * 1664525u + 1013904223u;
        Asset& a = assets[i];
        a.type = static_cast<std::uint8_t>((seed >> 8) % kTypeNames.size());
        std::snprintf(buf, sizeof buf, "asset_%06zu%s", i + 1, kTypeExtensions[a.type]);
        a.name = buf;
        a.bytes = 512 + (seed >> 4) % 48'000'000u;
        a.folder = folders[i % folders.size()];
    }
    assets[0].bytes = 47'000'000;
    return assets;
}

std::string formatBytes(std::uint64_t bytes) {
    char buf[32];
    if (bytes < 1024) std::snprintf(buf, sizeof buf, "%llu B", static_cast<unsigned long long>(bytes));
    else if (bytes < 1024 * 1024) std::snprintf(buf, sizeof buf, "%.1f KB", static_cast<double>(bytes) / 1024);
    else std::snprintf(buf, sizeof buf, "%.1f MB", static_cast<double>(bytes) / (1024 * 1024));
    return buf;
}

// 16 procedural thumbnails: a hue each, as a diagonal gradient, rings or a checkerboard.
std::vector<wb::Icon> makeThumbnails(wb::Context& ctx) {
    constexpr std::array<std::array<int, 3>, 8> kHues{{{230, 90, 80},
                                                       {240, 170, 60},
                                                       {220, 210, 80},
                                                       {110, 200, 110},
                                                       {70, 190, 200},
                                                       {90, 130, 230},
                                                       {160, 110, 220},
                                                       {220, 110, 170}}};
    std::vector<wb::Icon> icons;
    std::vector<std::byte> px(static_cast<std::size_t>(kThumbSize * kThumbSize * 4));
    for (int t = 0; t < kThumbs; ++t) {
        const auto& hue = kHues[static_cast<std::size_t>(t % 8)];
        for (int y = 0; y < kThumbSize; ++y)
            for (int x = 0; x < kThumbSize; ++x) {
                float f = 0;  // 0..1 brightness of the pattern
                switch (t / 8 + (t % 3 == 2 ? 2 : 0)) {
                    case 0: f = static_cast<float>(x + y) / (2 * kThumbSize); break;
                    case 1: {
                        const int dx = x - kThumbSize / 2, dy = y - kThumbSize / 2;
                        f = ((dx * dx + dy * dy) / 64) % 2 ? 0.9f : 0.4f;
                        break;
                    }
                    default: f = ((x / 8 + y / 8) % 2) ? 0.85f : 0.45f; break;
                }
                const std::size_t i = static_cast<std::size_t>((y * kThumbSize + x) * 4);
                for (std::size_t c = 0; c < 3; ++c) {
                    const float v = static_cast<float>(hue[c]) * (0.35f + 0.65f * f);
                    px[i + c] = static_cast<std::byte>(std::clamp(static_cast<int>(v), 0, 255));
                }
                px[i + 3] = std::byte{255};
            }
        const wb::TextureId id = ctx.createTexture({kThumbSize, kThumbSize, wb::PixelFormat::RGBA8}, px);
        icons.push_back(wb::Icon{id, {kThumbSize, kThumbSize}, {0, 0, 1, 1}, false});
    }
    return icons;
}

// The assets as a ListModel: column 0 the name (with the thumbnail), 1 the type, 2 the size.
class AssetModel : public wb::ListModel {
public:
    AssetModel(std::shared_ptr<const std::vector<Asset>> assets, std::vector<wb::Icon> thumbs)
        : assets_(std::move(assets)), thumbs_(std::move(thumbs)) {}
    std::size_t rowCount() const override { return assets_->size(); }
    std::string text(std::size_t row, std::size_t column) const override {
        if (row >= assets_->size()) return {};
        const Asset& a = (*assets_)[row];
        switch (column) {
            case 0: return a.name;
            case 1: return kTypeNames[a.type];
            case 2: return formatBytes(a.bytes);
            default: return {};
        }
    }
    std::optional<wb::Icon> icon(std::size_t row, std::size_t column) const override {
        if (column != 0 || row >= assets_->size() || thumbs_.empty()) return std::nullopt;
        return thumbs_[row % thumbs_.size()];
    }

private:
    std::shared_ptr<const std::vector<Asset>> assets_;
    std::vector<wb::Icon> thumbs_;
};

}  // namespace

int main() try {
    wb::App app{"Data views", {1280, 760}};
    wb::Context& ctx = app.context();
    wb::Window& win = app.window();
    ctx.setTheme(wb::themes::editorDark());

    auto store = std::make_shared<wb::TreeStore>();
    const std::vector<wb::ItemKey> packages = fillProject(*store);
    auto assets = std::make_shared<std::vector<Asset>>(makeAssets(packages));
    auto assetModel = std::make_shared<AssetModel>(assets, makeThumbnails(ctx));
    auto rows = std::make_shared<wb::StringListModel>(listRows());

    auto& page = win.root().add<wb::Column>();
    auto& split = page.add<wb::Splitter>(wb::Orientation::Horizontal);
    split.layout().stretch = 1;

    // The folders.
    auto& tree = split.add<wb::TreeView>();
    tree.setModel(store);
    tree.setAccessibleName("Folders");
    tree.layout().preferred.w = 260;
    tree.layout().minSize.w = 140;

    // The assets: a toolbar over the grid or the table.
    auto& browser = split.add<wb::Column>();
    browser.layout().stretch = 1;
    browser.layout().minSize.w = 320;
    auto& toolbar = browser.add<wb::Toolbar>();
    auto& viewChoice = toolbar.add<wb::Dropdown>(std::vector<std::string>{"Grid", "Details"});
    viewChoice.setSelected(0).setTooltip("How the assets are shown");
    viewChoice.setAccessibleName("View");
    auto& cellSize = toolbar.add<wb::Slider>(64, 192, 96);
    cellSize.setStep(8).setTooltip("Thumbnail size");
    cellSize.setAccessibleName("Thumbnail size");
    cellSize.layout().preferred.w = 140;
    cellSize.layout().crossAlign = wb::Align::Center;

    auto& grid = browser.add<wb::GridView>();
    grid.setModel(assetModel).setSelectionMode(wb::SelectionMode::Multi).setDragEnabled(true);
    grid.layout().stretch = 1;
    grid.setAccessibleName("Assets");

    auto& table = browser.add<wb::TableView>();
    table.setModel(assetModel).setSelectionMode(wb::SelectionMode::Multi).setDragEnabled(true);
    // The name takes the room the type and the size, each as wide as its widest text, leave.
    table.addColumn({.title = "Name", .modelColumn = 0, .sizing = wb::ColumnSizing::Stretch, .id = "name"});
    table.addColumn({.title = "Type", .modelColumn = 1, .sizing = wb::ColumnSizing::FitContent, .id = "type"});
    table.addColumn({.title = "Size",
                     .align = wb::Align::End,
                     .modelColumn = 2,
                     .less = [assets](std::size_t a, std::size_t b) { return (*assets)[a].bytes < (*assets)[b].bytes; },
                     .sizing = wb::ColumnSizing::FitContent,
                     .id = "size"});
    table.layout().stretch = 1;
    table.body().setAccessibleName("Assets");  // the body is the table's accessibility node
    table.setVisible(false);

    viewChoice.onChange([&](std::size_t index) {
        grid.setVisible(index == 0);
        table.setVisible(index == 1);
    });
    cellSize.onChange([&](float v) { grid.setCellSize({v, v + 16}); });

    // The inspector and the list.
    auto& side = split.add<wb::Column>();
    side.layout().preferred.w = 300;
    side.layout().minSize.w = 200;
    auto& inspector = side.add<wb::Panel>();
    inspector.setSpacing(6);
    inspector.add<wb::Label>("Inspector");
    auto& field = inspector.add<wb::TextField>();
    field.setPlaceholder("Drop an asset or files here");
    auto& details = inspector.add<wb::Label>("No asset");
    details.setTag("muted");

    auto& list = side.add<wb::ListView>();
    list.setModel(rows).setSelectionMode(wb::SelectionMode::Multi);
    list.layout().stretch = 1;
    list.setAccessibleName("Rows");

    auto& status = page.add<wb::Label>("");
    status.setTag("muted");
    std::string lastActivated = "(none)";
    // The assets directly in a folder (a scan of the host's data).
    auto assetsIn = [&](wb::ItemKey folder) {
        return std::count_if(assets->begin(), assets->end(), [&](const Asset& a) { return a.folder == folder; });
    };
    auto showStatus = [&] {
        std::string text = std::to_string(list.selection().count()) + " selected | last activated: " + lastActivated;
        if (const std::optional<wb::ItemKey> f = tree.current()) {
            const auto n = assetsIn(*f);
            text += " | " + store->text(*f, 0) + ": " + std::to_string(n) + (n == 1 ? " asset" : " assets");
        }
        status.setText(text);
    };
    showStatus();

    // The inspector's details follow the current asset of either view.
    auto showAsset = [&](std::optional<wb::ItemKey> k) {
        if (!k || *k >= assets->size()) {
            details.setText("No asset");
            return;
        }
        const Asset& a = (*assets)[*k];
        details.setText(a.name + " | " + kTypeNames[a.type] + " | " + formatBytes(a.bytes) + " | in " +
                        store->text(a.folder, 0));
    };
    grid.onCurrentChanged(showAsset);
    table.onCurrentChanged(showAsset);

    // An asset drag carries DraggedItems naming its view (the grid, or the table's body).
    auto assetDrag = [&](const wb::DragEvent& e) -> const wb::DraggedItems* {
        const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
        if (!items || items->keys.empty() || !e.source) return nullptr;
        const bool fromAssets = items->view == &grid || items->view == &table.body();
        return fromAssets && items->view == e.source ? items : nullptr;
    };

    // The field: an asset drag shows the asset's name; files from the OS show their paths. While
    // an OS drag is over it the files are not known yet (the OS names them at the drop), so it
    // accepts an OS drag with no data, and refuses one that turns out to hold only text.
    field.setDropHandler({
        .over = [&](const wb::DragEvent& e) {
            if (e.fromOs)
                return e.data.formats().empty() || !e.data.files().empty() ? wb::DropAction::Copy
                                                                           : wb::DropAction::Ignore;
            return assetDrag(e) ? wb::DropAction::Copy : wb::DropAction::Ignore;
        },
        .drop = [&](const wb::DragEvent& e, wb::DropAction) {
            if (e.fromOs) {
                std::string paths;
                for (const std::string& f : e.data.files()) paths += (paths.empty() ? "" : "; ") + f;
                field.setText(paths);
                return !paths.empty();
            }
            const wb::DraggedItems* items = assetDrag(e);
            if (!items || items->keys.front() >= assets->size()) return false;
            std::string text = (*assets)[items->keys.front()].name;
            if (items->keys.size() > 1) text += " (+" + std::to_string(items->keys.size() - 1) + " more)";
            field.setText(text);
            return true;
        },
    });

    // The tree takes its own folders (between folders or onto one) and assets dropped onto a
    // folder. It refuses a folder dropped into its own subtree by itself.
    tree.setDragEnabled(true).setDropEnabled(true);
    tree.setDropFilter([&](const wb::DragEvent& e, const wb::DropPosition& pos) {
        const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
        if (items && e.source == &tree && items->view == &tree) return wb::DropAction::Move;
        if (assetDrag(e) && pos.kind == wb::DropPosition::Kind::OnItem) return wb::DropAction::Move;
        return wb::DropAction::Ignore;
    });
    tree.onDropped([&](const wb::DragEvent& e, const wb::DropPosition& pos, wb::DropAction) {
        const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
        if (!items) return;
        if (items->view != &tree) {
            // Assets: into the folder, in the host's data.
            for (wb::ItemKey k : items->keys)
                if (k < assets->size()) (*assets)[k].folder = pos.item;
            details.setText("Moved " + std::to_string(items->keys.size()) + " assets to " + store->text(pos.item, 0));
            showStatus();  // the current folder's count
            return;
        }
        const std::vector<wb::ItemKey> keys = items->keys;  // a copy: the moves below run user code
        auto dragged = [&](wb::ItemKey k) { return std::find(keys.begin(), keys.end(), k) != keys.end(); };
        if (pos.kind == wb::DropPosition::Kind::OnItem) {
            for (wb::ItemKey k : keys) store->move(k, pos.item, store->childCount(pos.item));
            return;
        }
        // Between: before the first sibling at or after the index that is not being moved.
        std::optional<wb::ItemKey> anchor;
        for (std::size_t i = pos.index; i < store->childCount(pos.parent); ++i)
            if (const wb::ItemKey c = store->child(pos.parent, i); !dragged(c)) {
                anchor = c;
                break;
            }
        for (wb::ItemKey k : keys) {
            std::size_t at = store->childCount(pos.parent);
            if (anchor) at = store->indexOf(*anchor).value_or(at);
            // move counts the index after the item left its old place. A key a handler removed
            // meanwhile has no index (move then ignores it).
            const std::optional<std::size_t> from = store->indexOf(k);
            if (anchor && from && store->parentOf(k) == pos.parent && *from < at) --at;
            store->move(k, pos.parent, at);
        }
    });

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
    tree.onCurrentChanged([&](std::optional<wb::ItemKey>) { showStatus(); });

    // The smoke test (WIDGETBOX_APP_SMOKE_ITERATIONS) drives the example before its headless
    // frames through queued real input: a click on the tree's first row, Right to expand it and
    // a double click on a child; a click and a Shift-click in the list, ten wheel notches,
    // Primary+End, the Menu key and a click on Delete in the context menu, and a touch pan; the
    // Details view, a click on the Size header (sorts), a drag of the Name edge (widens), the
    // Grid view, a marquee over the first cells, a drag of a cell onto the inspector's field,
    // Escape in the middle of a second drag, an OS file drop on the field, a tree folder dragged
    // between two others, and an asset dragged onto the current folder (its count in the status
    // line goes up). A failed check returns 1.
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
        // A mouse drag: Down at `from`, three Moves to `to` (the first passes the drag
        // threshold), and Up there unless `release` is false.
        auto drag = [&](wb::Vec2 from, wb::Vec2 to, bool release = true) {
            pointer(wb::PointerAction::Down, from);
            for (int i = 1; i <= 3; ++i) {
                const float t = static_cast<float>(i) / 3;
                pointer(wb::PointerAction::Move, {from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t});
            }
            if (release) pointer(wb::PointerAction::Up, to);
        };
        auto sendKey = [&](wb::Key k, wb::Modifiers m = {}) {
            ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
            ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
            ctx.update(0);
        };
        auto centreOf = [](wb::Rect b) { return wb::Vec2{b.x + b.w / 2, b.y + b.h / 2}; };
        // The key that makes Primary (wb::primaryIsCmd: Cmd with Apple modifiers, else Ctrl); the
        // Context sets Modifiers::primary from it.
        const bool cmd = wb::primaryIsCmd(ctx.appleModifiers());
        const wb::Modifiers primary{.ctrl = !cmd, .super = cmd};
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

        // The view choice: a click opens the Dropdown's list, Down moves focus to the chosen
        // entry, Up or Down to the wanted one, and Enter chooses it.
        auto chooseView = [&](std::size_t index) {
            const std::size_t from = viewChoice.selected().value_or(0);
            click(centreOf(viewChoice.bounds()));
            sendKey(wb::Key::Down);
            if (index != from) sendKey(index > from ? wb::Key::Down : wb::Key::Up);
            sendKey(wb::Key::Enter);
        };

        // Details: the table replaces the grid.
        chooseView(1);
        check(viewChoice.selected() == 1 && table.visible() && !grid.visible() && table.body().count() == kAssets,
              "choosing Details did not show the table");

        // A click on the Size header sorts by size: the first row becomes the smallest asset.
        std::uint64_t smallest = (*assets)[0].bytes;
        for (const Asset& a : *assets) smallest = std::min(smallest, a.bytes);
        auto firstRowBytes = [&] { return (*assets)[table.body().keyOfIndex(0).value_or(0)].bytes; };
        check(firstRowBytes() != smallest, "the table's first row is already the smallest");
        const std::size_t nameColumn = table.columnIndex("name").value();
        const std::size_t typeColumn = table.columnIndex("type").value();
        const std::size_t sizeColumn = table.columnIndex("size").value();
        click(centreOf(table.header().sectionRect(sizeColumn)));
        check(table.sortColumn() == sizeColumn && table.sortOrder() == wb::SortOrder::Ascending &&
                  firstRowBytes() == smallest,
              "a click on the Size header did not sort the smallest asset first");

        // The columns fill the body: Type and Size fit their text and Name stretches over the rest.
        float columnsWide = 0;
        for (std::size_t i = 0; i < table.columnCount(); ++i) columnsWide += table.displayedColumnWidth(i);
        check(std::abs(columnsWide - table.body().contentViewportSize().w) < 0.5f &&
                  table.displayedColumnWidth(typeColumn) < table.displayedColumnWidth(nameColumn),
              "the table's columns do not fill its width with Name stretched");
        // A drag of the Name section's right edge widens the column by the pointer's travel and
        // holds it at that width.
        const float nameWidth = table.displayedColumnWidth(nameColumn);
        const wb::Rect nameSection = table.header().sectionRect(nameColumn);
        const wb::Vec2 edge{nameSection.x + nameSection.w - 1, nameSection.y + nameSection.h / 2};
        drag(edge, {edge.x + 60, edge.y});
        const wb::TableColumn& name = table.column(nameColumn);
        check(name.sizing == wb::ColumnSizing::Fixed && name.width > nameWidth + 59 && name.width < nameWidth + 61,
              "a drag of the Name edge did not widen the column by 60");

        // Grid: the grid replaces the table.
        chooseView(0);
        ctx.update(0);
        check(viewChoice.selected() == 0 && grid.visible() && !table.visible() && grid.columns() >= 3,
              "choosing Grid did not show the grid with three or more columns");

        // A marquee from the spacing between the first row's second and third cells to the
        // second row's first cell selects the four cells it touches.
        const std::size_t cols = grid.columns();
        const wb::Rect c1 = grid.itemRect(1), c2 = grid.itemRect(2);
        check(grid.selection().empty(), "the grid has a selection before the marquee");
        drag({(c1.x + c1.w + c2.x) / 2, c1.y + 10}, centreOf(grid.itemRect(cols)));
        check(grid.selection().count() == 4 && grid.isSelected(0) && grid.isSelected(1) && grid.isSelected(cols) &&
                  grid.isSelected(cols + 1) && !grid.isSelected(2) && !ctx.dragActive(),
              "a marquee over the first cells did not select the four it touches");

        // A drag of a selected cell onto the inspector's field drops the four assets on it.
        const wb::Vec2 fieldCentre = centreOf(field.bounds());
        drag(centreOf(grid.itemRect(0)), fieldCentre);
        const std::string dropped = (*assets)[0].name + " (+3 more)";
        check(field.text() == dropped && !ctx.dragActive() && grid.selection().count() == 4,
              "dragging the selected cells onto the inspector did not show the first asset's name");

        // Escape in the middle of a second drag (of cell 2, over the field) cancels it: the
        // release drops nothing.
        click(centreOf(grid.itemRect(2)));
        check(grid.selection().count() == 1 && grid.isSelected(2), "a click on cell 2 did not select it alone");
        drag(centreOf(grid.itemRect(2)), fieldCentre, false);
        const bool dragging = ctx.dragActive();
        sendKey(wb::Key::Escape);
        pointer(wb::PointerAction::Up, fieldCentre);
        check(dragging && !ctx.dragActive() && field.text() == dropped, "Escape did not cancel the second drag");

        // A file dropped from the OS on the field shows its path.
        const wb::Vec2 osAt{fieldCentre.x * s, fieldCentre.y * s};
        const std::string path = "/home/user/textures/brick.png";
        for (const wb::OsDropEvent& e : {wb::OsDropEvent{wb::OsDropAction::Begin, osAt, {}},
                                         wb::OsDropEvent{wb::OsDropAction::Move, osAt, {}},
                                         wb::OsDropEvent{wb::OsDropAction::File, osAt, path},
                                         wb::OsDropEvent{wb::OsDropAction::Complete, osAt, {}}}) {
            ctx.queueEvent(win.id(), e);
            ctx.update(0);
        }
        check(field.text() == path && !ctx.dragActive(), "an OS file drop on the field did not show its path");

        // The tree: "Module 1" (expanded, selected and current) dragged into the top quarter of
        // "Module 4"'s row lands between "Module 3" and "Module 4", keeping its expansion,
        // selection and current row.
        const std::size_t module4Row = 1 + 1 + kPackages + 2;  // Project, Module 1, its packages, Modules 2 and 3
        check(project && module1 && store->child(*project, 2) != *module1 &&
                  store->text(store->child(*project, 3), 0) == "Module 4" && tree.isSelected(*module1) &&
                  tree.keyOfIndex(module4Row) == store->child(*project, 3),
              "the tree is not as the folder drag expects");
        const wb::Rect module4 = tree.itemRect(module4Row);
        drag(centreOf(tree.itemRect(1)), {module4.x + module4.w / 2, module4.y + module4.h / 8});
        check(project && module1 && store->child(*project, 2) == *module1 &&
                  store->text(store->child(*project, 3), 0) == "Module 4" && tree.isExpanded(*module1) &&
                  tree.isSelected(*module1) && tree.current() == module1 && tree.count() == 1u + kModules + kPackages,
              "a folder dragged between two others did not move there keeping its expansion and selection");

        // The grid's selected asset (cell 2) dragged onto the middle of the current folder's row
        // ("Module 1", which holds no assets itself) moves it there: the status line counts it.
        std::optional<std::size_t> module1Row;
        for (std::size_t i = 0; i < tree.count() && !module1Row; ++i)
            if (module1 && tree.keyOfIndex(i) == *module1) module1Row = i;
        check(module1Row && grid.selection().count() == 1 && grid.isSelected(2) &&
                  status.text().ends_with("Module 1: 0 assets"),
              "the status line does not count the current folder's assets");
        if (module1Row) drag(centreOf(grid.itemRect(2)), centreOf(tree.itemRect(*module1Row)));
        check(module1 && (*assets)[2].folder == *module1 && status.text().ends_with("Module 1: 1 asset") &&
                  !ctx.dragActive(),
              "an asset dropped on the current folder did not move into it");

        if (!ok) return 1;
    }

    return app.run();
} catch (const std::exception& e) {
    std::fprintf(stderr, "data_views: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n",
                 e.what());
    return 1;
}
