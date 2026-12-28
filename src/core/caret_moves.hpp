#pragma once
// Moving a caret on screen over one row of caret stops, shared by TextField and TextEdit (not installed).
//
// A row is a line's stops, or a part of them that is shown as one row: the last stop is the row's end.
// A cluster here is what lies between two stops next to each other. Where a row has text that reads
// right to left, the functions go by where its clusters are; where it has none, and where the
// provider does not say (CaretStop::before is NaN), the text's order is the order on screen.
// None allocates (selectionBoxes: only in the vector it is given), and each takes time linear in the
// row (selectionBoxes: and sorts its boxes when they are not in order already).
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/font.hpp"

namespace wb::detail {

// Where a caret stands: at the near edge of the cluster that starts at `byte`, or, when `after`, at
// the far edge of the one that ends there. The two are apart only where the direction changes. At a
// row's first stop nothing ends and at its last nothing starts: both mean the one edge there is.
struct CaretPlace {
    std::size_t byte = 0;
    bool after = false;
};

// Whether any of the row reads right to left, as far as its provider says.
bool hasRightToLeft(std::span<const CaretStop> row);

// The x of a place. A byte that is no stop is taken for the last stop before it.
float placeX(std::span<const CaretStop> row, CaretPlace p);

// The width of the row's text: its largest edge.
float rowWidth(std::span<const CaretStop> row);

// One cluster on from `from`, to the edge of it on that side; the place belongs to the cluster just
// crossed, so typing goes on with its text. Clusters without width are crossed along with the next one
// that has some, never alone. nullopt at the row's edge.
std::optional<CaretPlace> moveVisually(std::span<const CaretStop> row, CaretPlace from, bool right);

// Past the blanks on that side and the word after them (charClass), to its edge there; without a word, to
// the row's edge. A word that a change of direction splits on screen is crossed one part at a time. The
// row's bytes count in `text`. nullopt at the row's edge.
std::optional<CaretPlace> moveWordVisually(std::span<const CaretStop> row, std::string_view text, CaretPlace from,
                                           bool right);

// The place nearest to x, on the cluster x is over: its nearer edge.
CaretPlace placeAt(std::span<const CaretStop> row, float x);

// The cluster x is over, by the index of its stop.
std::optional<std::size_t> clusterAt(std::span<const CaretStop> row, float x);

// Replaces `out` with the boxes, as [left, right), of the clusters from byte `from` to byte `to`:
// merged where they touch, left to right. A byte that is no stop is taken for the last stop before it.
void selectionBoxes(std::span<const CaretStop> row, std::size_t from, std::size_t to,
                    std::vector<std::pair<float, float>>& out);

// The outer edge, on that side, of the boxes of [from, to), as a place on the cluster there.
CaretPlace selectionEdge(std::span<const CaretStop> row, std::size_t from, std::size_t to, bool right);

}  // namespace wb::detail
