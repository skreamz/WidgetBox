// Views that hear a model's changes out of order (a change made inside another's signal by a
// handler that runs before the view's), or miss one: their rows, selection, current row and open
// edit must still be the model's.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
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

    void forgetAll() {
        selected.clear();
        current.reset();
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
                if (after.empty()) current.reset();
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
        bool early;  // connected before the app's handler
        Reference ref;
        std::vector<std::pair<ItemKey, bool>> ended;
    };
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 600}});
    wb::Column& column = win.root().add<wb::Column>();
    std::shared_ptr<IdModel> model;
    std::vector<std::unique_ptr<Seen>> views;
    std::vector<wb::ScopedConnection> connections;
    std::function<void()> handler;  // the app's, for any signal of the model

    explicit OrderFixture(std::size_t n) : model(std::make_shared<IdModel>(n)) {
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
        settle();
    }
    template <class View>
    void add(View& v, bool early) {
        v.layout().preferred = wb::Size{390, 180};
        v.setRowHeight(18);
        v.setSelectionMode(wb::SelectionMode::Multi).setEditable(true);
        v.setModel(model);
        views.push_back(std::make_unique<Seen>(Seen{&v, early, {}, {}}));
        Seen* s = views.back().get();
        s->ref.rows = ids();
        v.editEnded.connect([s](ItemKey k, std::size_t, bool ok) { s->ended.emplace_back(k, ok); });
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
            s.ref = {ids(), {idAt(a)}, idAt(current), std::nullopt};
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
            CHECK((cur ? std::optional<int>(idAt(*cur)) : std::nullopt) == s.ref.current);
            for (std::size_t k = 0; k < model->rowCount(); ++k)
                if (const wb::ViewItem* item = s.view->itemAt(k)) CHECK(item->text() == IdModel::show(model->rows[k]));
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
            for (std::size_t view = 0; view < 3; ++view)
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

TEST_CASE("changes nested twice, and two in a row inside one signal, keep the model's order") {
    for (std::size_t o = 0; o < kOuter.size(); ++o)
        for (std::size_t i = 0; i < kInner.size(); ++i)
            for (const int shape : {0, 1, 2}) {  // o{i, insert}, o{i{move}}, o{i{move}, insert}
                CAPTURE(o);
                CAPTURE(i);
                CAPTURE(shape);
                OrderFixture f(9);
                f.begin(2, 6, 5, 1, 6);
                int depth = 0;
                f.handler = [&] {
                    const int d = depth++;
                    if (d == 0) {
                        f.run(kInner[i]);
                        if (shape != 1) f.run({Op::Insert, 1, 1});
                    } else if (shape != 0 && d == 1) {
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
            for (std::size_t view = 0; view < 3; ++view) {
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
                else f.views[1]->view->invalidateLayout(), f.views[2]->view->invalidateLayout(), f.settle();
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
// with a handler that throws.
void fuzzOrder(std::uint32_t seed, int rounds) {
    CAPTURE(seed);
    std::uint32_t state = seed;
    const auto rnd = [&](std::size_t n) {
        state = state * 1664525u + 1013904223u;
        return n == 0 ? std::size_t{0} : static_cast<std::size_t>(state >> 8) % n;
    };
    OrderFixture f(8);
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
        f.begin(rnd(n), rnd(n), rnd(n), edit ? std::optional<std::size_t>(rnd(3)) : std::nullopt, rnd(n));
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
        for (const auto& v : f.views) v->view->invalidateLayout();
        f.settle();
        f.check();
    }
}

}  // namespace

TEST_CASE("random nested, missed and ordinary changes leave the views as the model") {
    // WB_ORDER_SEEDS=n runs n seeds instead of the fixed one.
    const char* seeds = std::getenv("WB_ORDER_SEEDS");
    const int n = seeds ? std::atoi(seeds) : 1;
    for (int i = 0; i < n; ++i) fuzzOrder(20261225u + static_cast<std::uint32_t>(i), 120);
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
        handler = [&handler, fn = std::move(fn)] {
            const auto run = fn;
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
