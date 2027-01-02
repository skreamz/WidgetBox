// The parts catalogue (Decisions "Parts catalogue"), as data: every image part and mark of every
// widget (the game-facing rows of Task 6, the editor rows of Task 7), each with a factory that
// puts its widget in the state where it shows; the text parts; and the check that every styled
// part of every widget is catalogued.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <string_view>
#include <vector>

#include "dock_detail.hpp"
#include "skin_paint.hpp"
#include "test_support.hpp"
#include "widgetbox/color_picker.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/file_dialog.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/property.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/toast.hpp"
#include "widgetbox/toolbar.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// The colour a mark's shape is drawn in by the tests (its part's foreground, or border).
constexpr wb::Color kShape{1, 2, 3, 255};

wb::TextureId tex(std::uint32_t id) { return static_cast<wb::TextureId>(id); }

wb::NineSlice nine(std::uint32_t id, wb::Size size = {32, 32}) {
    wb::NineSlice n;
    n.texture = tex(id);
    n.textureSize = size;
    return n;
}

// A 400 x 300 window with a Column, on a copy of the dark theme the tests add rules to.
struct Scene {
    wb::Context ctx;
    std::shared_ptr<wb::Theme> theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    Scene() {
        ctx.setAppleModifiers(false);
        ctx.setTheme(theme);
    }
    const wb::DrawList& paint() {
        ctx.update(0);
        return ctx.paintWindow(win);
    }
    wb::Command& command(std::string id, std::string label) {
        return ctx.commands().add(std::move(id), std::move(label));
    }
    void ptr(wb::PointerAction a, wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0, 0, 0, {}});
        ctx.update(0);
    }
    void key(wb::Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.update(0);
    }
};

// The first widget under `w` (depth first, w included) whose typeName is `type` (and tag `tag`,
// when given).
wb::Widget* findType(wb::Widget& w, std::string_view type, std::string_view tag = {}) {
    if (w.typeName() == type && (tag.empty() || w.tag() == tag)) return &w;
    for (const auto& c : w.children())
        if (wb::Widget* f = findType(*c, type, tag)) return f;
    return nullptr;
}

// The commands drawing texture `id`.
std::vector<std::size_t> commandsWith(const wb::DrawList& dl, wb::TextureId id) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < dl.commands.size(); ++i)
        if (dl.commands[i].texture == id && dl.commands[i].indexCount > 0) out.push_back(i);
    return out;
}

bool hasRgb(const wb::DrawList& dl, wb::Color c) {
    const std::uint32_t rgb = c.packABGR() & 0x00ffffffu;
    return std::ranges::any_of(dl.vertices, [&](const wb::Vertex& v) { return (v.color & 0x00ffffffu) == rgb; });
}

// The bounding box of a command's vertex positions and of their uvs.
struct Extent {
    wb::Rect pos, uv;
};
Extent extentOf(const wb::DrawList& dl, std::size_t cmd) {
    const wb::DrawCmd& c = dl.commands[cmd];
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
    for (std::uint32_t i = 0; i < c.indexCount; ++i) {
        const wb::Vertex& v = dl.vertices[dl.indices[c.indexOffset + i]];
        x0 = std::min(x0, v.pos.x);
        y0 = std::min(y0, v.pos.y);
        x1 = std::max(x1, v.pos.x);
        y1 = std::max(y1, v.pos.y);
        u0 = std::min(u0, v.uv.x);
        v0 = std::min(v0, v.uv.y);
        u1 = std::max(u1, v.uv.x);
        v1 = std::max(v1, v.uv.y);
    }
    return {{x0, y0, x1 - x0, y1 - y0}, {u0, v0, u1 - u0, v1 - v0}};
}

bool near(wb::Rect a, wb::Rect b, float eps = 1.f) {
    return std::abs(a.x - b.x) <= eps && std::abs(a.y - b.y) <= eps && std::abs(a.w - b.w) <= eps &&
           std::abs(a.h - b.h) <= eps;
}

// ---- The factories ----

wb::Widget& checkedBox(Scene& s) { return s.col.add<wb::Checkbox>("Check", true); }
wb::Widget& mixedBox(Scene& s) { return s.col.add<wb::Checkbox>("Mixed").setIndeterminate(true); }
wb::Widget& checkedRadio(Scene& s) { return s.col.add<wb::Radio>("Radio", true); }
wb::Widget& slider(Scene& s) { return s.col.add<wb::Slider>(0.f, 1.f, 0.5f); }
wb::Widget& progress(Scene& s) { return s.col.add<wb::ProgressBar>().setValue(0.5f); }

// A 200 x 100 area holding a 300-high block: the vertical bar shows.
wb::Widget& scrolled(Scene& s) {
    auto& sa = s.col.add<wb::ScrollArea>();
    sa.layout().preferred = wb::Size{200, 100};
    sa.layout().crossAlign = wb::Align::Start;
    sa.add<wb::Widget>().layout().preferred.h = 300;
    s.ctx.update(0);
    sa.setScrollOffset({0, 50});
    return sa;
}

// A ScrollArea (or subclass) at its top, refreshing through the Refresh action: the pull-to-refresh
// room is open (at once: a bare Context's overscroll is Off) and shows part "refresh".
wb::Widget& startRefresh(Scene& s, wb::ScrollArea& sa) {
    sa.setScrollOffset({0, 0});
    s.ctx.update(0);
    sa.setPullToRefresh(true);
    REQUIRE(wb::TestAccess::accessAction(sa, wb::AccessAction::Refresh));
    REQUIRE(sa.refreshing());
    return sa;
}
wb::Widget& scrollRefreshing(Scene& s) { return startRefresh(s, static_cast<wb::ScrollArea&>(scrolled(s))); }

wb::Widget& dropdown(Scene& s) { return s.col.add<wb::Dropdown>(std::vector<std::string>{"One", "Two"}); }
wb::Widget& combo(Scene& s) {
    auto& c = s.col.add<wb::ComboBox>(std::vector<std::string>{"One", "Two"}, "Some text");
    c.selectAll();
    return c;
}
wb::Widget& textField(Scene& s) {
    auto& t = s.col.add<wb::TextField>("Some text");
    t.selectAll();
    return t;
}
wb::Widget& numberField(Scene& s) {
    auto& n = s.col.add<wb::NumberField>(5);
    n.setRange(0, 10);
    n.selectAll();
    return n;
}

// The bars of a ValueBar: the fill at 0.5; a hit from 0.8 to 0.3 (the lag); a heal from 0.3 to
// 0.8 (the gain), each 0.05 s in.
wb::Widget& valueFill(Scene& s) { return s.col.add<wb::ValueBar>().setValueImmediate(0.5f); }
wb::Widget& valueLag(Scene& s) {
    auto& v = s.col.add<wb::ValueBar>();
    s.ctx.update(0);
    v.setValueImmediate(0.8f).setValue(0.3f);
    s.ctx.update(0.05);
    return v;
}
wb::Widget& valueGain(Scene& s) {
    auto& v = s.col.add<wb::ValueBar>();
    s.ctx.update(0);
    v.setValueImmediate(0.3f).setValue(0.8f);
    s.ctx.update(0.05);
    return v;
}

// An open menu: a checked command, then a submenu.
wb::Widget& menu(Scene& s) {
    auto& anchor = s.col.add<wb::Button>("Anchor");
    anchor.layout().crossAlign = wb::Align::Start;
    auto& m = s.win.overlay().add<wb::Menu>();
    wb::Command& c = s.command("grid", "Grid");
    c.setCheckable(true).setChecked(true);
    wb::MenuItem& it = m.addCommand(c);
    m.addSubmenu("More").addAction("Inner", [] {});
    s.ctx.update(0);
    m.showBelow(anchor);
    s.ctx.update(0);
    s.ctx.update(1);
    return it;
}

// The same menu's submenu item (its arrow shows).
wb::Widget& submenuItem(Scene& s) {
    auto& checkedItem = static_cast<wb::MenuItem&>(menu(s));
    for (const auto& c : checkedItem.parent()->children())
        if (auto* it = dynamic_cast<wb::MenuItem*>(c.get()); it && it->submenu()) return *it;
    FAIL("no submenu item");
    return checkedItem;
}

// Three closable tabs, the first current, with the insert caret at 1.
wb::Widget& tabs(Scene& s) {
    auto& bar = s.col.add<wb::TabBar>();
    for (const char* t : {"First", "Second", "Third"}) bar.addTab({.text = t, .closable = true});
    bar.setInsertIndicator(1);
    return bar;
}
// A strip too narrow for its tabs: the overflow chevron shows.
wb::Widget& overflowingTabs(Scene& s) {
    auto& bar = s.col.add<wb::TabBar>();
    for (int i = 0; i < 12; ++i) bar.addTab({.text = "A long tab " + std::to_string(i)});
    return bar;
}

// Five icon buttons in a 100-wide toolbar: the overflow button shows.
wb::Widget& toolbarOverflow(Scene& s) {
    auto& bar = s.col.add<wb::Toolbar>();
    bar.layout().crossAlign = wb::Align::Start;
    bar.layout().preferred.w = 100;
    for (const char* id : {"a", "b", "c", "d", "e"})
        bar.addCommand(s.command(id, id).setIcon(wb::Icon{wb::TextureId{1}, {16, 16}}));
    s.ctx.update(0);
    REQUIRE(bar.overflowButton() != nullptr);
    return *bar.overflowButton();
}

wb::Widget& toast(Scene& s) {
    wb::Toast& t = wb::notify(s.win, "Saved", {.seconds = 0});
    s.ctx.update(0);
    s.ctx.update(1);
    return t;
}

wb::Widget& dialog(Scene& s) {
    auto& d = s.win.overlay().add<wb::Dialog>("Title");
    d.add<wb::Label>("Body");
    d.setResizable(true);
    d.open();
    s.ctx.update(0);
    s.ctx.update(1);
    return d;
}

wb::Widget& splitter(Scene& s) {
    auto& sp = s.col.add<wb::Splitter>();
    sp.layout().preferred = wb::Size{300, 100};
    sp.add<wb::Widget>();
    sp.add<wb::Widget>();
    return sp;
}

// ---- The editor widgets' factories (Task 7) ----

std::shared_ptr<wb::StringListModel> rowsModel(std::size_t n) {
    std::vector<std::string> v;
    for (std::size_t i = 0; i < n; ++i) v.push_back("Row " + std::to_string(i));
    return std::make_shared<wb::StringListModel>(std::move(v));
}

// A 200 x 100 ListView of 30 20-unit rows, scrolled: the vertical bar shows.
wb::ListView& listView(Scene& s) {
    auto& v = s.col.add<wb::ListView>();
    v.layout().preferred = wb::Size{200, 100};
    v.layout().crossAlign = wb::Align::Start;
    v.setModel(rowsModel(30)).setRowHeight(20);
    s.ctx.update(0);
    v.setScrollOffset({0, 50});
    return v;
}
wb::Widget& list(Scene& s) { return listView(s); }
wb::Widget& listRefreshing(Scene& s) { return startRefresh(s, listView(s)); }

// Row 0 of a ListView dragged between rows 2 and 3: the drop indicator shows.
wb::Widget& listDrop(Scene& s) {
    auto& v = s.col.add<wb::ListView>();
    v.layout().preferred = wb::Size{200, 200};
    v.layout().crossAlign = wb::Align::Start;
    v.setModel(rowsModel(8)).setRowHeight(20).setDragEnabled(true).setDropEnabled(true);
    s.ctx.update(0);
    const wb::Rect r0 = v.itemRect(0), r3 = v.itemRect(3);
    s.ptr(wb::PointerAction::Down, {r0.x + 50, r0.y + 10});
    s.ptr(wb::PointerAction::Move, {r0.x + 50, r0.y + 16});
    s.ptr(wb::PointerAction::Move, {r3.x + 50, r3.y + 2});
    REQUIRE(v.dropIndicator());
    return v;
}

// A tree whose first row has children (collapsed): its expander shows.
wb::Widget& treeRow(Scene& s) {
    auto store = std::make_shared<wb::TreeStore>();
    const wb::ItemKey parent = store->add(wb::kRootItem, "Parent");
    store->add(parent, "Child");
    auto& t = s.col.add<wb::TreeView>();
    t.layout().preferred = wb::Size{200, 100};
    t.layout().crossAlign = wb::Align::Start;
    t.setModel(store);
    s.ctx.update(0);
    REQUIRE(t.itemAt(0) != nullptr);
    return *t.itemAt(0);
}

// A two-column table of 30 rows sorted by its first column.
wb::TableView& tableView(Scene& s) {
    auto& t = s.col.add<wb::TableView>();
    t.layout().preferred = wb::Size{300, 150};
    t.layout().crossAlign = wb::Align::Start;
    t.setModel(rowsModel(30));
    t.setColumns({wb::TableColumn{.title = "Name", .width = 100}, wb::TableColumn{.title = "Other", .width = 100}});
    t.setSort(0, wb::SortOrder::Ascending);
    s.ctx.update(0);
    return t;
}
wb::Widget& tableHeader(Scene& s) { return tableView(s).header(); }

// A 400 x 200 GridView of 40 cells (three columns of 96 x 112 cells), scrolled: its bar shows.
wb::GridView& gridView(Scene& s, std::size_t cells = 40) {
    auto& g = s.col.add<wb::GridView>();
    g.layout().preferred = wb::Size{400, 200};
    g.setModel(rowsModel(cells));
    s.ctx.update(0);
    return g;
}
wb::Widget& grid(Scene& s) {
    auto& g = gridView(s);
    g.setScrollOffset({0, 50});
    return g;
}
wb::Widget& gridRefreshing(Scene& s) { return startRefresh(s, gridView(s)); }
// A marquee (multiple selection) dragged from the empty space right of the third column.
wb::Widget& gridMarquee(Scene& s) {
    auto& g = gridView(s);
    g.setSelectionMode(wb::SelectionMode::Multi);
    const wb::Rect b = g.bounds();
    s.ptr(wb::PointerAction::Down, {b.x + 350, b.y + 20});
    s.ptr(wb::PointerAction::Move, {b.x + 150, b.y + 100});
    REQUIRE(g.marquee());
    return g;
}
// Cell 0 dragged to the left quarter of cell 2: the drop indicator shows (between cells).
wb::Widget& gridDrop(Scene& s) {
    auto& g = gridView(s, 6);
    g.setDragEnabled(true).setDropEnabled(true);
    s.ctx.update(0);
    const wb::Rect c0 = g.itemRect(0), c2 = g.itemRect(2);
    s.ptr(wb::PointerAction::Down, {c0.x + 48, c0.y + 40});
    s.ptr(wb::PointerAction::Move, {c0.x + 48, c0.y + 50});
    s.ptr(wb::PointerAction::Move, {c2.x + 5, c2.y + 40});
    REQUIRE(g.dropIndicator());
    return g;
}

// A PropertyGrid of one object: an array "tags" of three strings (movable) and a float "scale" in
// category "General". The array row is expanded, so its elements show their grips.
struct Props {
    std::vector<std::string> tags{"a", "b", "c"};
    double scale = 1;
};
wb::PropertyGrid& propertyGrid(Scene& s) {
    auto data = std::make_shared<Props>();
    auto arr = std::make_shared<wb::PropertyArray>();
    arr->size = [data](std::size_t) { return data->tags.size(); };
    arr->move = [data](std::size_t, std::size_t from, std::size_t to) {
        const std::string v = data->tags[from];
        data->tags.erase(data->tags.begin() + static_cast<std::ptrdiff_t>(from));
        data->tags.insert(data->tags.begin() + static_cast<std::ptrdiff_t>(to), v);
    };
    arr->element = [data](std::size_t i) {
        wb::PropertyDesc d;
        d.id = "x";
        d.type = wb::PropertyType::String;
        d.get = [data, i](std::size_t) { return wb::PropertyValue(data->tags.at(i)); };
        d.set = [data, i](std::size_t, const wb::PropertyValue& v) { data->tags.at(i) = std::get<std::string>(v); };
        return d;
    };
    wb::PropertyDesc tags;
    tags.id = "tags";
    tags.type = wb::PropertyType::Array;
    tags.array = arr;
    wb::PropertyDesc scale;
    scale.id = "scale";
    scale.meta.category = "General";
    scale.get = [data](std::size_t) { return wb::PropertyValue(data->scale); };
    scale.set = [data](std::size_t, const wb::PropertyValue& v) { data->scale = std::get<double>(v); };
    wb::PropertySet set;
    set.objects = 1;
    set.properties.push_back(std::move(tags));
    set.properties.push_back(std::move(scale));
    auto& g = s.col.add<wb::PropertyGrid>();
    g.layout().preferred = wb::Size{380, 280};
    g.setSearchVisible(false);
    g.setProperties(std::move(set));
    s.ctx.update(0);
    REQUIRE(g.rowFor({"tags"}) != nullptr);
    g.rowFor({"tags"})->setExpanded(true);
    s.ctx.update(0);
    return g;
}
wb::Widget& propertyArrow(Scene& s) { return *propertyGrid(s).rowFor({"tags"}); }
wb::Widget& propertyGrip(Scene& s) {
    wb::PropertyRow* r = propertyGrid(s).rowFor({"tags", "1"});
    REQUIRE(r != nullptr);
    REQUIRE(r->grip());
    return *r;
}
// Element 2's grip dragged over the upper half of element 0: the insert line shows above it.
wb::Widget& propertyInsert(Scene& s) {
    wb::PropertyGrid& g = propertyGrid(s);
    wb::PropertyRow* from = g.rowFor({"tags", "2"});
    wb::PropertyRow* to = g.rowFor({"tags", "0"});
    REQUIRE(from != nullptr);
    REQUIRE(to != nullptr);
    const wb::Vec2 grip = from->grip()->center();
    const wb::Rect t = to->bounds();
    s.ptr(wb::PointerAction::Down, grip);
    s.ptr(wb::PointerAction::Move, {grip.x, grip.y - 10});
    REQUIRE(s.ctx.dragActive());
    s.ptr(wb::PointerAction::Move, {t.x + t.w * 0.5f, t.y + 2});
    return *to;
}
wb::Widget& propertyCategory(Scene& s) {
    wb::Widget* c = findType(propertyGrid(s), "PropertyCategory");
    REQUIRE(c != nullptr);
    return *c;
}

// A ColorPicker at half alpha (its previews and the alpha strip's checkerboard show).
wb::Widget& colorPicker(Scene& s) {
    auto& p = s.col.add<wb::ColorPicker>();
    p.layout().crossAlign = wb::Align::Start;
    p.setColor({0.2f, 0.4f, 0.8f, 0.5f});
    s.ctx.update(0);
    return p;
}
wb::Widget& colorArea(Scene& s) {
    wb::Widget* a = findType(colorPicker(s), "ColorArea");
    REQUIRE(a != nullptr);
    return *a;
}
wb::Widget& alphaStrip(Scene& s) {
    wb::Widget* a = findType(colorPicker(s), "ColorStrip", "alpha");
    REQUIRE(a != nullptr);
    return *a;
}
// A translucent colour: half the swatch over the checkerboard.
wb::Widget& colorButton(Scene& s) { return s.col.add<wb::ColorButton>(wb::ColorF{1, 0, 0, 0.5f}); }

// A dock drop overlay over a DockSpace: a preview and two markers, the second in use.
wb::Widget& dockOverlay(Scene& s) {
    auto& space = s.col.add<wb::DockSpace>();
    space.layout().preferred = wb::Size{300, 200};
    space.addPanel("a", "A");
    s.ctx.update(0);
    auto& o = s.win.overlay().add<wb::detail::DockDropOverlay>();
    o.show(space, {10, 10, 100, 80}, {{150, 50, 32, 32}, {190, 50, 32, 32}},
           {wb::DockSide::Left, wb::DockSide::Center}, 1, nullptr, std::nullopt);
    return o;
}

// A 300 x 100 TextEdit of 40 numbered lines (line numbers on), lines 2-5 a region.
wb::TextEdit& textEdit(Scene& s) {
    std::string text;
    for (int i = 0; i < 40; ++i) text += (i ? "\nline " : "line ") + std::to_string(i);
    auto& te = s.col.add<wb::TextEdit>(text);
    te.layout().preferred = wb::Size{300, 100};
    te.layout().crossAlign = wb::Align::Start;
    te.setLineNumbers(true);
    te.setFoldRegions({{2, 5}});
    s.ctx.update(0);
    return te;
}
// Scrolled a line down (the region's start stays in view): the vertical bar shows.
wb::Widget& editor(Scene& s) {
    auto& te = textEdit(s);
    te.setScrollOffset({0, 20});
    return te;
}
wb::Widget& editorRefreshing(Scene& s) { return startRefresh(s, textEdit(s)); }
wb::Widget& editorSelection(Scene& s) { return textEdit(s).selectAll(); }
// Focused with a caret: its line is the current line.
wb::Widget& editorCurrentLine(Scene& s) {
    auto& te = textEdit(s);
    te.focus();
    s.ctx.update(0);
    REQUIRE(te.hasFocus());
    return te;
}
// "line 1" found: the first match current (selected), the others plain matches.
wb::Widget& editorFind(Scene& s) {
    auto& te = textEdit(s);
    te.setSearch("line", {});
    s.ctx.update(0);
    REQUIRE(te.findNext());
    s.ctx.update(0);
    return te;
}
wb::Widget& editorFolded(Scene& s) {
    auto& te = textEdit(s);
    REQUIRE(te.fold(2));
    s.ctx.update(0);
    return te;
}

wb::Widget& editorMark(Scene& s) {
    auto& te = textEdit(s);
    te.setText("a\xE2\x80\xAE" "b").setDirectionMarksShown(true);
    s.ctx.update(0);
    return te;
}

enum class Kind { Box, Mark };
enum class ShapeIn { Foreground, Border };

struct Entry {
    std::string_view type, part;
    Kind kind;
    wb::Widget& (*make)(Scene&);
    wb::WidgetStates states{};  // the rules' states (a built-in rule in that state would win)
    ShapeIn shape = ShapeIn::Foreground;
};

// The game-facing rows of the catalogue (Task 6).
const std::vector<Entry>& catalogue() {
    static const std::vector<Entry> entries{
        {"Checkbox", "indicator", Kind::Box, checkedBox, wb::WidgetState::Checked},
        {"Checkbox", "indicator", Kind::Mark, checkedBox, wb::WidgetState::Checked},
        {"Checkbox", "mixed", Kind::Box, mixedBox},
        {"Checkbox", "mixed", Kind::Mark, mixedBox},
        {"Radio", "indicator", Kind::Box, checkedRadio, wb::WidgetState::Checked},
        {"Radio", "indicator", Kind::Mark, checkedRadio, wb::WidgetState::Checked},
        {"Slider", "track", Kind::Box, slider},
        {"Slider", "fill", Kind::Box, slider},
        {"Slider", "thumb", Kind::Box, slider},
        {"ProgressBar", "fill", Kind::Box, progress},
        {"ScrollArea", "thumb", Kind::Box, scrolled},
        {"ScrollArea", "track", Kind::Box, scrolled},
        {"ScrollArea", "refresh", Kind::Box, scrollRefreshing},
        {"ScrollArea", "refresh", Kind::Mark, scrollRefreshing},
        {"Dropdown", "arrow", Kind::Mark, dropdown},
        {"ComboBox", "arrow", Kind::Mark, combo},
        {"ComboBox", "selection", Kind::Box, combo},
        {"TextField", "selection", Kind::Box, textField},
        {"NumberField", "selection", Kind::Box, numberField},
        {"NumberField", "fill", Kind::Box, numberField},
        {"ValueBar", "fill", Kind::Box, valueFill},
        {"ValueBar", "lag", Kind::Box, valueLag},
        {"ValueBar", "gain", Kind::Box, valueGain},
        {"MenuItem", "check", Kind::Mark, menu},
        {"MenuItem", "arrow", Kind::Mark, submenuItem},
        {"TabBar", "", Kind::Box, tabs},
        {"TabBar", "tab", Kind::Box, tabs},
        {"TabBar", "indicator", Kind::Box, tabs},
        {"TabBar", "insert", Kind::Box, tabs},
        {"TabBar", "close", Kind::Box, tabs},
        {"TabBar", "close", Kind::Mark, tabs},
        {"TabBar", "overflow", Kind::Mark, overflowingTabs},
        {"ToolbarOverflow", "", Kind::Mark, toolbarOverflow},
        {"Toast", "accent", Kind::Box, toast},
        {"Toast", "close", Kind::Mark, toast},
        {"Dialog", "", Kind::Box, dialog},
        {"Dialog", "card", Kind::Box, dialog},
        {"Dialog", "grip", Kind::Mark, dialog},
        {"Splitter", "handle", Kind::Box, splitter},
        {"Splitter", "handle", Kind::Mark, splitter, {}, ShapeIn::Border},
        // The editor rows (Task 7). ItemView's parts are a ListView's here (every ItemView lists
        // them), ViewItem's a TreeRow's.
        {"ListView", "thumb", Kind::Box, list},
        {"ListView", "track", Kind::Box, list},
        {"ListView", "dropIndicator", Kind::Box, listDrop},
        {"ListView", "refresh", Kind::Box, listRefreshing},
        {"ListView", "refresh", Kind::Mark, listRefreshing},
        {"TreeRow", "branch", Kind::Mark, treeRow},
        {"TableHeader", "section", Kind::Box, tableHeader},
        {"TableHeader", "sortArrow", Kind::Mark, tableHeader},
        {"GridView", "thumb", Kind::Box, grid},
        {"GridView", "track", Kind::Box, grid},
        {"GridView", "marquee", Kind::Box, gridMarquee},
        {"GridView", "dropIndicator", Kind::Box, gridDrop},
        {"GridView", "refresh", Kind::Box, gridRefreshing},
        {"GridView", "refresh", Kind::Mark, gridRefreshing},
        {"PropertyRow", "arrow", Kind::Mark, propertyArrow},
        {"PropertyRow", "grip", Kind::Mark, propertyGrip},
        {"PropertyRow", "insert", Kind::Box, propertyInsert},
        {"PropertyCategory", "arrow", Kind::Mark, propertyCategory},
        {"ColorPicker", "preview", Kind::Box, colorPicker},
        {"ColorPicker", "checker", Kind::Box, colorPicker},
        {"ColorArea", "marker", Kind::Mark, colorArea, {}, ShapeIn::Border},
        {"ColorStrip", "thumb", Kind::Box, alphaStrip},
        {"ColorStrip", "checker", Kind::Box, alphaStrip},
        {"ColorButton", "swatch", Kind::Box, colorButton},
        {"ColorButton", "checker", Kind::Box, colorButton},
        {"DockDropOverlay", "preview", Kind::Box, dockOverlay},
        {"DockDropOverlay", "marker", Kind::Box, dockOverlay},
        {"DockDropOverlay", "marker", Kind::Mark, dockOverlay},
        {"DockDropOverlay", "markerHot", Kind::Box, dockOverlay},
        {"DockDropOverlay", "markerHot", Kind::Mark, dockOverlay},
        {"TextEdit", "thumb", Kind::Box, editor},
        {"TextEdit", "track", Kind::Box, editor},
        {"TextEdit", "selection", Kind::Box, editorSelection},
        {"TextEdit", "current-line", Kind::Box, editorCurrentLine},
        {"TextEdit", "find-match", Kind::Box, editorFind},
        {"TextEdit", "find-current", Kind::Box, editorFind},
        {"TextEdit", "gutter", Kind::Box, editor},
        {"TextEdit", "fold", Kind::Box, editorFolded},
        {"TextEdit", "direction-mark", Kind::Box, editorMark},
        {"TextEdit", "fold-marker", Kind::Mark, editor},
        {"TextEdit", "refresh", Kind::Box, editorRefreshing},
        {"TextEdit", "refresh", Kind::Mark, editorRefreshing},
    };
    return entries;
}

// The text parts: they draw only text, so they take no image.
constexpr std::array<std::string_view, 8> kTextParts{
    "placeholder", "prefix", "suffix", "shortcut", "title", "line-number", "line-number-current", "empty"};

std::string nameOf(const Entry& e) {
    std::string n(e.type);
    if (!e.part.empty()) n += "::" + std::string(e.part);
    n += e.kind == Kind::Box ? " box" : " mark";
    return n;
}

wb::Selector selectorOf(const Entry& e) {
    return {.type = std::string(e.type), .states = e.states, .part = std::string(e.part)};
}

// The patch that gives the entry's image texture `id` (and `tint`, when set).
wb::StylePatch imagePatch(const Entry& e, std::uint32_t id, std::optional<wb::Color> tint = std::nullopt) {
    wb::StylePatch p;
    if (e.kind == Kind::Box) {
        p.skin = nine(id);
        p.skinTint = tint;
    } else {
        p.mark = nine(id);
        p.markTint = tint;
    }
    return p;
}

// The code skin that gives the entry's image texture `id`.
wb::PartSkin imageSkin(const Entry& e, std::uint32_t id) {
    if (e.kind == Kind::Box) return {.skin = nine(id)};
    return {.mark = nine(id)};
}

// The patch that draws the entry's mark shape in kShape.
wb::StylePatch shapePatch(const Entry& e) {
    wb::StylePatch p;
    if (e.shape == ShapeIn::Border) p.border = kShape;
    else p.foreground = kShape;
    return p;
}

}  // namespace

TEST_CASE("every catalogued part draws its skin") {
    std::uint32_t id = 100;
    for (const Entry& e : catalogue()) {
        ++id;
        const std::string name = nameOf(e);
        SUBCASE(name.c_str()) {
            Scene s;
            s.theme->rule(selectorOf(e), imagePatch(e, id));
            e.make(s);
            CHECK_FALSE(commandsWith(s.paint(), tex(id)).empty());
        }
    }
}

TEST_CASE("every catalogued part draws a code skin") {
    std::uint32_t id = 400;
    for (const Entry& e : catalogue()) {
        ++id;
        const std::string name = nameOf(e);
        SUBCASE(name.c_str()) {
            Scene s;
            wb::Widget& w = e.make(s);
            s.paint();
            w.setSkin(e.part, e.states, imageSkin(e, id));
            CHECK_FALSE(commandsWith(s.paint(), tex(id)).empty());
            // Removing it removes the image.
            w.setSkin(e.part, e.states, std::nullopt);
            CHECK(commandsWith(s.paint(), tex(id)).empty());
        }
    }
}

TEST_CASE("every catalogued mark draws its image and not its shape") {
    std::uint32_t id = 200;
    for (const Entry& e : catalogue()) {
        ++id;
        if (e.kind != Kind::Mark) continue;
        const std::string name = nameOf(e);
        SUBCASE(name.c_str()) {
            Scene s;
            s.theme->rule(selectorOf(e), shapePatch(e));
            e.make(s);
            // The shape draws without an image.
            CHECK(hasRgb(s.paint(), kShape));
            s.theme->rule(selectorOf(e), imagePatch(e, id));
            const wb::DrawList& dl = s.paint();
            CHECK_FALSE(commandsWith(dl, tex(id)).empty());
            CHECK_FALSE(hasRgb(dl, kShape));
        }
    }
}

TEST_CASE("every catalogued part honours its tint") {
    std::uint32_t id = 300;
    const wb::Color tint{10, 200, 30, 255};
    for (const Entry& e : catalogue()) {
        ++id;
        const std::string name = nameOf(e);
        SUBCASE(name.c_str()) {
            Scene s;
            s.theme->rule(selectorOf(e), imagePatch(e, id, tint));
            e.make(s);
            const wb::DrawList& dl = s.paint();
            const auto cmds = commandsWith(dl, tex(id));
            REQUIRE_FALSE(cmds.empty());
            for (std::size_t c : cmds) {
                const wb::DrawCmd& cmd = dl.commands[c];
                for (std::uint32_t k = 0; k < cmd.indexCount; ++k)
                    CHECK(dl.vertices[dl.indices[cmd.indexOffset + k]].color == tint.packABGR());
            }
        }
    }
}

TEST_CASE("appending track keeps every existing part index") {
    using List = std::vector<std::string_view>;
    auto parts = [](const wb::Widget& w) {
        const auto p = wb::TestAccess::styleParts(w);
        return List(p.begin(), p.end());
    };
    auto prefix = [](const List& l, std::size_t n) {
        return List(l.begin(), l.begin() + static_cast<std::ptrdiff_t>(std::min(n, l.size())));
    };
    Scene s;
    // The 3c lists.
    const List scroll3c{"thumb"};
    const List scroll = parts(scrolled(s));
    CHECK(prefix(scroll, scroll3c.size()) == scroll3c);
    CHECK(scroll == List{"thumb", "track", "refresh"});  // "refresh" appended in batch 9
    CHECK(parts(checkedBox(s)) == List{"indicator", "mixed"});
    CHECK(parts(checkedRadio(s)) == List{"indicator"});
    CHECK(parts(slider(s)) == List{"track", "fill", "thumb"});
    CHECK(parts(progress(s)) == List{"fill"});
    CHECK(parts(dropdown(s)) == List{"arrow", "placeholder"});
    CHECK(parts(combo(s)) == List{"selection", "placeholder", "arrow"});
    CHECK(parts(textField(s)) == List{"selection", "placeholder"});
    CHECK(parts(numberField(s)) == List{"selection", "placeholder", "prefix", "fill", "suffix"});
    CHECK(parts(valueFill(s)) == List{"fill", "lag", "gain"});
    CHECK(parts(tabs(s)) == List{"tab", "close", "indicator", "overflow", "insert"});
    CHECK(parts(splitter(s)) == List{"handle"});
    Scene m;
    CHECK(parts(menu(m)) == List{"check", "shortcut", "arrow"});
    Scene t;
    CHECK(parts(toast(t)) == List{"accent", "close"});
    Scene d;
    CHECK(parts(dialog(d)) == List{"card", "title", "grip"});
}

TEST_CASE("a Slider fill reveals and a stretched fill follows the value") {
    Scene s;
    auto& sl = static_cast<wb::Slider&>(slider(s));
    s.theme->rule({.type = "Slider", .part = "fill"}, {.skin = nine(50)});
    const wb::DrawList& dl = s.paint();
    const auto cmds = commandsWith(dl, tex(50));
    REQUIRE(cmds.size() == 1);
    const Extent half = extentOf(dl, cmds[0]);
    const wb::Rect c = sl.bounds().inset(sl.style().padding);
    // Stretched over the fill: from the track's start to the thumb's centre.
    CHECK(half.pos.x == doctest::Approx(c.x));
    const float halfW = half.pos.w;
    CHECK(halfW == doctest::Approx(8 + 0.5f * (c.w - 16)));
    sl.setValue(1);
    const wb::DrawList& full = s.paint();
    const Extent whole = extentOf(full, commandsWith(full, tex(50))[0]);
    CHECK(whole.pos.w == doctest::Approx(c.w - 8));
    CHECK(whole.uv.w == doctest::Approx(half.uv.w));  // the whole image, stretched

    // Reveal: the skin lies over the whole track and is clipped to the fill.
    sl.setValue(0.5f);
    s.theme->rule({.type = "Slider", .part = "fill"}, {.skinFit = wb::SkinFit::Reveal});
    const wb::DrawList& rv = s.paint();
    const auto rc = commandsWith(rv, tex(50));
    REQUIRE(rc.size() == 1);
    const Extent e = extentOf(rv, rc[0]);
    CHECK(e.pos.x == doctest::Approx(c.x));
    CHECK(e.pos.w == doctest::Approx(c.w));
    const wb::Rect clip = rv.commands[rc[0]].clip;
    CHECK(clip.x == doctest::Approx(c.x));
    CHECK(clip.w == doctest::Approx(halfW));
}

TEST_CASE("an indeterminate ProgressBar segment reveals its skin") {
    Scene s;
    auto& bar = s.col.add<wb::ProgressBar>().setIndeterminate(true);
    s.theme->rule({.type = "ProgressBar", .part = "fill"}, {.skin = nine(51), .skinFit = wb::SkinFit::Reveal});
    s.ctx.update(0);
    s.ctx.update(0.5);
    const wb::DrawList& dl = s.paint();
    const auto cmds = commandsWith(dl, tex(51));
    REQUIRE(cmds.size() == 1);
    const wb::Rect c = bar.bounds().inset(bar.style().padding);
    const Extent e = extentOf(dl, cmds[0]);
    CHECK(e.pos.x == doctest::Approx(c.x));
    CHECK(e.pos.w == doctest::Approx(c.w));
    const wb::Rect clip = dl.commands[cmds[0]].clip;
    CHECK(clip.w > 0);
    CHECK(clip.w < c.w);
    CHECK(clip.x >= c.x - 0.5f);
}

TEST_CASE("ScrollArea's track draws under the thumb only while the bar shows") {
    Scene s;
    auto& sa = static_cast<wb::ScrollArea&>(scrolled(s));
    s.theme->rule({.type = "ScrollArea", .part = "track"}, {.skin = nine(52)});
    s.theme->rule({.type = "ScrollArea", .part = "thumb"}, {.skin = nine(53)});
    const wb::DrawList& dl = s.paint();
    const auto track = commandsWith(dl, tex(52)), thumb = commandsWith(dl, tex(53));
    REQUIRE(track.size() == 1);
    REQUIRE(thumb.size() == 1);
    CHECK(track[0] < thumb[0]);
    const Extent t = extentOf(dl, track[0]), th = extentOf(dl, thumb[0]);
    CHECK(t.pos.h > th.pos.h);
    CHECK(t.pos.x == doctest::Approx(th.pos.x));
    // Without overflow there is no bar, and no track.
    sa.children().front()->layout().preferred.h = 50;
    sa.children().front()->invalidateLayout();
    const wb::DrawList& none = s.paint();
    CHECK(commandsWith(none, tex(52)).empty());
    CHECK(commandsWith(none, tex(53)).empty());
}

// Whether a vertex of a command not drawing texture `except` lies strictly inside `r`.
bool drawsInside(const wb::DrawList& dl, wb::Rect r, wb::TextureId except) {
    for (const wb::DrawCmd& c : dl.commands) {
        if (c.texture == except || c.effect == wb::Effect::Layer || c.effect == wb::Effect::Backdrop) continue;
        for (std::uint32_t k = 0; k < c.indexCount; ++k) {
            const wb::Vec2 v = dl.vertices[dl.indices[c.indexOffset + k]].pos;
            if (v.x > r.x && v.x < r.x + r.w && v.y > r.y && v.y < r.y + r.h) return true;
        }
    }
    return false;
}

TEST_CASE("the built-in themes leave ScrollArea's track transparent") {
    for (const auto& th : {wb::themes::dark(), wb::themes::light()}) {
        const wb::Style st = th->resolve("ScrollArea", "", {}, "track");
        CHECK(st.background.a == 0);
        CHECK_FALSE(st.skin);
    }
    // On the stock rules, nothing but the thumb draws in the bar's column (the track's extent
    // along the bar: the area's height). The thumb is found by a skin.
    Scene s;
    auto& sa = scrolled(s);
    s.theme->rule({.type = "ScrollArea", .part = "thumb"}, {.skin = nine(59)});
    const wb::DrawList& dl = s.paint();
    const auto thumb = commandsWith(dl, tex(59));
    REQUIRE(thumb.size() == 1);
    const wb::Rect t = extentOf(dl, thumb[0]).pos;
    // Widened by half a unit, so a fill exactly as wide as the thumb has its vertices inside.
    const wb::Rect column{t.x - 0.5f, sa.bounds().y, t.w + 1, sa.bounds().h};
    CHECK(t.h < column.h);
    CHECK_FALSE(drawsInside(dl, column, tex(59)));
    // A track rule does draw there.
    s.theme->rule({.type = "ScrollArea", .part = "track"}, {.background = wb::Color{9, 9, 9, 255}});
    CHECK(drawsInside(s.paint(), column, tex(59)));
}

TEST_CASE("a Dropdown arrow mark draws in the markBox of the chevron") {
    Scene s;
    dropdown(s);
    // The chevron's own extent: the stroked shape's vertices (the stroke and its fringe add at
    // most 2 units on each side).
    s.theme->rule({.type = "Dropdown", .part = "arrow"}, {.foreground = kShape});
    const wb::DrawList& plain = s.paint();
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const wb::Vertex& v : plain.vertices)
        if ((v.color & 0x00ffffffu) == (kShape.packABGR() & 0x00ffffffu)) {
            x0 = std::min(x0, v.pos.x);
            y0 = std::min(y0, v.pos.y);
            x1 = std::max(x1, v.pos.x);
            y1 = std::max(y1, v.pos.y);
        }
    REQUIRE(x1 > x0);
    const wb::Rect shape{x0, y0, x1 - x0, y1 - y0};
    REQUIRE(shape.w > shape.h);  // a chevron wider than tall: the square is its width
    s.theme->rule({.type = "Dropdown", .part = "arrow"}, {.mark = nine(54)});
    const wb::DrawList& dl = s.paint();
    const auto cmds = commandsWith(dl, tex(54));
    REQUIRE(cmds.size() == 1);
    const wb::Rect m = extentOf(dl, cmds[0]).pos;
    // A square with the chevron's centre, as wide as the chevron (less its stroke).
    CHECK(m.w == doctest::Approx(m.h));
    CHECK(m.w <= shape.w);
    CHECK(m.w >= shape.w - 4);
    CHECK(near(wb::Rect{m.x + m.w * 0.5f, 0, 0, 0}, wb::Rect{shape.x + shape.w * 0.5f, 0, 0, 0}, 0.5f));
    CHECK(near(wb::Rect{0, m.y + m.h * 0.5f, 0, 0}, wb::Rect{0, shape.y + shape.h * 0.5f, 0, 0}, 2.f));
    CHECK(m.x <= shape.x + 2);
    CHECK(m.x + m.w >= shape.x + shape.w - 2);
}

TEST_CASE("a glow on a Slider thumb layers the thumb only") {
    Scene s;
    auto& sl = slider(s);
    s.theme->rule({.type = "Slider", .part = "thumb"}, {.spread = wb::SpreadEffect{.radius = 4}});
    s.theme->rule({.type = "Slider", .part = "track"}, {.skin = nine(55)});
    s.theme->rule({.type = "Slider", .part = "fill"}, {.skin = nine(56)});
    s.theme->rule({.type = "Slider", .part = "thumb"}, {.skin = nine(57)});
    const wb::DrawList& dl = s.paint();
    const std::uint64_t key = wb::detail::partLayerKey(sl.serial(), 3);
    std::size_t layer = 0;
    for (std::size_t i = 0; i < dl.layers.size(); ++i)
        if (dl.layers[i].key == key) layer = i + 1;
    REQUIRE(layer != 0);
    CHECK(dl.layers.size() == 1);
    const auto thumb = commandsWith(dl, tex(57)), track = commandsWith(dl, tex(55)), fill = commandsWith(dl, tex(56));
    REQUIRE(thumb.size() == 1);
    REQUIRE(track.size() == 1);
    REQUIRE(fill.size() == 1);
    CHECK(dl.commands[thumb[0]].layer == layer);
    CHECK(dl.commands[track[0]].layer == 0);
    CHECK(dl.commands[fill[0]].layer == 0);
}

TEST_CASE("Image honours image-rendering") {
    Scene s;
    s.col.add<wb::Image>(tex(58), wb::Size{16, 16});
    const wb::DrawList& dl = s.paint();
    auto filterOf = [&](const wb::DrawList& l) {
        const auto cmds = commandsWith(l, tex(58));
        REQUIRE(cmds.size() == 1);
        return l.commands[cmds[0]].filter;
    };
    CHECK(filterOf(dl) == wb::TextureFilter::Linear);
    s.theme->rule({.type = "Image"}, {.imageFilter = wb::TextureFilter::Nearest});
    CHECK(filterOf(s.paint()) == wb::TextureFilter::Nearest);
}

// A one-row sheet of four 16 x 16 frames at 10 fps.
TEST_CASE("a part flipbook and a mark flipbook advance on the frame clock through real widgets") {
    Scene s;
    wb::NineSlice sheet = nine(60, {64, 16});
    sheet.region = {0, 0, 16, 16};
    sheet.frames = {.count = 4, .fps = 10};
    wb::NineSlice marks = sheet;
    marks.texture = tex(61);
    auto& sl = slider(s);
    auto& box = checkedBox(s);
    sl.setSkin("thumb", {}, wb::PartSkin{.skin = sheet});
    box.setSkin("indicator", {}, wb::PartSkin{.mark = marks});
    auto frameOf = [](const wb::DrawList& dl, wb::TextureId id) {
        const auto cmds = commandsWith(dl, id);
        REQUIRE(cmds.size() == 1);
        return static_cast<int>(std::floor(extentOf(dl, cmds[0]).uv.x * 64 / 16 + 0.01f));
    };
    const wb::DrawList& first = s.paint();
    CHECK(frameOf(first, tex(60)) == 0);
    CHECK(frameOf(first, tex(61)) == 0);
    wb::test::clearRedraw(s.ctx);
    s.ctx.update(0.1);
    CHECK(s.ctx.needsRedraw());
    const wb::DrawList& second = s.ctx.paintWindow(s.win);
    CHECK(frameOf(second, tex(60)) == 1);
    CHECK(frameOf(second, tex(61)) == 1);
    s.ctx.update(0.25);
    const wb::DrawList& third = s.ctx.paintWindow(s.win);
    CHECK(frameOf(third, tex(60)) == 3);
    CHECK(frameOf(third, tex(61)) == 3);
}

// ---- The catalogue's completeness (Task 7) ----

namespace {

// The catalogue's type for a widget's parts: every ItemView but GridView lists ItemView's (the
// catalogue holds them as a ListView's), every ViewItem lists ViewItem's (as a TreeRow's).
std::string_view catalogueType(const wb::Widget& w) {
    if (dynamic_cast<const wb::ViewItem*>(&w)) return "TreeRow";
    if (dynamic_cast<const wb::ItemView*>(&w) && !dynamic_cast<const wb::GridView*>(&w)) return "ListView";
    return w.typeName();
}

bool catalogued(std::string_view type, std::string_view part) {
    if (std::ranges::find(kTextParts, part) != kTextParts.end()) return true;
    return std::ranges::any_of(catalogue(), [&](const Entry& e) { return e.type == type && e.part == part; });
}

void eachWidget(const wb::Widget& w, const std::function<void(const wb::Widget&)>& fn) {
    fn(w);
    for (const auto& c : w.children()) eachWidget(*c, fn);
}

using Factory = wb::Widget& (*)(Scene&);

// One of each public widget type (and, under them, the internal ones they build).
const std::vector<std::pair<std::string_view, Factory>>& everyWidget() {
    static const std::vector<std::pair<std::string_view, Factory>> factories{
        {"Label", [](Scene& s) -> wb::Widget& { return s.col.add<wb::Label>("Label"); }},
        {"Button", [](Scene& s) -> wb::Widget& { return s.col.add<wb::Button>("Button"); }},
        {"Checkbox", checkedBox},
        {"Radio", checkedRadio},
        {"Spacer", [](Scene& s) -> wb::Widget& { return s.col.add<wb::Spacer>(4.f); }},
        {"Separator", [](Scene& s) -> wb::Widget& { return s.col.add<wb::Separator>(); }},
        {"Image", [](Scene& s) -> wb::Widget& { return s.col.add<wb::Image>(tex(1), wb::Size{16, 16}); }},
        {"Slider", slider},
        {"ProgressBar", progress},
        {"Dropdown", dropdown},
        {"Panel", [](Scene& s) -> wb::Widget& { return s.col.add<wb::Panel>(); }},
        {"Row", [](Scene& s) -> wb::Widget& { return s.col.add<wb::Row>(); }},
        {"Column", [](Scene& s) -> wb::Widget& { return s.col.add<wb::Column>(); }},
        {"Grid", [](Scene& s) -> wb::Widget& { return s.col.add<wb::Grid>(); }},
        {"Canvas", [](Scene& s) -> wb::Widget& { return s.col.add<wb::Canvas>(); }},
        {"ScrollArea", scrolled},
        {"TextField", textField},
        {"NumberField", numberField},
        {"DragLabel", [](Scene& s) -> wb::Widget& { return s.col.add<wb::DragLabel>("Drag"); }},
        {"ComboBox", combo},
        {"ListView", list},
        {"TreeView", treeRow},
        {"GridView", grid},
        {"TableView", tableHeader},
        {"TabBar", tabs},
        {"TabView",
         [](Scene& s) -> wb::Widget& {
             auto& v = s.col.add<wb::TabView>();
             v.addPage<wb::Label>({.text = "Page"}, "Body");
             return v;
         }},
        {"Toolbar", toolbarOverflow},
        {"Splitter", splitter},
        {"Menu", menu},
        {"MenuBar",
         [](Scene& s) -> wb::Widget& {
             auto& bar = s.col.add<wb::MenuBar>();
             bar.addMenu("File").addAction("Open", [] {});
             return bar;
         }},
        {"Popup", [](Scene& s) -> wb::Widget& { return s.win.overlay().add<wb::Popup>(); }},
        {"Dialog", dialog},
        {"FileDialog",
         [](Scene& s) -> wb::Widget& {
             return s.win.overlay().add<wb::FileDialog>(std::make_shared<wb::MemoryFileSystem>(),
                                                        wb::FileDialogOptions{});
         }},
        {"ValueBar", valueFill},
        {"Counter", [](Scene& s) -> wb::Widget& { return s.col.add<wb::Counter>(std::int64_t{5}); }},
        {"Toast", toast},
        {"TextEdit",
         [](Scene& s) -> wb::Widget& {
             auto& te = textEdit(s);
             te.openFind();
             s.ctx.update(0);
             return te;
         }},
        {"ColorPicker", colorPicker},
        {"ColorButton", colorButton},
        {"PropertyGrid", propertyArrow},
        {"DockSpace", dockOverlay},
    };
    return factories;
}

}  // namespace

TEST_CASE("the catalogue lists every styled part of every widget") {
    std::vector<std::string> seen;
    for (const auto& [name, make] : everyWidget()) {
        INFO(name);
        Scene s;
        make(s);
        s.paint();
        auto check = [&](const wb::Widget& w) {
            seen.emplace_back(w.typeName());
            for (std::string_view part : wb::TestAccess::styleParts(w)) {
                INFO(w.typeName(), "::", part);
                CHECK(catalogued(catalogueType(w), part));
            }
        };
        eachWidget(s.win.root(), check);
        eachWidget(s.win.overlay(), check);
    }
    // The walk reached the internal widgets that have parts.
    for (std::string_view type : {"ColorArea", "ColorStrip", "TableHeader", "TableBody", "TableRow", "TreeRow",
                                  "PropertyRow", "PropertyCategory", "DockStack", "DockDropOverlay", "TextFindBar",
                                  "MenuItem", "ToolbarOverflow", "ListRow", "GridCell"}) {
        INFO(type);
        CHECK(std::ranges::find(seen, type) != seen.end());
    }
}

TEST_CASE("every catalogue entry names a styled part of its widget") {
    for (const Entry& e : catalogue()) {
        const std::string name = nameOf(e);
        SUBCASE(name.c_str()) {
            Scene s;
            const wb::Widget& w = e.make(s);
            CHECK(catalogueType(w) == e.type);
            if (!e.part.empty()) {
                const auto parts = wb::TestAccess::styleParts(w);
                CHECK(std::ranges::find(parts, e.part) != parts.end());
                CHECK(std::ranges::find(kTextParts, e.part) == kTextParts.end());
            }
        }
    }
}

TEST_CASE("appending track keeps the editor widgets' part indices") {
    using List = std::vector<std::string_view>;
    auto parts = [](const wb::Widget& w) {
        const auto p = wb::TestAccess::styleParts(w);
        return List(p.begin(), p.end());
    };
    Scene s;
    // "refresh" (ScrollArea's pull-to-refresh indicator) appended in batch 9.
    CHECK(parts(list(s)) == List{"thumb", "dropIndicator", "track", "refresh"});
    CHECK(parts(gridView(s, 4)) == List{"thumb", "marquee", "dropIndicator", "track", "refresh"});
    CHECK(parts(textEdit(s)) == List{"thumb", "selection", "placeholder", "current-line", "find-match", "find-current",
                                     "gutter", "line-number", "line-number-current", "fold-marker", "fold", "track",
                                     "refresh", "direction-mark"});
    CHECK(parts(treeRow(s)) == List{"branch"});
    CHECK(parts(tableHeader(s)) == List{"section", "sortArrow"});
}

TEST_CASE("every focus ring site draws the focus ring skin") {
    // A view (or bar) is the window's only focusable widget: Tab focuses it and shows focus.
    struct Site {
        const char* name;
        wb::Selector rule;
        // Makes the site and returns the rect its ring goes around once the widget has focus.
        wb::Rect (*make)(Scene&);
    };
    const Site sites[] = {
        {"a list row", {.type = "ListRow"},
         [](Scene& s) {
             auto& v = s.col.add<wb::ListView>();
             v.layout().preferred = wb::Size{200, 100};
             v.setModel(rowsModel(5)).setRowHeight(20);
             s.ctx.update(0);
             v.setCurrent(1);
             s.key(wb::Key::Tab);
             REQUIRE(v.hasFocus());
             REQUIRE(v.itemAt(1) != nullptr);
             return v.itemAt(1)->bounds();
         }},
        {"a grid cell", {.type = "GridCell"},
         [](Scene& s) {
             auto& g = gridView(s, 6);
             g.setCurrent(1);
             s.key(wb::Key::Tab);
             REQUIRE(g.hasFocus());
             REQUIRE(g.itemAt(1) != nullptr);
             return g.itemAt(1)->bounds();
         }},
        {"a tab", {.type = "TabBar", .part = "tab"},
         [](Scene& s) {
             auto& bar = static_cast<wb::TabBar&>(tabs(s));
             s.key(wb::Key::Tab);
             REQUIRE(bar.hasFocus());
             return bar.tabRect(0);
         }},
        {"a TableBody current row", {.type = "TableRow"},
         [](Scene& s) {
             wb::TableView& t = tableView(s);
             t.body().setCurrent(2);
             s.key(wb::Key::Tab);
             REQUIRE(t.body().hasFocus());
             REQUIRE(t.body().itemAt(2) != nullptr);
             return t.body().itemAt(2)->bounds();
         }},
    };
    std::uint32_t id = 600;
    for (const Site& site : sites) {
        ++id;
        SUBCASE(site.name) {
            Scene s;
            s.theme->rule(site.rule, {.focusRingSkin = nine(id), .focusRing = wb::FocusRing{kShape, 2, 1}});
            const wb::Rect around = site.make(s);
            REQUIRE(s.win.focusVisible());
            const wb::DrawList& dl = s.paint();
            const auto cmds = commandsWith(dl, tex(id));
            REQUIRE(cmds.size() == 1);
            // Over the rect outset by offset + width, in place of the stroke.
            CHECK(near(extentOf(dl, cmds[0]).pos, {around.x - 3, around.y - 3, around.w + 6, around.h + 6}));
            CHECK_FALSE(hasRgb(dl, kShape));
            // Without the skin the stroke draws.
            s.theme->rule(site.rule, {.clearFocusRingSkin = true});
            const wb::DrawList& plain = s.paint();
            CHECK(commandsWith(plain, tex(id)).empty());
            CHECK(hasRgb(plain, kShape));
        }
    }
}

TEST_CASE("a ColorButton draws its colour over the swatch skin, inset by the swatch's padding") {
    Scene s;
    auto& b = colorButton(s);
    s.theme->rule({.type = "ColorButton", .part = "swatch"}, {.padding = wb::Insets::all(3), .skin = nine(70)});
    const wb::DrawList& dl = s.paint();
    const auto cmds = commandsWith(dl, tex(70));
    REQUIRE(cmds.size() == 1);
    const wb::Rect sw = b.bounds().inset(b.style().padding);
    CHECK(near(extentOf(dl, cmds[0]).pos, sw));
    // The colour's opaque half (the left) lies inside the inset swatch, after the skin.
    const wb::Color red{255, 0, 0, 255};
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const wb::Vertex& v : dl.vertices)
        if (v.color == red.packABGR()) {
            x0 = std::min(x0, v.pos.x);
            y0 = std::min(y0, v.pos.y);
            x1 = std::max(x1, v.pos.x);
            y1 = std::max(y1, v.pos.y);
        }
    REQUIRE(x1 > x0);
    CHECK(x0 == doctest::Approx(sw.x + 3));
    CHECK(y0 == doctest::Approx(sw.y + 3));
    CHECK(y1 == doctest::Approx(sw.y + sw.h - 3));
}

TEST_CASE("a ColorPicker draws its colours over the preview skin, inset by the preview's padding") {
    Scene s;
    colorPicker(s);
    s.theme->rule({.type = "ColorPicker", .part = "preview"}, {.padding = wb::Insets::all(4), .skin = nine(71)});
    const wb::DrawList& dl = s.paint();
    const auto skin = commandsWith(dl, tex(71));
    REQUIRE(skin.size() == 1);
    const wb::Rect box = extentOf(dl, skin[0]).pos;
    // The current colour (premultiplied or not, its rgb at half alpha) lies inside the inset box.
    const wb::Color c = wb::ColorF{0.2f, 0.4f, 0.8f, 0.5f}.toColor();
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const wb::Vertex& v : dl.vertices)
        if (v.color == c.packABGR()) {
            x0 = std::min(x0, v.pos.x);
            y0 = std::min(y0, v.pos.y);
            x1 = std::max(x1, v.pos.x);
            y1 = std::max(y1, v.pos.y);
        }
    REQUIRE(x1 > x0);
    // (The skin's extent is snapped to whole pixels: within half a unit.)
    CHECK(x0 >= box.x + 4 - 0.5f);
    CHECK(x1 <= box.x + box.w - 4 + 0.5f);
    CHECK(std::abs(y0 - (box.y + 4)) <= 0.5f);
    CHECK(std::abs(y1 - (box.y + box.h - 4)) <= 0.5f);
}

TEST_CASE("a drop indicator on an item lays its skin over the item, the outline over it") {
    Scene s;
    auto& v = s.col.add<wb::ListView>();
    v.layout().preferred = wb::Size{200, 200};
    v.layout().crossAlign = wb::Align::Start;
    v.setModel(rowsModel(8)).setRowHeight(20).setDragEnabled(true).setDropEnabled(true);
    v.setDropOnItems(true);
    s.ctx.update(0);
    const wb::Rect r0 = v.itemRect(0), r3 = v.itemRect(3);
    s.ptr(wb::PointerAction::Down, {r0.x + 50, r0.y + 10});
    s.ptr(wb::PointerAction::Move, {r0.x + 50, r0.y + 16});
    s.ptr(wb::PointerAction::Move, {r3.x + 50, r3.y + 10});
    REQUIRE(v.dropIndicator());
    REQUIRE(v.dropIndicator()->kind == wb::DropPosition::Kind::OnItem);
    s.theme->rule({.type = "ListView", .part = "dropIndicator"}, {.border = kShape, .skin = nine(72)});
    const wb::DrawList& dl = s.paint();
    const auto cmds = commandsWith(dl, tex(72));
    REQUIRE(cmds.size() == 1);
    CHECK(near(extentOf(dl, cmds[0]).pos, r3));
    CHECK(hasRgb(dl, kShape));
    // Without a skin the background never fills the item: only the outline shows.
    s.theme->rule({.type = "ListView", .part = "dropIndicator"},
                  {.background = wb::Color{4, 5, 6, 255}, .clearSkin = true});
    const wb::DrawList& plain = s.paint();
    CHECK(commandsWith(plain, tex(72)).empty());
    CHECK_FALSE(hasRgb(plain, wb::Color{4, 5, 6, 255}));
}

namespace {

// The largest vertex alpha of the commands drawing texture `id` (-1: none draws it).
int textureAlpha(const wb::DrawList& dl, wb::TextureId id) {
    int a = -1;
    for (std::size_t cmd : commandsWith(dl, id)) {
        const wb::DrawCmd& c = dl.commands[cmd];
        for (std::uint32_t i = 0; i < c.indexCount; ++i)
            a = std::max(a, static_cast<int>(dl.vertices[dl.indices[c.indexOffset + i]].color >> 24));
    }
    return a;
}

// A part whose checked state alone has a mark image (texture 81), its shape in kShape, over a
// 0.2 s transition: checking fades the image in and unchecking fades it out, and the shape,
// which neither endpoint shows, never draws.
void checkMarkFades(Scene& s, std::string_view type, std::string_view partName,
                    const std::function<void(bool)>& setChecked) {
    s.theme->rule({.type = std::string(type), .part = std::string(partName)},
                  {.foreground = kShape, .transitionSeconds = 0.2f});
    s.theme->rule({.type = std::string(type), .states = wb::WidgetState::Checked, .part = std::string(partName)},
                  {.foreground = kShape, .mark = nine(81)});
    s.ctx.update(0);
    CHECK(textureAlpha(s.paint(), tex(81)) == -1);
    setChecked(true);
    s.ctx.update(0);
    s.ctx.update(0.1);
    const wb::DrawList& in = s.paint();
    CHECK_FALSE(hasRgb(in, kShape));
    CHECK(textureAlpha(in, tex(81)) == doctest::Approx(128).epsilon(0.02));
    s.ctx.update(0.2);
    const wb::DrawList& on = s.paint();
    CHECK_FALSE(hasRgb(on, kShape));
    CHECK(textureAlpha(on, tex(81)) == 255);
    setChecked(false);
    s.ctx.update(0);
    s.ctx.update(0.1);
    const wb::DrawList& out = s.paint();
    CHECK_FALSE(hasRgb(out, kShape));
    CHECK(textureAlpha(out, tex(81)) == doctest::Approx(128).epsilon(0.02));
    s.ctx.update(0.2);
    const wb::DrawList& off = s.paint();
    CHECK_FALSE(hasRgb(off, kShape));
    CHECK(textureAlpha(off, tex(81)) == -1);
}

}  // namespace

TEST_CASE("checking a Checkbox fades its checked-only mark image without the built-in tick") {
    Scene s;
    auto& box = s.col.add<wb::Checkbox>("Check");
    checkMarkFades(s, "Checkbox", "indicator", [&](bool on) { box.setChecked(on); });
}

TEST_CASE("checking a Radio fades its checked-only mark image without the built-in dot") {
    Scene s;
    auto& radio = s.col.add<wb::Radio>("Radio");
    checkMarkFades(s, "Radio", "indicator", [&](bool on) { radio.setChecked(on); });
}

TEST_CASE("checking a checkable MenuItem fades its checked-only mark image without the built-in tick") {
    Scene s;
    auto& anchor = s.col.add<wb::Button>("Anchor");
    anchor.layout().crossAlign = wb::Align::Start;
    auto& m = s.win.overlay().add<wb::Menu>();
    wb::Command& c = s.command("grid", "Grid");
    c.setCheckable(true);
    m.addCommand(c);
    s.ctx.update(0);
    m.showBelow(anchor);
    s.ctx.update(0);
    s.ctx.update(1);
    checkMarkFades(s, "MenuItem", "check", [&](bool on) { c.setChecked(on); });
}

TEST_CASE("a drop indicator's skin fading out on an item never fills the item") {
    Scene s;
    auto& v = s.col.add<wb::ListView>();
    v.layout().preferred = wb::Size{200, 200};
    v.layout().crossAlign = wb::Align::Start;
    v.setModel(rowsModel(8)).setRowHeight(20).setDragEnabled(true).setDropEnabled(true);
    v.setDropOnItems(true);
    auto& other = s.col.add<wb::Button>("Other");
    s.ctx.update(0);
    const wb::Rect r0 = v.itemRect(0), r3 = v.itemRect(3);
    s.ptr(wb::PointerAction::Down, {r0.x + 50, r0.y + 10});
    s.ptr(wb::PointerAction::Move, {r0.x + 50, r0.y + 16});
    s.ptr(wb::PointerAction::Move, {r3.x + 50, r3.y + 10});
    REQUIRE(v.dropIndicator());
    REQUIRE(v.dropIndicator()->kind == wb::DropPosition::Kind::OnItem);
    REQUIRE(v.hasFocus());
    // Focused: a skin. Otherwise none, over a fill the outline-only indicator never draws.
    const wb::Color fill{4, 5, 6, 255};
    s.theme->rule({.type = "ListView", .part = "dropIndicator"}, {.background = fill, .transitionSeconds = 0.2f});
    s.theme->rule({.type = "ListView", .states = wb::WidgetState::Focused, .part = "dropIndicator"}, {.skin = nine(72)});
    s.ctx.update(1);
    CHECK(textureAlpha(s.paint(), tex(72)) == 255);
    other.focus();
    REQUIRE_FALSE(v.hasFocus());
    s.ctx.update(0);
    s.ctx.update(0.1);
    REQUIRE(v.dropIndicator());
    const wb::DrawList& out = s.paint();
    CHECK(textureAlpha(out, tex(72)) == doctest::Approx(128).epsilon(0.02));
    CHECK_FALSE(hasRgb(out, fill));
    s.ctx.update(0.2);
    const wb::DrawList& off = s.paint();
    CHECK(textureAlpha(off, tex(72)) == -1);
    CHECK_FALSE(hasRgb(off, fill));
}

TEST_CASE("a checker skin fading out keeps the checkerboard's squares") {
    Scene s;
    auto& b = colorButton(s);
    b.layout().crossAlign = wb::Align::Start;
    const wb::Color back{7, 8, 9, 255}, squares{10, 11, 12, 255};
    s.theme->rule({.type = "ColorButton", .part = "checker"},
                  {.background = back, .foreground = squares, .transitionSeconds = 0.2f});
    s.theme->rule({.type = "ColorButton", .states = wb::WidgetState::Hovered, .part = "checker"}, {.skin = nine(73)});
    s.ctx.update(0);
    const wb::Rect r = b.bounds();
    s.ptr(wb::PointerAction::Move, r.center());
    s.ctx.update(1);
    REQUIRE(b.state().has(wb::WidgetState::Hovered));
    CHECK(textureAlpha(s.paint(), tex(73)) == 255);
    s.ptr(wb::PointerAction::Move, {r.x + r.w + 50, r.y + r.h + 50});
    REQUIRE(!b.state().has(wb::WidgetState::Hovered));
    s.ctx.update(0.1);
    // The old skin at full opacity, the squares over it at the mix.
    const wb::DrawList& out = s.paint();
    CHECK(textureAlpha(out, tex(73)) == 255);
    CHECK(hasRgb(out, back));
    CHECK(hasRgb(out, squares));
    s.ctx.update(0.2);
    const wb::DrawList& off = s.paint();
    CHECK(textureAlpha(off, tex(73)) == -1);
    CHECK(hasRgb(off, squares));
}
