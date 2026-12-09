#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_selection.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/list_view.hpp"

namespace {

using wb::ItemKey;
using wb::ItemSelection;
using wb::Key;
using wb::Modifiers;
using wb::PointerAction;
using wb::PointerType;
using wb::SelectionMode;
using wb::ViewItem;
using Ranges = std::vector<ItemSelection::Range>;
using Currents = std::vector<std::optional<ItemKey>>;

// An ItemView over a vector of keys the test permutes (both key flags false: keys move
// independently of the rows, as in a sorted table).
class KeyView : public wb::ItemView {
public:
    std::vector<ItemKey> keys;
    int binds = 0;

    KeyView() : ItemView("ListRow") {}

    void setKeys(std::vector<ItemKey> k) {
        keys = std::move(k);
        itemsReset(keys.size());
    }
    void reorder(std::size_t n) { itemsReordered(n); }
    void shift(ItemKey first, std::int64_t delta) { shiftKeys(first, delta); }

protected:
    ItemKey keyAt(std::size_t i) const override { return i < keys.size() ? keys[i] : 0; }
    std::optional<std::size_t> indexOfKey(ItemKey k) const override {
        const auto it = std::find(keys.begin(), keys.end(), k);
        if (it == keys.end()) return std::nullopt;
        return static_cast<std::size_t>(it - keys.begin());
    }
    void bindItem(ViewItem& item, std::size_t i) override {
        ++binds;
        item.setText("k" + std::to_string(keys[i]));
    }
    std::string itemText(std::size_t i) override { return i < keys.size() ? "k" + std::to_string(keys[i]) : ""; }
};

std::vector<ItemKey> iota(ItemKey from, std::size_t n) {
    std::vector<ItemKey> v(n);
    for (std::size_t i = 0; i < n; ++i) v[i] = from + i;
    return v;
}

std::vector<ItemKey> reversed(std::vector<ItemKey> v) {
    std::reverse(v.begin(), v.end());
    return v;
}

// A 300 x 200 window filled by a KeyView of 20-unit rows (every one of up to 10 rows shown).
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    KeyView& view = win.root().add<KeyView>();
    int selections = 0;
    Currents currents;

    explicit Fixture(std::vector<ItemKey> keys) {
        ctx.setAppleModifiers(false);
        view.setRowHeight(20);
        view.setKeys(std::move(keys));
        view.onSelectionChanged([this] { ++selections; })
            .onCurrentChanged([this](std::optional<ItemKey> k) { currents.push_back(k); });
        ctx.update(0);
    }
    Ranges ranges() const {
        auto r = view.selection().ranges();
        return {r.begin(), r.end()};
    }
    void pointer(PointerAction a, std::size_t row, Modifiers m = {}) {
        wb::PointerEvent e{a, PointerType::Mouse, {50, static_cast<float>(row) * 20 + 10}, 0, 0};
        e.clicks = a == PointerAction::Down ? 1 : 0;
        e.mods = m;
        ctx.queueEvent(win.id(), e);
        ctx.update(0);
    }
    void click(std::size_t row, Modifiers m = {}) {
        pointer(PointerAction::Down, row, m);
        pointer(PointerAction::Up, row, m);
    }
    void reverse() {
        view.keys = reversed(view.keys);
        view.reorder(view.keys.size());
    }
};

// A ListView counting its keyAt calls (ListView's keys are indices: contiguousKeys()).
class CountingList : public wb::ListView {
public:
    mutable std::size_t keyAtCalls = 0;

protected:
    ItemKey keyAt(std::size_t index) const override {
        ++keyAtCalls;
        return ListView::keyAt(index);
    }
};

ItemSelection keysSelection(ItemKey a, ItemKey b) {
    ItemSelection s;
    s.add(a, b);
    return s;
}

}  // namespace

TEST_CASE("itemsReordered keeps the selection and moves the current row with its key") {
    Fixture f(iota(10, 10));
    f.view.setSelectionMode(SelectionMode::Multi);
    f.view.setSelection(keysSelection(12, 14));  // rows 2-4
    REQUIRE(f.view.setCurrent(13));
    REQUIRE(f.view.currentIndex() == std::size_t{3});
    f.selections = 0;
    f.currents.clear();
    const ItemSelection before = f.view.selection();
    f.reverse();
    CHECK(f.view.selection() == before);
    CHECK(f.view.currentIndex() == std::size_t{6});
    CHECK(f.view.current() == ItemKey{13});
    CHECK(f.selections == 0);
    CHECK(f.currents.empty());
    f.ctx.update(0);
    REQUIRE(f.view.itemAt(6));
    CHECK(f.view.itemAt(6)->isCurrent());
    CHECK(f.view.itemAt(6)->isSelected());
    CHECK_FALSE(f.view.itemAt(3)->isCurrent());
    CHECK_FALSE(f.view.itemAt(3)->isSelected());  // key 16
    CHECK(f.view.keyOfIndex(0) == ItemKey{19});
    CHECK_FALSE(f.view.keyOfIndex(10));
}

TEST_CASE("itemsReordered rebinds the materialised rows") {
    Fixture f(iota(10, 10));
    std::size_t bound = 0;
    for (std::size_t i = 0; i < f.view.count(); ++i)
        if (f.view.itemAt(i)) ++bound;
    REQUIRE(bound == 10);
    f.view.binds = 0;
    f.reverse();
    f.ctx.update(0);
    CHECK(f.view.binds == static_cast<int>(bound));
    for (std::size_t i = 0; i < f.view.count(); ++i) {
        ViewItem* it = f.view.itemAt(i);
        REQUIRE(it);
        CHECK(it->key() == f.view.keys[i]);
        CHECK(it->text() == "k" + std::to_string(f.view.keys[i]));
    }
}

TEST_CASE("a Shift range after a reorder uses the anchor's key") {
    Fixture f(iota(10, 10));
    f.view.setSelectionMode(SelectionMode::Multi);
    f.click(2);  // key 12: current and anchor
    REQUIRE(f.view.current() == ItemKey{12});
    f.reverse();  // key 12 at row 7, key 15 at row 4
    f.ctx.update(0);
    f.click(4, {.shift = true});
    CHECK(f.ranges() == Ranges{{12, 15}});
    CHECK(f.view.current() == ItemKey{15});
}

TEST_CASE("shiftKeys moves the selection and the current key with an insert") {
    // Keys are model rows shown in reverse (a descending sort).
    Fixture f(reversed(iota(0, 10)));
    f.view.setSelectionMode(SelectionMode::Multi);
    f.view.setSelection(keysSelection(5, 5));
    REQUIRE(f.view.setCurrent(1));
    REQUIRE(f.view.currentIndex() == std::size_t{8});
    f.selections = 0;
    f.currents.clear();
    // Two model rows inserted at 3: keys 3 and up move up by 2.
    f.view.keys = reversed(iota(0, 12));
    f.view.shift(3, 2);
    f.view.reorder(12);
    CHECK(f.ranges() == Ranges{{7, 7}});
    CHECK(f.view.current() == ItemKey{1});
    CHECK(f.view.currentIndex() == std::size_t{10});
    CHECK(f.selections == 1);
    CHECK(f.currents.empty());
    // A current key that shifts is reported with its new key (as a list's insert above it).
    REQUIRE(f.view.setCurrent(7));
    f.currents.clear();
    f.selections = 0;
    f.view.keys = reversed(iota(0, 13));
    f.view.shift(0, 1);
    f.view.reorder(13);
    CHECK(f.view.current() == ItemKey{8});
    CHECK(f.ranges() == Ranges{{8, 8}});
    CHECK(f.currents == Currents{8});
    CHECK(f.selections == 1);
}

TEST_CASE("shiftKeys dropping the current key moves current as a removal does") {
    Fixture f(reversed(iota(0, 10)));
    f.view.setSelectionMode(SelectionMode::Multi);
    f.view.setSelection(keysSelection(5, 6));
    REQUIRE(f.view.setCurrent(5));
    REQUIRE(f.view.currentIndex() == std::size_t{4});
    f.selections = 0;
    f.currents.clear();
    // Model row 5 removed: later keys move down by one.
    f.view.keys = reversed(iota(0, 9));
    f.view.shift(5, -1);
    f.view.reorder(9);
    CHECK(f.ranges() == Ranges{{5, 5}});  // the old key 6
    CHECK(f.view.currentIndex() == std::size_t{4});  // the row now at its old index
    CHECK(f.view.current() == ItemKey{4});
    CHECK(f.currents == Currents{4});
    CHECK(f.selections == 1);
    // The last rows: current is clamped to the new last row.
    REQUIRE(f.view.setCurrent(0));  // row 8
    f.currents.clear();
    f.view.keys = reversed(iota(1, 8));  // model row 0 removed: keys 1..8 become 0..7
    for (auto& k : f.view.keys) --k;
    f.view.shift(0, -1);
    f.view.reorder(8);
    CHECK(f.view.currentIndex() == std::size_t{7});
    CHECK(f.view.current() == ItemKey{0});
    CHECK(f.currents == Currents{0});
}

TEST_CASE("a pending press survives itemsReordered and applies to its row at release") {
    Fixture f(iota(10, 10));
    f.view.setSelectionMode(SelectionMode::Multi);
    f.view.setSelection(keysSelection(12, 14));
    f.pointer(PointerAction::Down, 3);  // key 13, in a multi-row selection: kept until the release
    REQUIRE(f.ranges() == Ranges{{12, 14}});
    f.reverse();  // key 13 now at row 6
    f.pointer(PointerAction::Up, 3);
    CHECK(f.ranges() == Ranges{{13, 13}});
    CHECK(f.view.current() == ItemKey{13});
    CHECK(f.view.currentIndex() == std::size_t{6});
}

TEST_CASE("removing the view from a currentChanged handler during itemsReordered is safe") {
    Fixture f(reversed(iota(0, 10)));
    REQUIRE(f.view.setCurrent(5));
    f.view.onCurrentChanged([&](std::optional<ItemKey>) { f.view.remove(); });
    f.view.keys = reversed(iota(0, 9));
    f.view.shift(5, -1);
    f.view.reorder(9);
    f.ctx.update(0);
    CHECK(f.win.root().children().empty());
}

TEST_CASE("ListView behaves as before with the split flags") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    CountingList& list = win.root().add<CountingList>();
    std::vector<std::string> rows(100000, "r");
    auto model = std::make_shared<wb::StringListModel>(std::move(rows));
    list.setRowHeight(20);
    list.setModel(model);
    list.setSelectionMode(SelectionMode::Multi);
    ctx.update(0);
    // An insert above the selection shifts it.
    list.setSelection(keysSelection(5, 6));
    REQUIRE(list.setCurrent(6));
    model->insert(0, "new");
    CHECK(list.selection().ranges().front() == ItemSelection::Range{6, 7});
    CHECK(list.current() == ItemKey{7});
    // A Shift range of 100000 rows is one range.
    REQUIRE(list.setCurrent(0));
    list.focus();
    ctx.update(0);
    list.keyAtCalls = 0;
    ctx.queueEvent(win.id(), wb::KeyEvent{Key::End, true, false, {.shift = true}});
    ctx.update(0);
    // contiguousKeys(): one add(keyAt(a), keyAt(b)), not a key per row (that would be 100001
    // calls). The rest are the books and the rows bound around the revealed end.
    CHECK(list.keyAtCalls < 200);
    REQUIRE(list.selection().ranges().size() == 1);
    CHECK(list.selection().ranges().front() == ItemSelection::Range{0, 100000});
}

TEST_CASE("a touch press survives itemsReordered and taps its row at release") {
    Fixture f(iota(10, 10));
    auto touch = [&](PointerAction a, std::size_t row) {
        wb::PointerEvent e{a, PointerType::Touch, {50, static_cast<float>(row) * 20 + 10}, 0, 7};
        e.clicks = a == PointerAction::Down ? 1 : 0;
        f.ctx.queueEvent(f.win.id(), e);
        f.ctx.update(0);
    };
    touch(PointerAction::Down, 3);  // key 13
    f.reverse();                    // key 13 now at row 6
    f.ctx.update(0);
    touch(PointerAction::Up, 6);  // released on its row: a tap
    CHECK(f.view.current() == ItemKey{13});
    CHECK(f.view.currentIndex() == std::size_t{6});
    CHECK(f.ranges() == Ranges{{13, 13}});
    // Released on the row the press was on before the reorder (now key 16): not a tap.
    f.view.clearSelection();
    touch(PointerAction::Down, 2);  // key 17 (reversed order)
    f.reverse();                    // key 17 now at row 7
    f.ctx.update(0);
    touch(PointerAction::Up, 2);
    CHECK(f.view.selection().empty());
    CHECK(f.view.current() == ItemKey{13});
}
