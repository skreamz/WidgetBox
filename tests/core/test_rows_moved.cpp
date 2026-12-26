#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/widgets.hpp"

// ListModel::rowsMoved in the item views, and rows that hold focus or a capture through a
// reorder: a row widget in use stays with its data.

namespace {

using A = wb::PointerAction;
using wb::ItemKey;
using wb::ItemSelection;
using wb::ItemView;
using wb::PointerType;
using wb::SelectionMode;
using wb::SortOrder;
using wb::StringListModel;
using wb::TextField;
using wb::ViewItem;
using Keys = std::vector<ItemKey>;
using Texts = std::vector<std::string>;
using Currents = std::vector<std::optional<ItemKey>>;

Keys keysOf(const ItemSelection& s) {
    Keys out;
    for (const auto& r : s.ranges())
        for (ItemKey k = r.first; k <= r.last; ++k) out.push_back(k);
    return out;
}

ItemSelection keysSelection(const Keys& keys) {
    ItemSelection s;
    s.add(std::span<const ItemKey>(keys));
    return s;
}

wb::ItemDelegate fieldDelegate() {
    return {.create = [](ViewItem& item) -> wb::Widget& { return item.add<TextField>(); },
            .bind = [](ViewItem& item, wb::Widget& content) {
                static_cast<TextField&>(content).setText(item.text());
            }};
}

std::shared_ptr<StringListModel> letters() {
    return std::make_shared<StringListModel>(Texts{"A", "B", "C", "D", "E", "F", "G", "H"});
}

std::shared_ptr<StringListModel> numbered(std::size_t n) {
    Texts v;
    for (std::size_t i = 0; i < n; ++i) v.push_back("Row " + std::to_string(i));
    return std::make_shared<StringListModel>(std::move(v));
}

wb::TableColumn column(std::string title, float width) {
    wb::TableColumn c;
    c.title = std::move(title);
    c.width = width;
    return c;
}

// No two bound rows are on one index, and the bound rows come in row order before the parked
// ones (the order Tab walks them).
void checkRows(const ItemView& view, bool ordered) {
    std::set<std::size_t> seen;
    std::vector<std::size_t> order;
    for (const auto& c : view.children())
        if (const auto* it = dynamic_cast<const ViewItem*>(c.get())) {
            order.push_back(it->index());
            if (it->index() == wb::Widget::npos) continue;
            REQUIRE(it->index() < view.count());
            REQUIRE(it->key() == view.keyOfIndex(it->index()));
            REQUIRE(seen.insert(it->index()).second);
        }
    if (ordered) REQUIRE(std::is_sorted(order.begin(), order.end()));  // npos is the largest
}

struct Base {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    explicit Base(wb::Size size = {400, 300}) : win(ctx.createWindow({.size = size})) {
        ctx.setPlatform(&plat);
        ctx.setAppleModifiers(false);
    }
    ~Base() { ctx.setPlatform(nullptr); }
    void ptr(A act, wb::Vec2 p, int clicks = 0, wb::Modifiers m = {}, PointerType t = PointerType::Mouse) {
        wb::PointerEvent e{act, t, p, 0, 0};
        e.clicks = clicks;
        e.mods = m;
        ctx.queueEvent(win.id(), e);
        ctx.update(0);
    }
    void type(const std::string& s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{s});
        ctx.update(0);
    }
    TextField& fieldAt(ItemView& view, std::size_t row) {
        ViewItem* item = view.itemAt(row);
        REQUIRE(item);
        REQUIRE(item->content());
        return static_cast<TextField&>(*item->content());
    }
    // Focuses the row's field and types into it. Returns the half-typed text.
    std::string typeInto(TextField& f) {
        f.focus();
        ctx.update(0);
        type("zz");
        REQUIRE(f.hasFocus());
        REQUIRE(f.text().find("zz") != std::string::npos);
        return f.text();
    }
};

// A window filled by a view of 20-unit rows over a StringListModel.
template <class View>
struct ViewFixture : Base {
    View& view;
    std::shared_ptr<StringListModel> model;
    int selections = 0;
    Currents currents;

    explicit ViewFixture(std::shared_ptr<StringListModel> m, wb::Size size = {400, 300})
        : Base(size), view(win.root().template add<View>()), model(std::move(m)) {
        if constexpr (std::is_same_v<View, wb::TableView>) view.setColumns({column("Name", 200)});
        view.setModel(model);
        items().setSelectionMode(SelectionMode::Multi);
        items().setRowHeight(20);
        items().onSelectionChanged([this] { ++selections; }).onCurrentChanged([this](std::optional<ItemKey> k) {
            currents.push_back(k);
        });
        ctx.update(0);
    }
    ItemView& items() {
        if constexpr (std::is_same_v<View, wb::TableView>) return view.body();
        else return view;
    }
    wb::Vec2 at(std::size_t row) {
        const wb::Rect r = items().itemRect(row);
        return {r.x + 50, r.y + r.h * 0.5f};
    }
    Texts selected() {
        Texts v;
        for (ItemKey k : keysOf(items().selection())) v.push_back(model->at(static_cast<std::size_t>(k)));
        return v;
    }
    std::string currentText() {
        const auto k = items().current();
        return k ? model->at(static_cast<std::size_t>(*k)) : std::string("none");
    }
    void forget() {
        selections = 0;
        currents.clear();
    }
};

template <class View>
void selectionFollowsMoves() {
    ViewFixture<View> f(letters(), {400, 420});  // every row shown, a grid's too
    f.items().setSelection(keysSelection({1, 2, 5}));  // B, C, F
    REQUIRE(f.items().setCurrent(2));
    f.forget();

    f.model->move(1, 2, 5);  // A D E F G B C H
    CHECK(f.selected() == Texts{"F", "B", "C"});
    CHECK(f.currentText() == "C");
    CHECK(f.items().currentIndex() == std::size_t{6});
    CHECK(f.selections == 1);
    CHECK(f.currents == Currents{6});
    f.ctx.update(0);
    for (std::size_t i = 0; i < 8; ++i) {
        ViewItem* it = f.items().itemAt(i);
        REQUIRE(it);
        CHECK(it->text() == f.model->at(i));
        CHECK(it->isSelected() == (i == 3 || i == 5 || i == 6));
        CHECK(it->isCurrent() == (i == 6));
    }
    f.forget();

    f.model->move(5, 2, 0);  // up: B C A D E F G H
    CHECK(f.selected() == Texts{"B", "C", "F"});
    CHECK(f.currentText() == "C");
    CHECK(f.selections == 1);
    CHECK(f.currents == Currents{1});

    // A block that covers half of a selected range.
    f.items().setSelection(keysSelection({2, 3, 4, 5}));  // A D E F
    REQUIRE(f.items().setCurrent(3));                     // D
    f.forget();
    f.model->move(4, 3, 0);  // E F G B C A D H
    CHECK(f.selected() == Texts{"E", "F", "A", "D"});
    CHECK(f.currentText() == "D");
    CHECK(f.selections == 1);
    CHECK(f.currents == Currents{6});

    // The anchor moved with its row: a Shift press selects from it.
    f.ptr(A::Down, f.at(7), 1, {.shift = true});
    f.ptr(A::Up, f.at(7));
    CHECK(f.selected() == Texts{"D", "H"});
    f.ctx.update(0);
    checkRows(f.items(), false);
}

// A model of ids. Its text is a rank with ties, so a sorted table reorders the rows.
struct IdModel : wb::ListModel {
    std::vector<int> ids;
    int next = 0;
    static int rank(int id) { return id * 37 % 50; }
    static std::string name(int id) { return std::to_string(rank(id)); }

    std::size_t rowCount() const override { return ids.size(); }
    std::string text(std::size_t row, std::size_t) const override { return row < ids.size() ? name(ids[row]) : ""; }
    void insert(std::size_t at, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) ids.insert(ids.begin() + static_cast<std::ptrdiff_t>(at + i), next++);
        rowsInserted.emit(at, n);
    }
    void erase(std::size_t at, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) ids.erase(ids.begin() + static_cast<std::ptrdiff_t>(at));
        rowsRemoved.emit(at, n);
    }
    // One row at a time, so it shares no arithmetic with the views' key mapping.
    void moveRows(std::size_t first, std::size_t n, std::size_t to) {
        std::vector<int> block;
        for (std::size_t i = 0; i < n; ++i) {
            block.push_back(ids[first]);
            ids.erase(ids.begin() + static_cast<std::ptrdiff_t>(first));
        }
        while (!block.empty()) {
            ids.insert(ids.begin() + static_cast<std::ptrdiff_t>(to), block.back());
            block.pop_back();
        }
        rowsMoved.emit(first, n, to);
    }
    std::size_t rowOf(int id) const {
        return static_cast<std::size_t>(std::find(ids.begin(), ids.end(), id) - ids.begin());
    }
};

// Runs 2,000 random changes against `model`'s ids: what is selected, current and focused is
// remembered by id, never by row. `sorted`: the view shows the rows by rank (stable).
void randomChanges(Base& f, ItemView& view, IdModel& model, bool sorted) {
    auto shown = [&] {
        std::vector<int> v = model.ids;
        if (sorted) std::stable_sort(v.begin(), v.end(), [](int a, int b) { return IdModel::rank(a) < IdModel::rank(b); });
        return v;
    };
    auto place = [](const std::vector<int>& v, int id) {
        return static_cast<std::size_t>(std::find(v.begin(), v.end(), id) - v.begin());
    };
    view.setSelectionMode(SelectionMode::Multi);
    view.setDelegate(fieldDelegate());
    int selections = 0, currents = 0;
    view.onSelectionChanged([&] { ++selections; }).onCurrentChanged([&](std::optional<ItemKey>) { ++currents; });
    f.ctx.update(0);

    std::mt19937_64 rng(20261225);
    std::set<int> selected;
    std::optional<int> current, focused;
    TextField* field = nullptr;
    std::string typed;
    auto rowsSelected = [&] {
        std::set<std::size_t> rows;
        for (int id : selected) rows.insert(model.rowOf(id));
        return rows;
    };
    for (int step = 0; step < 2000; ++step) {
        CAPTURE(step);
        const std::size_t size = model.ids.size();
        const std::size_t row = rng() % size;
        std::uint64_t op = rng() % 9;
        if (size < 10) op = 0;
        if (size > 50 && op < 2) op = 2;
        if (op < 2) {
            model.insert(rng() % (size + 1), 1 + rng() % 3);
        } else if (op == 2) {
            const std::size_t n = std::min<std::size_t>(1 + rng() % 3, size - row);
            const std::vector<int> before = shown();
            const std::vector<int> gone(model.ids.begin() + static_cast<std::ptrdiff_t>(row),
                                        model.ids.begin() + static_cast<std::ptrdiff_t>(row + n));
            model.erase(row, n);
            for (int id : gone) {
                selected.erase(id);
                if (focused == id) focused.reset();
            }
            if (current && std::find(gone.begin(), gone.end(), *current) != gone.end()) {
                // To the row now where it was, else the last one.
                const std::vector<int> after = shown();
                current = after[std::min(place(before, *current), after.size() - 1)];
            }
        } else if (op < 7) {
            const std::size_t n = 1 + rng() % std::min<std::size_t>(8, size - row);
            const std::size_t to = rng() % (size - n + 1);
            const std::set<std::size_t> rowsBefore = rowsSelected();
            const std::size_t currentBefore = current ? model.rowOf(*current) : 0;
            selections = currents = 0;
            model.moveRows(row, n, to);
            REQUIRE(selections == (rowsSelected() != rowsBefore ? 1 : 0));
            REQUIRE(currents == (current && model.rowOf(*current) != currentBefore ? 1 : 0));
        } else if (op == 7) {
            // A run of rows, so moves cut ranges.
            ItemSelection s = view.selection();
            const std::size_t last = std::min<std::size_t>(row + rng() % 6, size - 1);
            const bool add = rng() % 2 == 0;
            for (std::size_t i = row; i <= last; ++i) {
                if (add) selected.insert(model.ids[i]);
                else selected.erase(model.ids[i]);
            }
            if (add) s.add(row, last);
            else s.remove(row, last);
            view.setSelection(s);
        } else {
            REQUIRE(view.setCurrent(row));
            current = model.ids[row];
        }

        std::set<int> got;
        for (ItemKey k : keysOf(view.selection())) got.insert(model.ids.at(static_cast<std::size_t>(k)));
        REQUIRE(got == selected);
        REQUIRE(view.current().has_value() == current.has_value());
        if (current) {
            REQUIRE(model.ids.at(static_cast<std::size_t>(*view.current())) == *current);
            REQUIRE(*view.currentIndex() == place(shown(), *current));
        }
        checkRows(view, false);
        if (field && focused) {
            const auto* item = static_cast<const ViewItem*>(field->parent());
            REQUIRE(item->key() == model.rowOf(*focused));
            REQUIRE(item->index() == place(shown(), *focused));
        }
        if (field && !focused) {  // its row was removed: the view takes the focus
            f.ctx.update(0);
            REQUIRE(f.win.focusedWidget() == &view);
            field = nullptr;
        }
        if (step % 4 != 0) continue;
        f.ctx.update(0);
        checkRows(view, true);
        if (field) {
            REQUIRE(field->hasFocus());
            REQUIRE(field->text() == typed);
        }
        const std::vector<int> now = shown();
        std::vector<ViewItem*> visible;
        for (std::size_t i = 0; i < now.size(); ++i) {
            ViewItem* it = view.itemAt(i);
            if (!it) continue;
            visible.push_back(it);
            REQUIRE(it->text() == IdModel::name(now[i]));
        }
        REQUIRE_FALSE(visible.empty());
        if (step % 40 == 0) {
            ViewItem* it = visible[rng() % visible.size()];
            field = static_cast<TextField*>(it->content());
            typed = f.typeInto(*field);
            focused = model.ids.at(static_cast<std::size_t>(it->key()));
        }
    }
}

}  // namespace

TEST_CASE("moving rows keeps the selection on the data") {
    SUBCASE("in a list") { selectionFollowsMoves<wb::ListView>(); }
    SUBCASE("in a table") { selectionFollowsMoves<wb::TableView>(); }
    SUBCASE("in a grid") { selectionFollowsMoves<wb::GridView>(); }
}

TEST_CASE("moving rows of a sorted table keeps the order shown and the selection on the data") {
    ViewFixture<wb::TableView> f(letters());
    f.view.setSort(0, SortOrder::Descending);
    f.items().setSelection(keysSelection({1, 2, 5}));  // B, C, F
    REQUIRE(f.items().setCurrent(2));
    f.forget();
    f.model->move(1, 2, 5);  // A D E F G B C H
    CHECK(f.selected() == Texts{"F", "B", "C"});
    CHECK(f.currentText() == "C");
    CHECK(f.items().currentIndex() == std::size_t{5});  // H G F E D C: the view order is the same
    CHECK(f.selections == 1);
    CHECK(f.currents == Currents{6});
    f.ctx.update(0);
    for (std::size_t i = 0; i < 8; ++i) {
        REQUIRE(f.items().itemAt(i));
        CHECK(f.items().itemAt(i)->text() == std::string(1, static_cast<char>('H' - static_cast<int>(i))));
        CHECK(f.items().itemAt(i)->isSelected() == (i == 2 || i == 5 || i == 6));
    }
}

TEST_CASE("a move that touches no remembered row emits nothing") {
    ViewFixture<wb::ListView> f(letters());
    f.items().setSelection(keysSelection({0, 1, 7}));
    REQUIRE(f.items().setCurrent(7));
    f.forget();
    f.model->move(3, 2, 4);
    CHECK(f.selections == 0);
    CHECK(f.currents.empty());
    CHECK(f.selected() == Texts{"A", "B", "H"});
    // Inside a selected range the keys stay the same.
    f.model->move(0, 1, 1);
    CHECK(f.selections == 0);
    CHECK(f.currents.empty());
    CHECK(f.selected() == Texts{"B", "A", "H"});
    f.ctx.update(0);
    CHECK(f.view.itemAt(0)->text() == "B");
    CHECK(f.view.itemAt(3)->text() == "F");
}

TEST_CASE("a rowsMoved outside the rows is clamped") {
    auto model = std::make_shared<StringListModel>(Texts{"A", "B", "C", "D"});
    ViewFixture<wb::ListView> f(model);
    f.items().setSelection(keysSelection({3}));
    f.forget();
    model->rowsMoved.emit(9, 2, 0);   // no such rows
    model->rowsMoved.emit(1, 0, 3);   // no rows
    model->rowsMoved.emit(2, 1, 2);   // no move
    CHECK(f.selections == 0);
    model->rowsMoved.emit(3, 50, 0);  // the one row that exists
    CHECK(keysOf(f.items().selection()) == Keys{0});
    model->rowsMoved.emit(0, 1, 50);  // to the end
    CHECK(keysOf(f.items().selection()) == Keys{3});
    f.ctx.update(0);
}

TEST_CASE("random moves, inserts and removes match a plain model") {
    Base f({300, 200});
    auto model = std::make_shared<IdModel>();
    model->insert(0, 30);
    SUBCASE("in a list") {
        auto& list = f.win.root().add<wb::ListView>();
        list.setRowHeight(20).setModel(model);
        randomChanges(f, list, *model, false);
    }
    SUBCASE("in a sorted table") {
        auto& table = f.win.root().add<wb::TableView>();
        table.setColumns({column("Name", 200)}).setModel(model);
        table.body().setRowHeight(20);
        table.setSort(0, SortOrder::Ascending);
        randomChanges(f, table.body(), *model, true);
    }
    SUBCASE("in a grid") {
        auto& grid = f.win.root().add<wb::GridView>();
        grid.setCellSize({60, 40}).setModel(model);
        randomChanges(f, grid, *model, false);
    }
}

TEST_CASE("a focused row field stays with its row") {
    SUBCASE("through list moves") {
        ViewFixture<wb::ListView> f(letters());
        f.view.setDelegate(fieldDelegate());
        f.ctx.update(0);
        TextField& field = f.fieldAt(f.view, 1);  // B
        const auto* item = static_cast<const ViewItem*>(field.parent());
        const std::string typed = f.typeInto(field);
        auto check = [&](std::size_t row) {
            CHECK(item->key() == row);
            CHECK(item->index() == row);
            f.ctx.update(0);
            CHECK(f.view.itemAt(row) == item);
            CHECK(field.hasFocus());
            CHECK(field.text() == typed);
            CHECK(item->bounds() == f.view.itemRect(row));
            checkRows(f.view, true);
            for (std::size_t i = 0; i < 8; ++i)
                if (i != row) CHECK(f.fieldAt(f.view, i).text() == f.model->at(i));
        };
        f.model->move(1, 1, 6);  // the row itself
        check(6);
        f.model->move(0, 3, 5);  // others past it
        check(3);
        f.model->move(2, 3, 0);  // in the middle of a block
        check(1);
        f.model->move(1, 1, 4);  // twice before a layout
        f.model->move(4, 1, 0);
        check(0);
    }
    SUBCASE("through a table's sorts and changes") {
        ViewFixture<wb::TableView> f(letters());
        wb::TableColumn c = column("Name", 200);
        c.delegate = {.create = [](ViewItem& item) -> wb::Widget& { return item.add<TextField>(); },
                      .bind = [&f](ViewItem& item, wb::Widget& w) {
                          static_cast<TextField&>(w).setText(f.model->at(static_cast<std::size_t>(item.key())));
                      }};
        f.view.setColumns({c});
        f.ctx.update(0);
        auto& body = f.view.body();
        ViewItem* item = body.itemAt(1);  // B
        REQUIRE(item);
        REQUIRE(item->cells().size() == 1);
        TextField& field = static_cast<TextField&>(*item->cells()[0].widget);
        const std::string typed = f.typeInto(field);
        auto check = [&](std::size_t row, std::size_t index) {
            CHECK(f.model->at(row) == "B");
            CHECK(item->key() == row);
            CHECK(item->index() == index);
            f.ctx.update(0);
            CHECK(body.itemAt(index) == item);
            CHECK(field.hasFocus());
            CHECK(field.text() == typed);
            checkRows(body, true);
            for (std::size_t i = 0; i < body.count(); ++i) {
                const ViewItem* it = body.itemAt(i);
                REQUIRE(it);
                if (it == item) continue;
                CHECK(static_cast<TextField*>(it->cells()[0].widget)->text() ==
                      f.model->at(static_cast<std::size_t>(it->key())));
            }
        };
        f.view.setSort(0, SortOrder::Descending);
        check(1, 6);
        f.model->insert(0, "Z");  // sorted first
        check(2, 7);
        f.model->remove(1);  // A, the last row shown
        check(1, 7);
        f.model->set(0, "AA");  // Z, now the last
        check(1, 6);
        f.model->move(1, 1, 5);
        check(5, 6);
        f.view.setSort(0, SortOrder::Unsorted);
        check(5, 5);
        // Its row removed while sorted: parked as any removed row's, the body keeps the keyboard.
        f.view.setSort(0, SortOrder::Ascending);
        check(5, 1);
        f.model->remove(5);
        f.ctx.update(0);
        CHECK_FALSE(field.hasFocus());
        CHECK(f.win.focusedWidget() == &body);
        checkRows(body, true);
    }
    SUBCASE("through tree moves") {
        Base f;
        auto store = std::make_shared<wb::TreeStore>();
        const ItemKey p = store->add(wb::kRootItem, "P");
        const ItemKey q = store->add(wb::kRootItem, "Q");
        const ItemKey shut = store->add(wb::kRootItem, "Shut");
        store->add(shut, "s0");
        const ItemKey a = store->add(p, "a");
        const ItemKey b = store->add(p, "b");
        const ItemKey c = store->add(p, "c");
        const ItemKey q0 = store->add(q, "q0");
        const ItemKey deep = store->add(q0, "deep");
        auto& tree = f.win.root().add<wb::TreeView>();
        tree.setModel(store);
        tree.setRowHeight(20);
        tree.setDelegate(fieldDelegate());
        tree.expand(p);
        tree.expand(q, true);
        f.ctx.update(0);  // P a b c Q q0 deep Shut
        TextField& field = f.fieldAt(tree, 2);
        const auto* item = static_cast<const ViewItem*>(field.parent());
        REQUIRE(item->key() == b);
        const std::string typed = f.typeInto(field);
        auto check = [&](std::size_t row, std::size_t depth) {
            CHECK(item->key() == b);
            CHECK(item->index() == row);
            CHECK(tree.keyOfIndex(row) == b);
            CHECK(item->depth() == depth);
            f.ctx.update(0);
            CHECK(tree.itemAt(row) == item);
            CHECK(field.hasFocus());
            CHECK(field.text() == typed);
            checkRows(tree, true);
            for (std::size_t i = 0; i < tree.count(); ++i)
                if (i != row) CHECK(f.fieldAt(tree, i).text() == store->text(*tree.keyOfIndex(i), 0));
        };
        store->move(b, p, 0);  // within its parent: P b a c Q q0 deep Shut
        check(1, 1);
        store->move(b, q0, 1);  // to another shown parent, deeper: P a c Q q0 deep b Shut
        check(6, 2);
        const float x = field.bounds().x;
        store->move(b, wb::kRootItem, 0);  // b P a c Q q0 deep Shut
        check(0, 0);
        CHECK(field.bounds().x < x);  // the indent follows at once
        store->move(c, q, 0);  // another item, past it
        check(0, 0);
        store->move(b, p, 0);
        store->move(p, wb::kRootItem, 1);  // its parent: Q c q0 deep P b a Shut
        check(5, 1);
        store->move(deep, shut, 0);  // out of sight, above it
        check(4, 1);
        store->move(deep, wb::kRootItem, 0);  // and back in sight
        check(5, 1);
        // Under a collapsed parent its row goes: parked, the tree keeps the keyboard.
        store->move(b, shut, 0);
        f.ctx.update(0);
        CHECK(f.win.focusedWidget() == &tree);
        CHECK_FALSE(tree.isExpanded(shut));
        checkRows(tree, true);
        for (std::size_t i = 0; i < tree.count(); ++i)
            CHECK(f.fieldAt(tree, i).text() == store->text(*tree.keyOfIndex(i), 0));
        CHECK(store->contains(a));
    }
}

TEST_CASE("a focused row scrolled out of view stays with its row through a move") {
    ViewFixture<wb::ListView> f(numbered(100));
    f.view.setDelegate(fieldDelegate());
    f.ctx.update(0);
    TextField& field = f.fieldAt(f.view, 2);
    const auto* item = static_cast<const ViewItem*>(field.parent());
    const std::string typed = f.typeInto(field);
    f.model->move(2, 1, 80);  // far below the window
    f.ctx.update(0);
    CHECK(item->index() == 80);
    CHECK(field.hasFocus());
    CHECK(field.text() == typed);
    CHECK(f.fieldAt(f.view, 2).text() == "Row 3");
    checkRows(f.view, true);
    f.view.setScrollOffset({0, 80 * 20});
    f.ctx.update(0);
    CHECK(f.view.itemAt(80) == item);
    CHECK(item->bounds() == f.view.itemRect(80));
    checkRows(f.view, true);
    // The next focus elsewhere lets it go: it binds its row again.
    f.view.focus();
    f.ctx.update(0);
    CHECK(f.fieldAt(f.view, 80).text() == "Row 2");
}

TEST_CASE("two pinned rows that swap places keep their data and the Tab order") {
    ViewFixture<wb::ListView> f(std::make_shared<StringListModel>(Texts{"A", "B"}));
    f.view.setDelegate(fieldDelegate());
    f.ctx.update(0);
    TextField& a = f.fieldAt(f.view, 0);
    TextField& b = f.fieldAt(f.view, 1);
    f.ptr(A::Down, f.at(1), 1);  // B's field holds the pointer
    a.focus();                   // and A's the focus
    f.ctx.update(0);
    f.model->move(0, 1, 1);
    CHECK(static_cast<const ViewItem*>(a.parent())->index() == 1);
    CHECK(static_cast<const ViewItem*>(b.parent())->index() == 0);
    f.ctx.update(0);
    CHECK(a.hasFocus());
    CHECK(a.text() == "A");
    CHECK(b.text() == "B");
    CHECK(a.parent()->bounds() == f.view.itemRect(1));
    checkRows(f.view, true);
    f.ptr(A::Up, f.at(0));
    checkRows(f.view, true);
}

TEST_CASE("a reset leaves a focused row of a sorted table where it is") {
    ViewFixture<wb::TableView> f(letters());
    auto& body = f.view.body();
    body.setDelegate(fieldDelegate());
    f.view.setSort(0, SortOrder::Descending);
    f.ctx.update(0);
    TextField& field = f.fieldAt(body, 1);  // G
    field.focus();
    f.ctx.update(0);
    f.model->setRows({"a", "b", "c", "d", "e"});  // the rows may be others: nothing to follow
    f.ctx.update(0);
    CHECK(field.hasFocus());
    CHECK(static_cast<const ViewItem*>(field.parent())->index() == 1);
    checkRows(body, true);
}

TEST_CASE("a FitContent column with fitRows refits when rows move") {
    Base f;
    auto& table = f.win.root().add<wb::TableView>();
    auto model = std::make_shared<StringListModel>(Texts{"a", "a much longer text than the title"});
    wb::TableColumn c = column("Name", 50);
    c.sizing = wb::ColumnSizing::FitContent;
    c.fitRows = 1;
    table.setStretchLastColumn(false).setColumns({c}).setModel(model);
    f.ctx.update(0);
    const float narrow = table.displayedColumnWidth(0);
    model->move(1, 1, 0);
    f.ctx.update(0);
    CHECK(table.displayedColumnWidth(0) > narrow + 50);
    model->move(0, 1, 1);
    f.ctx.update(0);
    CHECK(std::abs(table.displayedColumnWidth(0) - narrow) < 0.01f);
}

TEST_CASE("a press follows its row through a move") {
    ViewFixture<wb::ListView> f(letters());
    SUBCASE("a press in a selection applies to its row at the release") {
        f.items().setSelection(keysSelection({1, 2, 3}));
        f.ptr(A::Down, f.at(2), 1);  // C
        f.model->move(2, 1, 6);
        f.ptr(A::Up, f.at(2));
        CHECK(f.selected() == Texts{"C"});
        CHECK(f.currentText() == "C");
    }
    SUBCASE("a press that becomes a drag carries its row") {
        f.items().setSelectionMode(SelectionMode::NoSelection);
        f.items().setDragEnabled(true);
        Keys dragged;
        f.items().onDragStarting([&](const Keys& keys, wb::DragData&, wb::DragOptions&) { dragged = keys; });
        const wb::Vec2 p = f.at(2);
        f.ptr(A::Down, p, 1);
        f.model->move(2, 1, 6);
        f.ptr(A::Move, p + wb::Vec2{0, 6});
        CHECK(dragged == Keys{6});
        f.ptr(A::Up, p + wb::Vec2{0, 6});
    }
    SUBCASE("a double click counts on the row, not the place") {
        Keys activated;
        f.items().onActivated([&](ItemKey k) { activated.push_back(k); });
        f.ptr(A::Down, f.at(2), 1);
        f.ptr(A::Up, f.at(2));
        f.model->move(2, 1, 3);
        f.ctx.update(0);
        f.ptr(A::Down, f.at(3), 2);
        f.ptr(A::Up, f.at(3));
        CHECK(activated == Keys{3});
    }
    SUBCASE("a touch tap ends on its row") {
        f.ptr(A::Down, f.at(2), 1, {}, PointerType::Touch);
        f.model->move(2, 1, 6);
        f.ctx.update(0);
        f.ptr(A::Up, f.at(6), 0, {}, PointerType::Touch);
        CHECK(f.selected() == Texts{"C"});
    }
}

TEST_CASE("a pressed row of a sorted table keeps its key until the drag starts") {
    ViewFixture<wb::TableView> f(letters());
    f.items().setSelectionMode(SelectionMode::NoSelection);  // the drag carries the pressed row
    f.items().setDragEnabled(true);
    f.view.setSort(0, SortOrder::Ascending);
    f.ctx.update(0);
    std::vector<Texts> dragged;
    f.items().onDragStarting([&](const Keys& keys, wb::DragData&, wb::DragOptions&) {
        Texts& t = dragged.emplace_back();
        for (ItemKey k : keys) t.push_back(f.model->at(static_cast<std::size_t>(k)));
    });
    const wb::Vec2 p = f.at(2);  // C
    f.ptr(A::Down, p, 1);
    SUBCASE("an insert before it") {
        f.model->insert(0, "Z");
        f.ptr(A::Move, p + wb::Vec2{0, 6});
        CHECK(dragged == std::vector<Texts>{{"C"}});
        CHECK(f.ctx.dragActive());
    }
    SUBCASE("a removal before it") {
        f.model->remove(0);
        f.ptr(A::Move, p + wb::Vec2{0, 6});
        CHECK(dragged == std::vector<Texts>{{"C"}});
        CHECK(f.ctx.dragActive());
    }
    SUBCASE("its own removal: no drag starts") {
        f.model->remove(2);
        f.ptr(A::Move, p + wb::Vec2{0, 6});
        CHECK(dragged.empty());
        CHECK_FALSE(f.ctx.dragActive());
    }
    f.ptr(A::Up, p + wb::Vec2{0, 6});
}

TEST_CASE("a handler that changes the model during a move leaves the books on the right data") {
    auto run = [](auto& f, bool onCurrent, int change) {
        CAPTURE(onCurrent);
        CAPTURE(change);
        auto& items = f.items();
        items.setDelegate(fieldDelegate());
        items.setSelection(keysSelection({1, 2, 5}));  // B, C, F
        REQUIRE(items.setCurrent(2));                  // C
        f.ctx.update(0);
        std::size_t row = 0;
        while (items.keyOfIndex(row) != ItemKey{2}) ++row;
        TextField& field = f.fieldAt(items, row);
        const std::string typed = f.typeInto(field);
        int runs = 0;
        auto handler = [&] {
            if (runs++ > 0) return;  // its own change comes back here
            if (change == 0) f.model->insert(0, "new");
            else if (change == 1) f.model->remove(3, 2);  // F and G
            else f.model->move(4, 3, 0);                  // G, B and C
        };
        if (onCurrent) items.onCurrentChanged([&](std::optional<ItemKey>) { handler(); });
        else items.onSelectionChanged([&] { handler(); });
        f.model->move(1, 2, 5);  // A D E F G B C H
        CHECK(runs == 2);
        Texts want{"B", "C", "F"};
        if (change == 1) want.pop_back();
        Texts got = f.selected();
        std::sort(got.begin(), got.end());
        CHECK(got == want);
        CHECK(f.currentText() == "C");
        CHECK(items.count() == f.model->rowCount());
        f.ctx.update(0);
        checkRows(items, true);
        const auto* item = static_cast<const ViewItem*>(field.parent());
        CHECK(f.model->at(static_cast<std::size_t>(item->key())) == "C");
        CHECK(item->isCurrent());
        CHECK(field.hasFocus());
        CHECK(field.text() == typed);
        for (std::size_t i = 0; i < items.count(); ++i) {
            REQUIRE(items.itemAt(i));
            if (items.itemAt(i) == item) continue;
            CHECK(items.itemAt(i)->text() == f.model->at(static_cast<std::size_t>(*items.keyOfIndex(i))));
        }
    };
    for (const bool onCurrent : {false, true})
        for (int change = 0; change < 3; ++change) {
            {
                ViewFixture<wb::ListView> f(letters(), {400, 420});
                run(f, onCurrent, change);
            }
            {
                ViewFixture<wb::GridView> f(letters(), {400, 420});
                run(f, onCurrent, change);
            }
            {
                ViewFixture<wb::TableView> f(letters(), {400, 420});
                f.view.setSort(0, SortOrder::Descending);
                run(f, onCurrent, change);
            }
        }
}

TEST_CASE("a focused row moved while its parent is being read keeps the focus where both places show") {
    Base f;
    auto store = std::make_shared<wb::TreeStore>();
    const ItemKey p = store->add(wb::kRootItem, "P");
    const ItemKey q = store->add(wb::kRootItem, "Q");
    const ItemKey shut = store->add(wb::kRootItem, "Shut");
    const ItemKey x = store->add(shut, "x");
    store->add(x, "x0");
    store->add(p, "a");
    const ItemKey b = store->add(p, "b");
    store->add(q, "q0");
    auto& tree = f.win.root().add<wb::TreeView>();
    tree.setModel(store);
    tree.setRowHeight(20);
    tree.setDelegate(fieldDelegate());
    tree.expand(p);
    tree.expand(q);
    tree.expand(x);  // not shown yet: remembered
    f.ctx.update(0);  // P a b Q q0 Shut
    TextField& field = f.fieldAt(tree, 2);
    REQUIRE(static_cast<const ViewItem*>(field.parent())->key() == b);
    f.typeInto(field);
    ItemKey under = p;
    SUBCASE("within the parent") {}
    SUBCASE("to another shown parent") { under = q; }
    bool moved = false;
    tree.expanding.connect([&](ItemKey k) {
        if (k == x && !std::exchange(moved, true)) store->move(b, under, 0);
    });
    store->move(x, p, 0);  // x shows, expanded: P's new child is read, and the handler moves b
    REQUIRE(moved);
    f.ctx.update(0);
    // Q's rows are shown: b's row goes there with its field. P's are being read: b leaves the
    // rows until that is done, and the tree takes the focus.
    CHECK(field.hasFocus() == (under == q));
    CHECK((f.win.focusedWidget() == &tree) == (under == p));
    if (under == q) CHECK(static_cast<const ViewItem*>(field.parent())->key() == b);
    checkRows(tree, true);
    Texts shown;
    for (std::size_t i = 0; i < tree.count(); ++i) {
        shown.push_back(store->text(*tree.keyOfIndex(i), 0));
        const bool typed = under == q && *tree.keyOfIndex(i) == b;
        CHECK(f.fieldAt(tree, i).text() == (typed ? field.text() : shown.back()));
    }
    if (under == p) CHECK(shown == Texts{"P", "b", "x", "x0", "a", "Q", "q0", "Shut"});
    else CHECK(shown == Texts{"P", "x", "x0", "a", "Q", "b", "q0", "Shut"});
}

TEST_CASE("a move during a row drag keeps the dragged keys") {
    auto run = [](auto& f) {
        auto& items = f.items();
        items.setDragEnabled(true);
        items.setDropEnabled(true);
        items.setDropFilter([](const wb::DragEvent&, const wb::DropPosition&) { return wb::DropAction::Move; });
        Texts dropped;
        items.onDropped([&](const wb::DragEvent& e, const wb::DropPosition&, wb::DropAction) {
            const auto* d = e.data.template value<wb::DraggedItems>(wb::kItemsFormat);
            REQUIRE(d);
            for (ItemKey k : d->keys) dropped.push_back(f.model->at(static_cast<std::size_t>(k)));
        });
        items.setSelection(keysSelection({1, 2, 5}));
        std::size_t row = 0;
        while (items.keyOfIndex(row) != ItemKey{2}) ++row;
        const wb::Vec2 p = f.at(row);
        f.ptr(A::Down, p, 1);
        f.ptr(A::Move, p + wb::Vec2{0, 6});
        REQUIRE(f.ctx.dragActive());
        f.model->move(2, 3, 0);
        f.model->move(1, 1, 7);
        f.ctx.update(0);
        REQUIRE(f.ctx.dragActive());
        f.ptr(A::Move, f.at(4));
        f.ptr(A::Up, f.at(4));
        std::sort(dropped.begin(), dropped.end());
        CHECK(dropped == Texts{"B", "C", "F"});
    };
    SUBCASE("in a list") {
        ViewFixture<wb::ListView> f(letters());
        run(f);
    }
    SUBCASE("in a sorted table") {
        ViewFixture<wb::TableView> f(letters());
        f.view.setSort(0, SortOrder::Descending);
        f.ctx.update(0);
        run(f);
    }
}

TEST_CASE("a move during a marquee keeps its base selection") {
    ViewFixture<wb::GridView> f(numbered(30));  // three 96-unit columns, empty space right of 312
    f.view.setSelection(keysSelection({0, 9}));
    f.ptr(A::Down, {350, 20}, 1, {.ctrl = true, .primary = true});
    REQUIRE(f.view.marquee());
    f.ptr(A::Move, {250, 30}, 0, {.ctrl = true, .primary = true});  // cell 2 too
    REQUIRE(keysOf(f.view.selection()) == Keys{0, 2, 9});
    f.model->move(9, 1, 20);  // Row 9
    f.model->move(0, 1, 10);  // Row 0
    SUBCASE("a shrunk marquee goes back to the base") {
        f.ptr(A::Move, {350, 30}, 0, {.ctrl = true, .primary = true});
        CHECK(f.selected() == Texts{"Row 0", "Row 9"});
    }
    SUBCASE("Escape goes back to the selection before the press") {
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Escape, true, false, {}});
        f.ctx.update(0);
        CHECK_FALSE(f.view.marquee());
        CHECK(f.selected() == Texts{"Row 0", "Row 9"});
    }
}

TEST_CASE("a pending scrollToIndex follows its row") {
    ViewFixture<wb::ListView> f(numbered(100));  // 300 units: 15 rows
    f.view.scrollToIndex(50);
    f.model->move(50, 1, 20);
    f.ctx.update(0);
    CHECK(std::abs(f.view.scrollOffset().y - (21 * 20 - 300)) < 0.01f);
    REQUIRE(f.view.itemAt(20));
    CHECK(f.view.itemAt(20)->text() == "Row 50");
}

TEST_CASE("a selection handler may destroy the view during a move") {
    auto run = [](auto& f, bool onCurrent) {
        f.items().setDelegate(fieldDelegate());
        f.ctx.update(0);
        f.fieldAt(f.items(), 1).focus();
        f.ctx.update(0);
        f.items().setSelection(keysSelection({1}));
        REQUIRE(f.items().setCurrent(1));
        f.forget();
        wb::Widget& view = f.view;
        if (onCurrent) f.items().onCurrentChanged([&view](std::optional<ItemKey>) { view.remove(); });
        else f.items().onSelectionChanged([&view] { view.remove(); });
        f.model->move(1, 1, 5);
        CHECK(f.selections == 1);
        f.ctx.update(0);
        CHECK(f.win.root().children().empty());
        f.model->move(5, 1, 1);  // nothing listens any more
        f.ctx.update(0);
    };
    for (const bool onCurrent : {false, true}) {
        CAPTURE(onCurrent);
        {
            ViewFixture<wb::ListView> f(letters());
            run(f, onCurrent);
        }
        {
            ViewFixture<wb::GridView> f(letters());
            run(f, onCurrent);
        }
        {
            ViewFixture<wb::TableView> f(letters());
            f.view.setSort(0, SortOrder::Descending);
            run(f, onCurrent);
        }
    }
}
