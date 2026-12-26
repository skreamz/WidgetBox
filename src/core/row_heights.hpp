#pragma once
// The places of rows of different heights (not installed): RowHeights, the index of heights, and
// ItemHeights, what an ItemView keeps while the app gives it row heights or it measures its rows.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "widgetbox/geometry.hpp"
#include "widgetbox/item_model.hpp"

namespace wb::detail {

// Heights of rows [0, size()), finite and not negative, and their running sums in double: a
// Fenwick tree, built again by the first question after an insert, a removal or a move. The
// question is then O(n), and every other one, and set, O(log n). Indices are the caller's to
// check, but offset takes any (past the end: total()).
class RowHeights {
public:
    void reset(std::size_t n, float height);
    void assign(std::vector<float> heights);
    void insert(std::size_t first, std::size_t n, float height);
    void remove(std::size_t first, std::size_t n);
    // The block's first row ends at `to`, counted after the block left.
    void move(std::size_t first, std::size_t n, std::size_t to);
    void set(std::size_t i, float height);

    std::size_t size() const { return heights_.size(); }
    float height(std::size_t i) const { return heights_[i]; }
    // Where row i starts: the sum of the heights before it.
    double offset(std::size_t i) const;
    double total() const { return offset(size()); }
    // The row that holds y, its top edge included: 0 above the first one, size() from total() on.
    std::size_t indexAt(double y) const;

private:
    void build() const;
    std::vector<float> heights_;
    mutable std::vector<double> sums_;  // the Fenwick tree, from 1
    mutable bool built_ = false;
};

// An ItemView's rows while they have heights of their own (null while they are uniform).
struct ItemHeights {
    // A higher row counts as the uniform height, so that one bad answer cannot push the rows after
    // it out of the reach of float offsets.
    static constexpr float kMaxHeight = 1000000;
    static constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
    // What a float offset may miss a row's edge by.
    static constexpr double kEdge = 0.01;

    struct Row {
        ItemKey key = 0;     // its key now; follows shiftKeys and moveKeys ahead of the rows
        bool gone = false;   // the key was dropped: the next reorder leaves the row out
        bool due = true;     // its height is to be asked for; until then it has the one it had
        bool plain = true;   // it has the uniform height (no answer yet, or a bad one)
        bool asked = false;  // the function runs for it now
        bool named = false;  // the change being applied named it: it may have moved in the order
        // Of a view that measures its rows:
        bool failed = false;       // its content threw while it was measured in measuredIn
        std::uint64_t measuredIn = 0;  // Measure::gen when it was measured; another: an estimate
        std::uint64_t seen = 0;    // Measure::stamp when it last showed
        std::uint64_t was = 0;     // Measure::before of the last update it showed before and in
    };
    std::shared_ptr<const std::function<float(ItemKey)>> ask;  // null in a view that measures
    float uniform = 0;       // the height of the plain rows
    RowHeights index;
    std::vector<Row> rows;   // as many as the index has
    std::size_t due = 0;     // how many rows are due
    bool asking = false;     // the function is being asked
    bool sortOwed = false;   // the next reorder is not the sort that the named rows wait for

    // The heights of rows that left the view while the model still has their items (a collapsed
    // parent's), 0 for a plain one. Not used while in doubt: an item removed since may have given
    // its id to another.
    std::unordered_map<ItemKey, float> kept;
    bool keptInDoubt = false;

    // What stays in place in the view, from the first change after a layout until a layout with
    // every height known. One rule:
    // - The first visible row stays where it is, whatever happens around it.
    // - When it is removed, its place is held open until the next arrange: rows inserted there
    //   take the places of the removed ones, in order, and the one that takes the anchor's is the
    //   anchor. Until one does the row after the place starts the view. A sort may put new rows
    //   there too. A change of the order closes the place.
    // - When a reorder moves it among the rows that kept their order, the next visible row that
    //   kept it stays where it is instead.
    // - When there is no such row, the scroll offset stays.
    struct Anchor {
        std::size_t row;         // the row that stays (kNone: the offset does)
        double into;             // the scroll offset from the row's top (kNone: from the content's)
        double seen;             // the area's scroll offset that stands for; its moves since are added
        double at;               // the offset asked of the area last, with what it moved
        bool open = false;       // the anchor was removed: `row` is the one after its place
        std::size_t before = 0;  // of the rows removed there, how many were above the anchor
    };
    std::optional<Anchor> anchor;

    // Of a view that measures its rows (item_view_measured.cpp). Such a view has no due rows: one
    // not measured yet has an estimate, the height it had last or the uniform one.
    //
    // A correction by measuring keeps the view in place by another rule than a change of the
    // model, for the row that starts the view may have come in just now: the first visible row
    // that showed before this update stays. The first of these that applies wins:
    // - a pending scrollToIndex puts its row where it was asked;
    // - a view that was at the very bottom before the change stays there;
    // - the row above, or else what Anchor says.
    struct Measure {
        // What heights depend on besides the content: (0, the row's width) or, for a table's
        // cells, each one's column and width.
        using Widths = std::vector<std::pair<std::uint64_t, float>>;
        std::uint64_t gen = 1;     // bumped when they or the layout epoch change: measure again
        Widths widths, scratch;
        std::uint64_t epoch = 0;
        float rowWidth = 0;        // the row's width of the last layout
        bool busy = false;         // a content is being measured

        // The update this is about (Context::layoutStep_), and how the view was before it.
        std::uint64_t step = 0;
        std::uint64_t stamp = 1, before = 1;  // rows that showed then have `before` (Row::seen, was)
        bool bottom = false, bottomNow = false;  // at the very bottom of content that scrolls
        bool top = true, topNow = true;
        bool asked = false;        // setScrollOffset or a sort chose the offset since the last arrange,
        bool askedNow = false;     // or before it in this update: it stays when no row does
        bool stick = false;        // heights changed at the bottom: the next arrange goes there
        bool changed = false;      // heights changed since the last arrange
        std::optional<Anchor> held;  // the row that stays, between two arranges of one update

        // An Auto gutter's room, kept at this viewport size until rows change (keepsGutterRoom).
        // Estimates may have taken it: once every row is measured and they fit beside the room, it is
        // given back, once. Rows that then overflow without it take it for good.
        bool room = false;
        bool roomTried = false;
        Size roomFor;
        bool otherModel = false;   // the next reset is setModel's: no height stays for it
        std::uint64_t changes = 0, roomChanges = 0;  // changes other than by a new width
    };
    std::unique_ptr<Measure> measure;  // null: the heights are the app's
    bool shownBefore(const Row& r) const { return r.seen == measure->before || r.was == measure->before; }

    // Takes the row at a content offset of `y` as the anchor (there must be one).
    void anchorTo(double y);

    // The first due row from i on, or kNone.
    std::size_t nextDue(std::size_t i) const;
    // The row's data changed: its height is asked for again or, in a view that measures, only an
    // estimate until it is measured.
    void setDue(std::size_t i);
    // Where the anchor is now, without what the area moved since.
    double anchorOffset() const;
    // The scroll offset is what stays: `offset`, the one the area has.
    void holdOffset(double offset);
    // The order changed: old row i is row now[i] (kNone: gone), its height in `was`, its books in
    // `old`; rows that no old one became are new. Passes the anchor on when it has to; `offset` as
    // for holdOffset, `view` the height of the viewport.
    void reorderAnchor(const std::vector<Row>& old, const RowHeights& was, const std::vector<std::size_t>& now,
                       double offset, double view);
};

// Where each key of the old rows was: a table when the keys are row indices (or near), else a map.
class KeyPlaces {
public:
    explicit KeyPlaces(const std::vector<ItemHeights::Row>& rows) {
        for (const ItemHeights::Row& r : rows)
            if (!r.gone) top_ = std::max(top_, r.key);
        dense_ = top_ / 4 <= rows.size();
        if (dense_) table_.assign(static_cast<std::size_t>(top_) + 1, ItemHeights::kNone);
        else map_.reserve(rows.size());
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].gone) continue;
            if (dense_) table_[static_cast<std::size_t>(rows[i].key)] = i;
            else map_[rows[i].key] = i;
        }
    }
    std::size_t find(ItemKey k) const {
        if (dense_) return k <= top_ ? table_[static_cast<std::size_t>(k)] : ItemHeights::kNone;
        const auto it = map_.find(k);
        return it == map_.end() ? ItemHeights::kNone : it->second;
    }

private:
    ItemKey top_ = 0;
    bool dense_ = false;
    std::vector<std::size_t> table_;
    std::unordered_map<ItemKey, std::size_t> map_;
};

}  // namespace wb::detail
