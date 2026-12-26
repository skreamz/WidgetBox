// Views that hear a model's changes out of order (a change made inside another's signal by a
// handler that runs before the view's), or miss one: their rows, selection, current row and open
// edit must still be the model's.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/tree_view.hpp"

namespace {

using wb::ItemKey;
using wb::Key;

// Rows with an identity. A row's text is its id and how often it changed ("7.0").
struct IdModel : wb::ListModel {
    struct Row {
        int id = 0, version = 0;
        bool operator==(const Row&) const = default;
    };
    std::vector<Row> rows;
    std::vector<int> committed;  // the ids commitEdit wrote to
    int next = 0;

    explicit IdModel(std::size_t n) { fill(n); }
    void fill(std::size_t n) {
        rows.clear();
        for (std::size_t i = 0; i < n; ++i) rows.push_back({next++, 0});
    }
    // The height the views with row heights give the row.
    static float heightOf(const Row& r) { return static_cast<float>(14 + (r.id * 5 + r.version * 11) % 23); }
    static std::string show(const Row& r) { return std::to_string(r.id) + "." + std::to_string(r.version); }

    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t) const override {
        REQUIRE(row < rows.size());
        return show(rows[row]);
    }
    bool canEdit(std::size_t, std::size_t) const override { return true; }
    std::optional<std::string> commitEdit(std::size_t row, std::size_t, std::string) override {
        REQUIRE(row < rows.size());
        committed.push_back(rows[row].id);
        return std::nullopt;
    }
};

// One change of the model.
struct Op {
    enum Kind { Insert, Remove, Move, Reset, Change } kind = Insert;
    std::size_t first = 0, n = 1, to = 0;
};

// What a view must show: the changes applied to it in the order the model made them.
struct Reference {
    std::vector<int> rows;
    std::vector<int> selected;
    std::optional<int> current;
    std::optional<int> edited;
    bool sorted = false;      // a sorted table: which row follows a removed current one is its own affair
    bool anyCurrent = false;  // that row was removed

    void forgetAll() {
        selected.clear();
        current.reset();
        anyCurrent = false;
        edited.reset();
    }
    void apply(const Op& op, const std::vector<int>& after) {
        if (op.kind == Op::Reset) forgetAll();
        if (op.kind == Op::Remove) {
            const auto a = rows.begin() + static_cast<std::ptrdiff_t>(op.first);
            const std::vector<int> gone(a, a + static_cast<std::ptrdiff_t>(op.n));
            const auto isGone = [&](int id) { return std::find(gone.begin(), gone.end(), id) != gone.end(); };
            std::erase_if(selected, isGone);
            if (edited && isGone(*edited)) edited.reset();
            if (current && isGone(*current)) {
                // The row that took its index, else the last one.
                const auto at = static_cast<std::size_t>(std::find(rows.begin(), rows.end(), *current) - rows.begin());
                anyCurrent = sorted;
                if (after.empty() || sorted) current.reset();
                else current = after[std::min(at, after.size() - 1)];
            }
        }
        rows = after;
    }
};

// Views on one model, with a handler of the app connected before all but the first of them.
struct OrderFixture {
    struct Seen {
        wb::ItemView* view;
        bool early;   // connected before the app's handler
        Reference ref;
        std::vector<std::pair<ItemKey, bool>> ended;
    };
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 1000}});
    wb::Column& column = win.root().add<wb::Column>();
    std::shared_ptr<IdModel> model;
    std::vector<std::unique_ptr<Seen>> views;
    std::vector<wb::ScopedConnection> connections;
    std::function<void()> handler;  // the app's, for any signal of the model
    bool heights;  // every view but the grid has row heights
    int wrongAsks = 0;  // the height function was asked for a row the model does not have

    explicit OrderFixture(std::size_t n, bool rowHeights = false)
        : model(std::make_shared<IdModel>(n)), heights(rowHeights) {
        add(column.add<wb::ListView>(), true);
        const auto run = [this] {
            if (handler) handler();
        };
        connections.emplace_back(model->rowsInserted.connect([run](std::size_t, std::size_t) { run(); }));
        connections.emplace_back(model->rowsRemoved.connect([run](std::size_t, std::size_t) { run(); }));
        connections.emplace_back(model->rowsMoved.connect([run](std::size_t, std::size_t, std::size_t) { run(); }));
        connections.emplace_back(model->rowsChanged.connect([run](std::size_t, std::size_t) { run(); }));
        connections.emplace_back(model->reset.connect(run));
        add(column.add<wb::ListView>(), false);
        wb::GridView& grid = column.add<wb::GridView>();
        grid.setCellSize({60, 40});
        add(grid, false);
        addTable(false);
        addTable(true);
        settle();
    }
    template <class View>
    void giveHeights(View& v) {
        if (!heights) return;
        v.setRowHeights([this](ItemKey k) {
            if (k < model->rows.size()) return IdModel::heightOf(model->rows[static_cast<std::size_t>(k)]);
            ++wrongAsks;
            return 1.f;
        });
    }
    template <class View>
    void add(View& v, bool early) {
        if constexpr (!std::is_same_v<View, wb::GridView>) giveHeights(v);
        v.layout().preferred = wb::Size{390, 180};
        v.setModel(model);
        watch(v, early);
    }
    void addTable(bool sorted) {
        wb::TableView& t = column.add<wb::TableView>();
        t.layout().preferred = wb::Size{390, 180};
        t.setColumns({{.title = "Row"}});
        t.setModel(model);
        giveHeights(t);
        if (sorted) t.setSort(0, wb::SortOrder::Descending);
        watch(t.body(), false).ref.sorted = sorted;
    }
    Seen& watch(wb::ItemView& v, bool early) {
        v.setRowHeight(18);
        v.setSelectionMode(wb::SelectionMode::Multi).setEditable(true);
        views.push_back(std::make_unique<Seen>(Seen{&v, early, {}, {}}));
        Seen* s = views.back().get();
        s->ref.rows = ids();
        v.editEnded.connect([s](ItemKey k, std::size_t, bool ok) { s->ended.emplace_back(k, ok); });
        return *s;
    }
    void settle() {
        ctx.update(0);
        ctx.update(0);
    }
    std::vector<int> ids() const {
        std::vector<int> v;
        for (const IdModel::Row& r : model->rows) v.push_back(r.id);
        return v;
    }
    int idAt(std::size_t row) const { return model->rows[row].id; }
    // Selects two rows, makes one current, and with `edit` opens an editor on view `edit`.
    void begin(std::size_t a, std::size_t b, std::size_t current, std::optional<std::size_t> edit,
               std::size_t edited) {
        for (std::size_t i = 0; i < views.size(); ++i) {
            Seen& s = *views[i];
            s.view->cancelEditor();
            s.ended.clear();
            s.ref = {ids(), {idAt(a)}, idAt(current), std::nullopt, s.ref.sorted, false};
            if (a != b) s.ref.selected.push_back(idAt(b));
            wb::ItemSelection sel;
            sel.add(a, a);
            sel.add(b, b);
            s.view->setSelection(sel);
            s.view->setCurrent(current);
        }
        if (edit) {
            Seen& s = *views[*edit];
            REQUIRE(s.view->beginEdit(edited));
            ctx.queueEvent(win.id(), wb::TextInputEvent{"typed"});
            s.ref.edited = s.ref.current = idAt(edited);
        }
        settle();
    }
    // Makes one change of the model and tells the references, before the signal.
    void run(const Op& op) {
        std::vector<IdModel::Row>& r = model->rows;
        if (op.kind != Op::Reset) REQUIRE(op.first + (op.kind == Op::Insert ? 0 : op.n) <= r.size());
        if (op.kind == Op::Move) REQUIRE(op.to + op.n <= r.size());
        const auto at = [&](std::size_t i) { return r.begin() + static_cast<std::ptrdiff_t>(i); };
        switch (op.kind) {
        case Op::Insert: {
            std::vector<IdModel::Row> fresh;
            for (std::size_t i = 0; i < op.n; ++i) fresh.push_back({model->next++, 0});
            r.insert(at(op.first), fresh.begin(), fresh.end());
            break;
        }
        case Op::Remove: r.erase(at(op.first), at(op.first + op.n)); break;
        case Op::Move: {
            const std::vector<IdModel::Row> block(at(op.first), at(op.first + op.n));
            r.erase(at(op.first), at(op.first + op.n));
            r.insert(at(op.to), block.begin(), block.end());
            break;
        }
        case Op::Reset: model->fill(op.n); break;
        case Op::Change:
            for (std::size_t i = 0; i < op.n; ++i) ++r[op.first + i].version;
            break;
        }
        const std::vector<int> after = ids();
        for (const auto& s : views) s->ref.apply(op, after);
        switch (op.kind) {
        case Op::Insert: model->rowsInserted.emit(op.first, op.n); break;
        case Op::Remove: model->rowsRemoved.emit(op.first, op.n); break;
        case Op::Move: model->rowsMoved.emit(op.first, op.n, op.to); break;
        case Op::Reset: model->reset.emit(); break;
        case Op::Change: model->rowsChanged.emit(op.first, op.n); break;
        }
    }
    // Compares every row's height and offset with the model's.
    void checkHeights(const wb::ItemView& v, const std::vector<ItemKey>& order) {
        CHECK(wrongAsks == 0);
        double y = 0;
        for (std::size_t k = 0; k < order.size(); ++k) {
            const float h = IdModel::heightOf(model->rows[static_cast<std::size_t>(order[k])]);
            CHECK(std::abs(v.itemRect(k).h - h) < 0.01f);
            CHECK(std::abs(static_cast<double>(v.itemRect(k).y - v.itemRect(0).y) - y) < 0.01);
            y += static_cast<double>(h);
        }
    }
    // Compares every view with its reference, then commits an open edit.
    void check() {
        for (std::size_t i = 0; i < views.size(); ++i) {
            CAPTURE(i);
            Seen& s = *views[i];
            CHECK(s.view->count() == model->rowCount());
        }
        settle();
        for (std::size_t i = 0; i < views.size(); ++i) {
            CAPTURE(i);
            Seen& s = *views[i];
            REQUIRE(s.view->count() == model->rowCount());
            std::vector<int> selected;
            for (std::size_t k = 0; k < model->rowCount(); ++k)
                if (s.view->isSelected(k)) selected.push_back(idAt(k));
            std::vector<int> expected = s.ref.selected;
            std::sort(expected.begin(), expected.end());
            std::sort(selected.begin(), selected.end());
            CHECK(selected == expected);
            const std::optional<ItemKey> cur = s.view->current();
            REQUIRE((!cur || *cur < model->rowCount()));
            if (!s.ref.anyCurrent) CHECK((cur ? std::optional<int>(idAt(*cur)) : std::nullopt) == s.ref.current);
            std::vector<ItemKey> order;
            for (std::size_t k = 0; k < model->rowCount(); ++k) order.push_back(k);
            if (s.ref.sorted)
                std::stable_sort(order.begin(), order.end(), [&](ItemKey x, ItemKey y) {
                    return wb::naturalLess(IdModel::show(model->rows[y]), IdModel::show(model->rows[x]));
                });
            for (std::size_t k = 0; k < order.size(); ++k) {
                CHECK(s.view->keyOfIndex(k) == order[k]);
                const wb::ViewItem* item = s.view->itemAt(k);
                if (item) CHECK(item->text() == IdModel::show(model->rows[order[k]]));
            }
            if (heights && !dynamic_cast<const wb::GridView*>(s.view)) checkHeights(*s.view, order);
            CHECK(s.view->editing() == s.ref.edited.has_value());
            if (!s.view->editing()) continue;
            model->committed.clear();
            CHECK(s.view->commitEditor());
            CHECK(model->committed == std::vector<int>{*s.ref.edited});
            CHECK(s.ended.size() == 1);
        }
    }
};

const std::vector<Op> kOuter{{Op::Insert, 1, 2}, {Op::Remove, 1, 2}, {Op::Move, 0, 2, 4}, {Op::Reset, 0, 8},
                             {Op::Reset, 0, 5},  {Op::Change, 3, 1}};
const std::vector<Op> kInner{{Op::Insert, 2, 1}, {Op::Insert, 0, 3}, {Op::Remove, 0, 1}, {Op::Remove, 2, 2},
                             {Op::Move, 3, 1, 0}, {Op::Move, 0, 2, 2}, {Op::Reset, 0, 8}, {Op::Reset, 0, 4},
                             {Op::Change, 2, 1}};

}  // namespace

TEST_CASE("a change made inside another one's signal reaches every view in the model's order") {
    for (std::size_t o = 0; o < kOuter.size(); ++o)
        for (std::size_t i = 0; i < kInner.size(); ++i)
            for (std::size_t view = 0; view < 5; ++view)
                for (const std::size_t edited : {std::size_t{0}, std::size_t{3}, std::size_t{7}}) {
                    CAPTURE(o);
                    CAPTURE(i);
                    CAPTURE(view);
                    CAPTURE(edited);
                    OrderFixture f(8);
                    f.begin(2, 5, 4, view, edited);
                    int depth = 0;
                    f.handler = [&] {
                        if (depth++ == 0) f.run(kInner[i]);
                    };
                    f.run(kOuter[o]);
                    f.handler = nullptr;
                    f.check();
                }
}

TEST_CASE("rows keep their heights when a change is made inside another one's signal, or missed") {
    for (std::size_t o = 0; o < kOuter.size(); ++o)
        for (std::size_t i = 0; i < kInner.size(); ++i)
            for (const bool missed : {false, true}) {
                CAPTURE(o);
                CAPTURE(i);
                CAPTURE(missed);
                OrderFixture f(8, true);
                f.begin(2, 5, 4, std::nullopt, 0);
                int depth = 0;
                f.handler = [&] {
                    if (missed) throw std::runtime_error("app");
                    if (depth++ == 0) f.run(kInner[i]);
                };
                if (missed) {
                    CHECK_THROWS_AS(f.run(kOuter[o]), std::runtime_error);
                    f.handler = nullptr;
                    if (kOuter[o].kind != Op::Change)
                        for (const auto& s : f.views)
                            if (!s->early) s->ref.forgetAll();
                    f.run(kInner[i]);
                } else {
                    f.run(kOuter[o]);
                    f.handler = nullptr;
                }
                f.check();
            }
}

TEST_CASE("changes nested twice, and two in a row inside one signal, keep the model's order") {
    for (std::size_t o = 0; o < kOuter.size(); ++o)
        for (std::size_t i = 0; i < kInner.size(); ++i)
            for (const int shape : {0, 1, 2, 3, 4, 5}) {  // o{i, insert}, o{i{move}}, o{i{move}, insert}
                CAPTURE(o);
                CAPTURE(i);
                CAPTURE(shape);
                OrderFixture f(9);
                f.begin(2, 6, 5, shape < 3 ? 1 : 4, 6);  // a list's row, a sorted table's
                int depth = 0;
                f.handler = [&] {
                    const int d = depth++;
                    if (d == 0) {
                        f.run(kInner[i]);
                        if (shape % 3 != 1) f.run({Op::Insert, 1, 1});
                    } else if (shape % 3 != 0 && d == 1) {
                        f.run({Op::Move, 0, 1, f.model->rowCount() - 1});
                    }
                };
                f.run(kOuter[o]);
                f.handler = nullptr;
                f.check();
            }
}

TEST_CASE("an edit after a nested reset is on the row it shows") {
    // Heard as a reset, then a removal of rows the reset had already left out.
    OrderFixture f(6);
    f.handler = [&, once = false]() mutable {
        if (!std::exchange(once, true)) f.run({Op::Reset, 0, 8});
    };
    f.run({Op::Remove, 0, 2});
    f.handler = nullptr;
    f.settle();
    for (const auto& s : f.views) CHECK(s->view->count() == 8);
    f.begin(1, 1, 5, 1, 5);
    f.run({Op::Move, 5, 1, 6});
    f.check();
}

TEST_CASE("a view that missed a change resets from the model") {
    for (std::size_t missed = 0; missed < kOuter.size(); ++missed)
        for (std::size_t next = 0; next < kInner.size() + 1; ++next)
            for (std::size_t view = 0; view < 5; ++view) {
                CAPTURE(missed);
                CAPTURE(next);
                CAPTURE(view);
                OrderFixture f(9);
                f.begin(2, 5, 4, view, 3);
                f.handler = [] { throw std::runtime_error("app"); };
                CHECK_THROWS_AS(f.run(kOuter[missed]), std::runtime_error);
                f.handler = nullptr;
                // A missed rowsChanged says nothing about where the rows are.
                if (kOuter[missed].kind != Op::Change)
                    for (const auto& s : f.views)
                        if (!s->early) s->ref.forgetAll();
                if (next < kInner.size()) f.run(kInner[next]);  // with no layout in between
                else f.ctx.update(0);  // which nothing but the missed signal gives a layout to do
                f.check();
            }
}

TEST_CASE("a view that missed a change edits again as soon as it has heard the next") {
    OrderFixture f(6);
    f.handler = [] { throw std::runtime_error("app"); };
    CHECK_THROWS_AS(f.run({Op::Insert, 0, 1}), std::runtime_error);
    f.handler = nullptr;
    wb::ItemView& v = *f.views[1]->view;
    CHECK_FALSE(v.beginEdit(0));
    f.run({Op::Insert, 0, 1});
    CHECK(v.beginEdit(2));
    int began = 0;
    v.currentChanged.connect([&](std::optional<ItemKey>) { began += v.beginEdit(1) ? 1 : 0; });
    v.cancelEditor();
    v.setCurrent(3);
    CHECK(began == 1);
}

TEST_CASE("a model that signals a wrong count is read again") {
    OrderFixture f(6);
    f.begin(1, 1, 2, 1, 4);
    f.model->rows.push_back({f.model->next++, 0});
    f.model->rows.push_back({f.model->next++, 0});
    f.model->rowsInserted.emit(6, 1);  // two were added
    CHECK_FALSE(f.views[1]->view->beginEdit(0));
    for (const auto& s : f.views) {
        s->ref.forgetAll();
        s->ref.rows = f.ids();
    }
    f.settle();
    f.check();
}

TEST_CASE("a model that makes several changes before it signals them keeps the views' state") {
    OrderFixture f(8);
    f.begin(3, 5, 5, 1, 5);
    auto& rows = f.model->rows;
    rows.erase(rows.begin() + 6);
    rows.erase(rows.begin() + 1);
    const int current = rows[4].id;
    f.model->rowsRemoved.emit(6, 1);
    f.model->rowsRemoved.emit(1, 1);
    for (const auto& s : f.views) {
        CHECK(s->view->count() == 6);
        CHECK(s->view->isSelected(2));
        CHECK(s->view->isSelected(4));
        REQUIRE(s->view->current());
        CHECK(f.idAt(*s->view->current()) == current);
    }
    CHECK(f.views[1]->view->editing());
}

TEST_CASE("signals of a view follow once it has caught up, one for all nested changes") {
    OrderFixture f(8);
    f.begin(2, 5, 4, std::nullopt, 0);
    int selections = 0, currents = 0;
    wb::ItemView& v = *f.views[1]->view;
    v.selectionChanged.connect([&] {
        ++selections;
        CHECK(v.count() == f.model->rowCount());
    });
    v.currentChanged.connect([&](std::optional<ItemKey> k) {
        ++currents;
        CHECK(v.count() == f.model->rowCount());
        CHECK(v.beginEdit(*k));
        v.cancelEditor();
    });
    f.handler = [&, once = false]() mutable {
        if (!std::exchange(once, true)) f.run({Op::Insert, 0, 2});
    };
    f.run({Op::Remove, 0, 1});
    CHECK(selections == 1);
    CHECK(currents == 1);
}

namespace {

// Rounds of random changes, some made inside the signals of others (up to three deep), some
// with a handler that throws or updates.
void fuzzOrder(std::uint32_t seed, int rounds, bool heights) {
    CAPTURE(seed);
    CAPTURE(heights);
    std::uint32_t state = seed;
    const auto rnd = [&](std::size_t n) {
        state = state * 1664525u + 1013904223u;
        return n == 0 ? std::size_t{0} : static_cast<std::size_t>(state >> 8) % n;
    };
    OrderFixture f(8, heights);
    const auto randomOp = [&]() -> Op {
        const std::size_t n = f.model->rowCount();
        const std::size_t kind = rnd(12);
        if (kind == 0) return {Op::Reset, 0, 4 + rnd(8)};
        if (kind < 5 || n < 4) return {Op::Insert, rnd(n + 1), 1 + rnd(3)};
        const std::size_t first = rnd(n), count = 1 + rnd(std::min<std::size_t>(3, n - first));
        if (kind < 8) return {Op::Remove, first, count};
        if (kind < 11) return {Op::Move, first, count, rnd(n - count + 1)};
        return {Op::Change, first, count};
    };
    for (int round = 0; round < rounds; ++round) {
        CAPTURE(round);
        const std::size_t n = f.model->rowCount();
        if (n == 0) {
            f.run({Op::Insert, 0, 5});
            f.settle();
            continue;
        }
        const bool edit = rnd(4) > 0;
        f.begin(rnd(n), rnd(n), rnd(n), edit ? std::optional<std::size_t>(rnd(5)) : std::nullopt, rnd(n));
        const std::size_t steps = 1 + rnd(3);
        for (std::size_t s = 0; s < steps; ++s) {
            int depth = 0;
            int budget = static_cast<int>(rnd(4));
            const bool throws = rnd(8) == 0;
            // Whether a structural change was missed, or kept for a missed rowsChanged.
            bool structural = false, inside = false;
            std::vector<Op::Kind> active;
            std::function<void(const Op&)> nested = [&](const Op& op) {
                active.push_back(op.kind);
                f.run(op);
                active.pop_back();
                inside = inside || (!active.empty() && op.kind != Op::Change);
            };
            f.handler = [&] {
                if (rnd(4) == 0) f.ctx.update(0);  // while views are behind
                if (depth >= 3) return;
                ++depth;
                while (budget > 0) {
                    --budget;
                    nested(randomOp());
                    if (rnd(2) == 0) break;
                }
                --depth;
                if (throws && budget == 0 && rnd(2) == 0) {
                    structural = inside;
                    for (const Op::Kind k : active) structural = structural || k != Op::Change;
                    throw std::runtime_error("app");
                }
            };
            try {
                nested(randomOp());
            } catch (const std::runtime_error&) {
                if (structural)
                    for (const auto& v : f.views)
                        if (!v->early) v->ref.forgetAll();
            }
            f.handler = nullptr;
            if (structural && s + 1 < steps) f.settle();
        }
        if (rnd(2) == 0) f.settle();
        f.settle();
        f.check();
    }
}

}  // namespace

TEST_CASE("random nested, missed and ordinary changes leave the views as the model") {
    // WB_ORDER_SEEDS=n runs n seeds instead of the fixed one.
    const char* seeds = std::getenv("WB_ORDER_SEEDS");
    const int n = seeds ? std::atoi(seeds) : 1;
    for (int i = 0; i < n; ++i)
        for (const bool heights : {false, true}) fuzzOrder(20261225u + static_cast<std::uint32_t>(i), 120, heights);
}

namespace {

std::vector<std::string> shown(const wb::TreeView& v, const wb::TreeStore& s) {
    std::vector<std::string> rows;
    for (std::size_t i = 0; i < v.count(); ++i)
        if (const wb::ViewItem* it = v.itemAt(i)) rows.push_back(s.text(it->key(), 0));
    return rows;
}

}  // namespace

TEST_CASE("a tree shows the model's rows after nested and missed changes") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 400}});
    auto store = std::make_shared<wb::TreeStore>();
    const ItemKey a = store->add(wb::kRootItem, "a"), a1 = store->add(a, "a1"), a2 = store->add(a, "a2"),
                  b = store->add(wb::kRootItem, "b");
    std::function<void()> handler;
    const wb::ScopedConnection c1 =
        store->childrenInserted.connect([&](ItemKey, std::size_t, std::size_t) { if (handler) handler(); });
    const wb::ScopedConnection c2 =
        store->childrenRemoved.connect([&](ItemKey, std::size_t, std::size_t) { if (handler) handler(); });
    const wb::ScopedConnection c3 = store->childMoved.connect(
        [&](ItemKey, std::size_t, ItemKey, std::size_t) { if (handler) handler(); });
    wb::TreeView& v = win.root().add<wb::TreeView>();
    v.layout().stretch = 1;
    v.setRowHeight(20).setEditable(true).setModel(store);
    v.expand(a);
    v.setCurrent(b);
    v.setSelection([&] {
        wb::ItemSelection s;
        s.add(a2, a2);
        return s;
    }());
    ctx.update(0);
    REQUIRE(v.beginEdit(b));
    const auto inside = [&](std::function<void()> fn) {
        handler = [&handler, once = std::move(fn)] {
            const auto run = once;
            handler = nullptr;
            run();
        };
    };
    std::vector<std::string> expect;
    SUBCASE("two inserts at one place") {
        inside([&] { store->add(a, "in", std::nullopt, 0); });
        store->add(a, "out", std::nullopt, 0);
        expect = {"a", "in", "out", "a1", "a2", "b"};
    }
    SUBCASE("a removal inside an insert") {
        inside([&] { store->remove(a1); });
        store->add(a, "out", std::nullopt, 0);
        expect = {"a", "out", "a2", "b"};
    }
    SUBCASE("a move inside a removal") {
        inside([&] { CHECK(store->move(a2, wb::kRootItem, 0)); });
        store->remove(a1);
        expect = {"a2", "a", "b"};
    }
    SUBCASE("an insert that throws, then another change") {
        handler = [] { throw std::runtime_error("app"); };
        CHECK_THROWS_AS(store->add(a, "out", std::nullopt, 0), std::runtime_error);
        handler = nullptr;
        store->add(a, "next", std::nullopt, 1);
        expect = {"a", "out", "next", "a1", "a2", "b"};
    }
    CHECK(v.count() == expect.size());
    ctx.update(0);
    ctx.update(0);
    CHECK(shown(v, *store) == expect);
    CHECK(v.current() == b);
    CHECK(v.isSelected(a2));
    CHECK(v.editing());
}

TEST_CASE("a tree read by an expanding handler that nests changes shows every row once") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 400}});
    auto store = std::make_shared<wb::TreeStore>();
    const ItemKey a = store->add(wb::kRootItem, "a");
    store->add(a, "a1");
    bool once = false;
    const wb::ScopedConnection c = store->childrenInserted.connect([&](ItemKey p, std::size_t, std::size_t) {
        if (p == a && !std::exchange(once, true)) store->add(a, "in", std::nullopt, 0);
    });
    wb::TreeView& v = win.root().add<wb::TreeView>();
    v.layout().stretch = 1;
    v.setRowHeight(20).setModel(store);
    bool loaded = false;
    v.expanding.connect([&](ItemKey) {
        if (!std::exchange(loaded, true)) store->add(a, "out", std::nullopt, 0);
    });
    v.expand(a);
    ctx.update(0);
    ctx.update(0);
    CHECK(v.isExpanded(a));
    CHECK(shown(v, *store) == std::vector<std::string>{"a", "in", "out", "a1"});
}

TEST_CASE("a view's own handler may change the model or remove the view while it catches up") {
    for (const bool remove : {false, true})
        for (const Op::Kind outer : {Op::Remove, Op::Reset}) {
            CAPTURE(remove);
            CAPTURE(outer);
            OrderFixture f(8);
            f.begin(2, 5, 4, 1, 6);
            wb::ItemView& v = *f.views[1]->view;
            const std::shared_ptr<bool> gone = std::make_shared<bool>(false);
            v.destroyed.connect([gone] { *gone = true; });
            bool acted = false;
            v.selectionChanged.connect([&] {
                if (std::exchange(acted, true)) return;
                CHECK(v.count() == f.model->rowCount());
                if (remove) v.remove(wb::Transition::Immediate);
                else f.run({Op::Insert, 0, 2});
            });
            f.handler = [&, once = false]() mutable {
                if (!std::exchange(once, true)) f.run({Op::Move, 0, 2, 3});
            };
            f.run({outer, 0, outer == Op::Reset ? std::size_t{6} : std::size_t{3}});
            f.handler = nullptr;
            CHECK(acted);
            f.settle();
            CHECK(*gone == remove);
            if (remove) f.views.erase(f.views.begin() + 1);
            f.check();
        }
}

// ---- Updates while a view is behind its model ----

namespace {

// Never inlined, so gcc -O3 does not devirtualize speculatively (see test_font_factor_signal.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

// Rows with ids. Counts reads past the end, and all reads of rows.
struct StrictRows : wb::ListModel {
    std::vector<int> rows;
    int next = 0;
    mutable int bad = 0, reads = 0;
    explicit StrictRows(int n) {
        for (int i = 0; i < n; ++i) rows.push_back(next++);
    }
    void look(std::size_t row) const {
        ++reads;
        if (row >= rows.size()) ++bad;
    }
    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t) const override {
        look(row);
        return row < rows.size() ? "r" + std::to_string(rows[row]) : "OUT";
    }
    std::optional<wb::Icon> icon(std::size_t row, std::size_t) const override {
        look(row);
        return std::nullopt;
    }
    bool canEdit(std::size_t row, std::size_t) const override {
        look(row);
        return true;
    }
};

// A tree that counts reads of items it does not have.
struct StrictTree : wb::TreeStore {
    mutable int bad = 0, reads = 0;
    void look(ItemKey k) const {
        ++reads;
        if (k != wb::kRootItem && !contains(k)) ++bad;
    }
    std::size_t childCount(ItemKey k) const override { return look(k), TreeStore::childCount(k); }
    ItemKey child(ItemKey k, std::size_t i) const override {
        look(k);
        if (i >= TreeStore::childCount(k)) ++bad;
        return TreeStore::child(k, i);
    }
    std::string text(ItemKey k, std::size_t c) const override { return look(k), TreeStore::text(k, c); }
    void textInto(ItemKey k, std::size_t c, std::string& out) const override {
        look(k);
        TreeStore::textInto(k, c, out);
    }
    std::optional<wb::Icon> icon(ItemKey k, std::size_t c) const override { return look(k), TreeStore::icon(k, c); }
    bool hasChildren(ItemKey k) const override { return look(k), TreeStore::hasChildren(k); }
};

template <class View>
struct Counted : View {
    int hooks = 0;  // afterLayout calls
    using View::describeAccessibilityPart;
    WB_TEST_NOINLINE void afterLayout() override {
        ++hooks;
        View::afterLayout();
    }
};

// The accessible parts of a table's body, which no test can derive from.
struct BodyParts : wb::TableBody {
    static void describe(const wb::TableBody& b, int part, wb::AccessInfo& out) {
        (b.*(&BodyParts::describeAccessibilityPart))(part, out);
    }
    static int limit(const wb::TableBody& b) { return (b.*(&BodyParts::accessibilityPartLimit))(); }
};
template <class View>
void describeParts(const View& v) {
    if constexpr (std::is_same_v<View, wb::TableBody>) {
        for (int i = 0; i < BodyParts::limit(v); ++i) {
            wb::AccessInfo info;
            BodyParts::describe(v, i, info);
        }
    } else {
        for (std::size_t i = 0; i < v.count(); ++i) {
            wb::AccessInfo info;
            v.describeAccessibilityPart(static_cast<int>(i), info);
        }
    }
}
template <class View>
int hooksOf(const View& v) {
    if constexpr (std::is_same_v<View, wb::TableBody>) return 0;  // not counted
    else return v.hooks;
}

// Everything a user or an assistive technology can do to a view, from inside a model's signal.
template <class View, class Model>
void useWhileBehind(wb::Context& ctx, wb::Window& win, View& v, const Model& m) {
    const auto send = [&](wb::Event e) {
        ctx.queueEvent(win.id(), std::move(e));
        ctx.update(0);
    };
    int activations = 0;
    const wb::ScopedConnection c = v.activated.connect([&](ItemKey) { ++activations; });
    v.setScrollOffset({0, 1e6f});
    ctx.update(0);
    ctx.update(0);
    const int reads = m.reads;
    v.setScrollOffset({0, 0});
    ctx.update(0);
    v.setScrollOffset({0, 1e6f});
    ctx.update(0);
    v.focus();
    for (const Key k : {Key::R, Key::End, Key::Up, Key::PageUp, Key::Right, Key::Space, Key::F2}) {
        send(wb::KeyEvent{k, true});
        send(wb::KeyEvent{k, false});
    }
    const wb::Vec2 at = v.bounds().center();
    using wb::PointerAction;
    using wb::PointerType;
    send(wb::PointerEvent{PointerAction::Down, PointerType::Mouse, at, 0, 0});
    send(wb::PointerEvent{PointerAction::Move, PointerType::Mouse, {at.x + 40, at.y + 30}, 0, 0});
    CHECK_FALSE(ctx.dragActive());
    send(wb::PointerEvent{PointerAction::Up, PointerType::Mouse, {at.x + 40, at.y + 30}, 0, 0});
    describeParts(v);
    v.beginEdit(0);
    CHECK_FALSE(v.editing());
    CHECK(m.reads == reads);  // neither rows nor their neighbours
    if constexpr (!std::is_base_of_v<wb::TreeView, View>) {
        send(wb::KeyEvent{Key::Enter, true});
        send(wb::KeyEvent{Key::Enter, false});
        CHECK(activations == 0);  // the key would be another row's
    }
    // Updates that have nothing to do do nothing while the emission lasts.
    ctx.update(0);
    ctx.update(0);
    const int hooks = hooksOf(v);
    for (int i = 0; i < 5; ++i) ctx.update(0);
    CHECK(hooksOf(v) == hooks);
}

// `make` adds the view for a model; `whileBehind` does more to it from inside the signal, and
// `after` checks more at the end.
template <class Make>
void updatesWhileBehind(const Op& op, bool missed, Make make, std::function<void()> whileBehind = {},
                        std::function<void(const StrictRows&)> after = {}) {
    CAPTURE(op.kind);
    CAPTURE(op.first);
    CAPTURE(missed);
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto m = std::make_shared<StrictRows>(60);
    std::function<void()> handler;
    const auto run = [&] {
        if (handler) std::exchange(handler, nullptr)();
    };
    const wb::ScopedConnection c1 = m->rowsInserted.connect([&](std::size_t, std::size_t) { run(); });
    const wb::ScopedConnection c2 = m->rowsRemoved.connect([&](std::size_t, std::size_t) { run(); });
    const wb::ScopedConnection c3 = m->rowsMoved.connect([&](std::size_t, std::size_t, std::size_t) { run(); });
    const wb::ScopedConnection c4 = m->reset.connect([&] { run(); });
    auto& v = make(win.root(), m);
    v.setRowHeight(20);
    v.setSelectionMode(wb::SelectionMode::Multi);
    v.setEditable(true);
    v.setDragEnabled(true);
    ctx.update(0);
    ctx.update(0);
    handler = [&] {
        useWhileBehind(ctx, win, v, *m);
        const int reads = m->reads;
        if (whileBehind) whileBehind();
        CHECK(m->reads == reads);
        if (missed) throw std::runtime_error("app");
    };
    auto& r = m->rows;
    const auto at = [&](std::size_t i) { return r.begin() + static_cast<std::ptrdiff_t>(i); };
    const auto emit = [&] {
        switch (op.kind) {
        case Op::Insert:
            for (std::size_t i = 0; i < op.n; ++i) r.insert(at(op.first + i), m->next++);
            m->rowsInserted.emit(op.first, op.n);
            break;
        case Op::Remove:
            r.erase(at(op.first), at(op.first + op.n));
            m->rowsRemoved.emit(op.first, op.n);
            break;
        case Op::Move: {
            const std::vector<int> block(at(op.first), at(op.first + op.n));
            r.erase(at(op.first), at(op.first + op.n));
            r.insert(at(op.to), block.begin(), block.end());
            m->rowsMoved.emit(op.first, op.n, op.to);
            break;
        }
        case Op::Reset:
            r.clear();
            for (std::size_t i = 0; i < op.n; ++i) r.push_back(m->next++);
            m->reset.emit();
            break;
        case Op::Change: break;
        }
    };
    if (missed) CHECK_THROWS_AS(emit(), std::runtime_error);
    else emit();
    ctx.update(0);  // one is enough
    CHECK(v.count() == r.size());
    const auto shown = [&] {
        std::size_t n = 0;
        for (std::size_t i = 0; i < v.count(); ++i) {
            const wb::Rect box = v.itemRect(i).intersect(v.bounds());
            const wb::ViewItem* item = v.itemAt(i);
            if (item) CHECK(item->text() == "r" + std::to_string(r[v.keyOfIndex(i).value()]));
            if (box.empty()) continue;
            CHECK(item != nullptr);
            ++n;
        }
        CHECK(n > 0);
    };
    shown();
    v.setScrollOffset({0, 0});
    ctx.update(0);
    ctx.update(0);
    shown();
    if (after) after(*m);
    CHECK(m->bad == 0);
}

const std::vector<Op> kBehind{{Op::Insert, 0, 3}, {Op::Insert, 60, 2}, {Op::Insert, 5, 0},   {Op::Remove, 0, 20},
                              {Op::Remove, 50, 10}, {Op::Move, 0, 5, 55}, {Op::Move, 40, 20, 0}, {Op::Reset, 0, 12},
                              {Op::Reset, 0, 80}};

}  // namespace

TEST_CASE("a list or grid binds and reads no row while it is behind its model") {
    for (const Op& op : kBehind)
        for (const bool missed : {false, true}) {
            updatesWhileBehind(op, missed, [](wb::Widget& root, const std::shared_ptr<StrictRows>& m) -> auto& {
                auto& v = root.add<Counted<wb::ListView>>();
                v.layout().stretch = 1;
                v.setModel(m);
                return v;
            });
            updatesWhileBehind(op, missed, [](wb::Widget& root, const std::shared_ptr<StrictRows>& m) -> auto& {
                auto& v = root.add<Counted<wb::GridView>>();
                v.layout().stretch = 1;
                v.setCellSize({60, 40}).setModel(m);
                return v;
            });
        }
}

TEST_CASE("a table binds, sorts and reads no row while it is behind its model") {
    for (const Op& op : kBehind)
        for (const bool missed : {false, true})
            for (const bool sorted : {false, true})
                for (const int act : {0, 1, 2, 3}) {
                    CAPTURE(sorted);
                    CAPTURE(act);
                    wb::TableView* table = nullptr;
                    const auto make = [&](wb::Widget& root, const std::shared_ptr<StrictRows>& m) -> auto& {
                        table = &root.add<wb::TableView>();
                        table->layout().stretch = 1;
                        wb::TableColumn fit{.title = "B", .width = 60, .modelColumn = 0};
                        fit.sizing = wb::ColumnSizing::FitContent;
                        table->setColumns({{.title = "A", .width = 90}, fit});
                        table->setModel(m);
                        if (sorted) table->setSort(0, wb::SortOrder::Descending);
                        return table->body();
                    };
                    // What code can ask of the table meanwhile. The sort follows once it has caught up.
                    const auto meanwhile = [&] {
                        if (act == 1) table->setSort(1, wb::SortOrder::Ascending);
                        if (act == 2) table->setSort(0, wb::SortOrder::Unsorted);
                        if (act == 3) table->fitColumn(0);
                    };
                    updatesWhileBehind(op, missed, make, meanwhile, [&](const StrictRows& m) {
                        const std::optional<std::size_t> by = table->sortColumn();
                        CHECK(by.has_value() == (act == 1 || (sorted && act != 2)));
                        std::vector<int> want = m.rows, got;
                        if (by && *by == 1) std::sort(want.begin(), want.end());
                        else if (by) std::sort(want.begin(), want.end(), std::greater<>());
                        for (std::size_t i = 0; i < table->body().count(); ++i)
                            got.push_back(m.rows[table->body().keyOfIndex(i).value()]);
                        CHECK(got == want);
                    });
                }
}

TEST_CASE("a sorted table sorts again after a rowsChanged it did not hear") {
    struct Named : wb::ListModel {
        std::vector<std::string> names{"a", "b", "c"};
        std::size_t rowCount() const override { return names.size(); }
        std::string text(std::size_t row, std::size_t) const override { return names.at(row); }
    };
    wb::Context ctx;
    auto m = std::make_shared<Named>();
    bool fail = true;
    const wb::ScopedConnection c = m->rowsChanged.connect([&](std::size_t, std::size_t) {
        if (std::exchange(fail, false)) throw std::runtime_error("app");
    });
    auto& t = ctx.createWindow({.size{300, 200}}).root().add<wb::TableView>();
    t.setColumns({{.title = "A"}});
    t.setModel(m);
    t.setSort(0, wb::SortOrder::Ascending);
    ctx.update(0);
    m->names[0] = "z";
    CHECK_THROWS_AS(m->rowsChanged.emit(0, 1), std::runtime_error);
    ctx.update(0);
    ctx.update(0);
    std::vector<std::string> shown;
    for (std::size_t i = 0; i < 3; ++i) shown.push_back(t.body().itemAt(i)->text());
    CHECK(shown == std::vector<std::string>{"b", "c", "z"});
}

TEST_CASE("a sorted table sorts once for changes nested in one another") {
    auto m = std::make_shared<StrictRows>(6);
    std::function<void()> handler;
    const wb::ScopedConnection c = m->rowsInserted.connect([&](std::size_t, std::size_t) {
        if (handler) std::exchange(handler, nullptr)();
    });
    wb::Context ctx;
    auto& t = ctx.createWindow({.size{300, 200}}).root().add<wb::TableView>();
    t.setColumns({{.title = "A"}});
    t.setModel(m);
    t.setSort(0, wb::SortOrder::Ascending);
    ctx.update(0);
    int selections = 0;
    t.setSelection([] {
        wb::ItemSelection s;
        s.add(3, 3);
        return s;
    }());
    t.onSelectionChanged([&] {
        ++selections;
        CHECK(t.body().count() == m->rows.size());
    });
    const int reads = m->reads;  // a sort reads each row's text once
    handler = [&] {
        m->rows.erase(m->rows.begin());
        m->rowsRemoved.emit(0, 1);
        CHECK(m->reads == reads);  // the first change has not reached the table yet
    };
    m->rows.insert(m->rows.begin(), m->next++);
    m->rowsInserted.emit(0, 1);
    CHECK(m->reads == reads + 6);
    CHECK(m->bad == 0);
    CHECK(selections == 1);  // one for both changes
    CHECK(t.body().isSelected(3));
    CHECK(t.body().count() == 6);
}

TEST_CASE("a table may be removed by the signals of a model reset it goes on to sort after") {
    for (const bool sorted : {false, true}) {
        CAPTURE(sorted);
        wb::Context ctx;
        auto m = std::make_shared<StrictRows>(6);
        auto& t = ctx.createWindow({.size{300, 200}}).root().add<wb::TableView>();
        t.setColumns({{.title = "A"}});
        t.setModel(m);
        if (sorted) t.setSort(0, wb::SortOrder::Descending);
        t.setSelection([] {
            wb::ItemSelection s;
            s.add(3, 3);
            return s;
        }());
        ctx.update(0);
        bool gone = false;
        const wb::ScopedConnection c = t.destroyed.connect([&] { gone = true; });
        t.onSelectionChanged([&] { t.remove(wb::Transition::Immediate); });
        m->rows.resize(3);
        const int reads = m->reads;
        m->reset.emit();  // not inside a dispatch: the removal is not put off by anyone else
        CHECK(gone);
        CHECK(m->reads == reads);
        ctx.update(0);
    }
}

TEST_CASE("a tree binds and reads no row while it is behind its model") {
    enum Change { Insert, InsertDeep, Remove, RemoveOpen, Move, Reset };
    for (const Change change : {Insert, InsertDeep, Remove, RemoveOpen, Move, Reset})
        for (const bool missed : {false, true}) {
            CAPTURE(change);
            CAPTURE(missed);
            wb::Context ctx;
            wb::Window& win = ctx.createWindow({.size{300, 200}});
            auto m = std::make_shared<StrictTree>();
            std::vector<ItemKey> top;
            for (int i = 0; i < 30; ++i) {
                top.push_back(m->add(wb::kRootItem, "r" + std::to_string(i)));
                m->add(top.back(), "ra" + std::to_string(i));
                m->add(top.back(), "rb" + std::to_string(i));
            }
            std::function<void()> handler;
            const auto run = [&] {
                if (handler) std::exchange(handler, nullptr)();
            };
            const wb::ScopedConnection c1 =
                m->childrenInserted.connect([&](ItemKey, std::size_t, std::size_t) { run(); });
            const wb::ScopedConnection c2 =
                m->childrenRemoved.connect([&](ItemKey, std::size_t, std::size_t) { run(); });
            const wb::ScopedConnection c3 =
                m->childMoved.connect([&](ItemKey, std::size_t, ItemKey, std::size_t) { run(); });
            const wb::ScopedConnection c4 = m->reset.connect([&] { run(); });
            auto& v = win.root().add<Counted<wb::TreeView>>();
            v.layout().stretch = 1;
            v.setRowHeight(20).setSelectionMode(wb::SelectionMode::Multi).setEditable(true).setDragEnabled(true);
            v.setModel(m);
            for (const ItemKey k : {top[0], top[28], top[29]}) v.expand(k);
            ctx.update(0);
            ctx.update(0);
            handler = [&] {
                useWhileBehind(ctx, win, v, *m);
                if (missed) throw std::runtime_error("app");
            };
            const auto act = [&] {
                switch (change) {
                case Insert: m->add(wb::kRootItem, "rnew", std::nullopt, 0); break;
                case InsertDeep: m->add(top[29], "rnew", std::nullopt, 1); break;
                case Remove: m->remove(top[5]); break;
                case RemoveOpen: m->remove(top[29]); break;
                case Move: m->move(top[29], wb::kRootItem, 0); break;
                case Reset: m->reset.emit(); break;
                }
            };
            if (missed) CHECK_THROWS_AS(act(), std::runtime_error);
            else act();
            ctx.update(0);
            std::vector<ItemKey> want;
            const std::function<void(ItemKey)> walk = [&](ItemKey p) {
                for (std::size_t i = 0; i < m->childCount(p); ++i) {
                    want.push_back(m->child(p, i));
                    if (v.isExpanded(want.back())) walk(want.back());
                }
            };
            walk(wb::kRootItem);
            for (const float y : {-1.f, 0.f}) {
                if (y == 0) {
                    v.setScrollOffset({0, y});
                    ctx.update(0);
                }
                REQUIRE(v.count() == want.size());
                for (std::size_t i = 0; i < v.count(); ++i) {
                    CHECK(v.keyOfIndex(i) == want[i]);
                    const wb::ViewItem* item = v.itemAt(i);
                    if (item) CHECK(item->text() == m->text(want[i], 0));
                    if (!v.itemRect(i).intersect(v.bounds()).empty()) CHECK(item != nullptr);
                }
            }
            CHECK(m->bad == 0);
        }
}

TEST_CASE("an item expanded or collapsed while a tree is behind its model shows its children once") {
    for (const int what : {0, 1, 2, 3, 4}) {
        CAPTURE(what);
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 400}});
        auto m = std::make_shared<StrictTree>();
        const ItemKey a = m->add(wb::kRootItem, "a"), a1 = m->add(a, "a1");
        const ItemKey b = m->add(wb::kRootItem, "b");
        m->add(a1, "a11");
        m->add(b, "b1");
        std::function<void()> handler;
        const auto run = [&] {
            if (handler) std::exchange(handler, nullptr)();
        };
        const wb::ScopedConnection c1 =
            m->childrenInserted.connect([&](ItemKey, std::size_t, std::size_t) { run(); });
        const wb::ScopedConnection c2 = m->childrenRemoved.connect([&](ItemKey, std::size_t, std::size_t) { run(); });
        wb::TreeView& v = win.root().add<wb::TreeView>();
        v.layout().stretch = 1;
        v.setRowHeight(20).setModel(m);
        ctx.update(0);
        std::vector<std::string> expect;
        if (what == 0) {  // the parent of the new child
            handler = [&] { v.expand(a); };
            m->add(a, "new", std::nullopt, 0);
            expect = {"a", "new", "a1", "b"};
        } else if (what == 1) {  // with its descendants
            handler = [&] { v.expand(a, true); };
            m->add(a, "new", std::nullopt, 0);
            expect = {"a", "new", "a1", "a11", "b"};
        } else if (what == 2) {  // the item that was removed
            handler = [&] { v.expand(a); };
            m->remove(a);
            expect = {"b"};
        } else if (what == 3) {
            v.expand(a, true);
            handler = [&] { v.collapse(a, true); };
            m->remove(a);
            expect = {"b"};
        } else {
            v.expand(a);
            handler = [&] { v.collapse(a); };
            m->add(a, "new", std::nullopt, 0);
            expect = {"a", "b"};
        }
        CHECK(v.count() == expect.size());
        ctx.update(0);
        ctx.update(0);
        CHECK(shown(v, *m) == expect);
        CHECK(m->bad == 0);
    }
}

TEST_CASE("a missed signal alone makes the view lay out again") {
    OrderFixture f(6);
    f.settle();
    f.handler = [] { throw std::runtime_error("app"); };
    CHECK_THROWS_AS(f.run({Op::Insert, 0, 2}), std::runtime_error);
    f.handler = nullptr;
    CHECK(f.ctx.needsRedraw());  // a host that sleeps wakes for it
    f.ctx.update(0);
    for (const auto& s : f.views) CHECK(s->view->count() == 8);
    CHECK(f.views[1]->view->itemAt(0)->text() == IdModel::show(f.model->rows[0]));
    // A missed rowsChanged: only the texts.
    f.handler = [] { throw std::runtime_error("app"); };
    CHECK_THROWS_AS(f.run({Op::Change, 0, 1}), std::runtime_error);
    f.handler = nullptr;
    f.ctx.update(0);
    CHECK(f.views[1]->view->itemAt(0)->text() == IdModel::show(f.model->rows[0]));
}

TEST_CASE("a view removed before its model's emission ends is not told") {
    for (const bool throws : {false, true}) {
        CAPTURE(throws);
        OrderFixture f(6);
        f.handler = [&] {
            f.views[1]->view->remove(wb::Transition::Immediate);
            f.views.erase(f.views.begin() + 1);
            dynamic_cast<wb::GridView&>(*f.views[1]->view).setModel(nullptr);
            if (throws) throw std::runtime_error("app");
        };
        if (throws) CHECK_THROWS_AS(f.run({Op::Insert, 0, 2}), std::runtime_error);
        else f.run({Op::Insert, 0, 2});
        f.handler = nullptr;
        f.settle();
        CHECK(f.views[0]->view->count() == 8);
        CHECK(f.views[1]->view->count() == 0);
    }
}
