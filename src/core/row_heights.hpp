#pragma once
// The places of rows of different heights (not installed): RowHeights, the index of heights, and
// ItemHeights, what an ItemView keeps while the app gives it row heights.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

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

    struct Row {
        ItemKey key = 0;     // its key now; follows shiftKeys and moveKeys ahead of the rows
        bool gone = false;   // the key was dropped: the next reorder leaves the row out
        bool due = true;     // its height is to be asked for; until then it has the one it had
        bool plain = true;   // it has the uniform height (no answer yet, or a bad one)
        bool asked = false;  // the function runs for it now
    };
    std::shared_ptr<const std::function<float(ItemKey)>> ask;
    float uniform = 0;       // the height of the plain rows
    RowHeights index;
    std::vector<Row> rows;   // as many as the index has
    std::size_t due = 0;     // how many rows are due
    bool asking = false;     // the function is being asked

    // The heights of rows that left the view while the model still has their items (a collapsed
    // parent's), 0 for a plain one. Not used while in doubt: an item removed since may have given
    // its id to another.
    std::unordered_map<ItemKey, float> kept;
    bool keptInDoubt = false;

    // What stays in place in the view, from the first change after a layout until a layout with
    // every height known.
    struct Anchor {
        std::size_t row;  // the row that stays (kNone: the offset does)
        double into;      // the scroll offset from the row's top (kNone: from the content's)
        float seen;       // the area's scroll offset that stands for; what it moved since is added
        double at;        // the offset asked of the area last, with what it moved
    };
    std::optional<Anchor> anchor;

    // The first due row from i on, or kNone.
    std::size_t nextDue(std::size_t i) const;
    void setDue(std::size_t i);
    // Where the anchor is now, without what the area moved since.
    double anchorOffset() const;
};

}  // namespace wb::detail
