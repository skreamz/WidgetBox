#pragma once
// Moving a caret on screen over one row of caret stops, shared by TextField and TextEdit (not installed).
//
// A row is a line's stops, or a part of them that is shown as one row: the last stop is the row's end.
// A cluster here is what lies between two stops next to each other. The first stop's `before` and the last
// one's `x` belong to clusters outside the row and are never read. In a mixed row (isMixed) the functions
// go by where its clusters are; in another, and where the provider does not say (CaretStop::before is
// NaN), the text's order is the order on screen.
// None allocates (selectionBoxes: only in the vector it is given), and each takes time linear in the
// row (selectionBoxes: and sorts its boxes when they are not in order already; retypedAt allocates, and
// sorts what is removed).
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

// Whether the row's clusters may not follow each other from left to right without a gap: some read right to
// left, or a part of a line leaves out what stands between them. False where the provider does not say.
bool isMixed(std::span<const CaretStop> row);

// isMixed of the row, for a caller that keeps it: reading a long row for it at each call costs more than
// the call itself. Unset, the function looks.
using Mixed = std::optional<bool>;

// The x of a place. A byte that is no stop is taken for the last stop before it.
float placeX(std::span<const CaretStop> row, CaretPlace p);

// The width of the row's text: its largest edge.
float rowWidth(std::span<const CaretStop> row);

// One cluster on from `from`, to the edge of it on that side; the place belongs to the cluster just
// crossed, so typing goes on with its text. Clusters without width are crossed along with the next one
// that has some, never alone. nullopt at the row's edge.
std::optional<CaretPlace> moveVisually(std::span<const CaretStop> row, CaretPlace from, bool right,
                                       Mixed mixed = {});

// Past the blanks on that side and the word after them (charClass), to its edge there; without a word, to
// the row's edge. A word that a change of direction splits on screen is crossed one part at a time. The
// row's bytes count in `text`. nullopt at the row's edge.
std::optional<CaretPlace> moveWordVisually(std::span<const CaretStop> row, std::string_view text, CaretPlace from,
                                           bool right, Mixed mixed = {});

// The place nearest to x, on the cluster x is over: its nearer edge.
CaretPlace placeAt(std::span<const CaretStop> row, float x, Mixed mixed = {});

// The cluster x is over, by the index of its stop.
std::optional<std::size_t> clusterAt(std::span<const CaretStop> row, float x);

// Replaces `out` with the boxes, as [left, right), of the clusters from byte `from` to byte `to`:
// merged where they touch, left to right. A byte that is no stop is taken for the last stop before it.
void selectionBoxes(std::span<const CaretStop> row, std::size_t from, std::size_t to,
                    std::vector<std::pair<float, float>>& out, Mixed mixed = {});

// The outer edge, on that side, of the boxes of [from, to), as a place on the cluster there.
CaretPlace selectionEdge(std::span<const CaretStop> row, std::size_t from, std::size_t to, bool right,
                         Mixed mixed = {});

// Where the text of each of the `removed` byte ranges would show if it were typed again after all of them are
// gone: the left edge of its first letter, without what else was removed to the left of it. nullopt: nothing in
// the range shows, or it has letters of both directions. `removed` is sorted, `row` the row before the
// removal, and its bytes count in `text`. Replaces `out`.
using ByteSpan = std::pair<std::size_t, std::size_t>;
void retypedAt(std::span<const CaretStop> row, std::string_view text, std::span<const ByteSpan> removed,
               std::vector<std::optional<float>>& out);
std::optional<float> retypedAt(std::span<const CaretStop> row, std::string_view text, ByteSpan removed);

// The caret after a removal. When one of the two sides of the gap at `byte` is where the removed text would
// show, typed again (`retyped`: retypedAt), the caret stands there, so that typing goes on where the text was;
// else it keeps `side`. The answer is a CaretPlace::after. `row` is the row after the removal.
// The two rows are compared by x alone. Where a removal changes more of the row than its own place (others with
// it that turn blanks or brackets around, or a wrapped row that takes in text from the next), the caret can keep
// the wrong one of its two sides, in a few of a hundred such removals. The text is right all the same, and the
// next key press sets the side anew.
bool sideAfterRemoval(std::span<const CaretStop> row, std::size_t byte, std::optional<float> retyped, bool side);

}  // namespace wb::detail
