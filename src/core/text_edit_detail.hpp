#pragma once
// TextEdit's internals: the row map, line layouts and the widget's private state (not
// installed; tests/core includes it for white-box tests).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "caret_moves.hpp"
#include "edit_menu.hpp"
#include "input_gate.hpp"
#include "mirror.hpp"
#include "text_drag.hpp"
#include "touch_selection.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_document.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_edit_hooks.hpp"
#include "widgetbox/text_search.hpp"
#include "widgetbox/theme.hpp"

namespace wb::detail {

// A vector with a movable gap (a gap buffer): inserting or erasing at index i moves only the
// elements between i and the gap, which stays where the last insert or erase was. A batch of
// changes made from the last line to the first (one TextDocument::applyEdits) so moves each
// element at most about twice, however many changes it holds. An erase near the front moves the
// few elements before it instead and leaves the freed slots as a dead head (reused when the gap
// grows), so a capped log (an append at the end plus an erase of the oldest lines) moves only
// what it erases and appends. Every element moved, or copied when the gap grows, is counted into
// the counter (when set). No element is ever assigned to itself (an empty gap is not moved), so
// elements that own memory (std::vector, std::string) are safe.
template <class T>
class GapVector {
public:
    std::size_t size() const { return data_.size() - head_ - gapLen_; }
    bool empty() const { return size() == 0; }
    T& operator[](std::size_t i) { return data_[head_ + (i < gapAt_ ? i : i + gapLen_)]; }
    const T& operator[](std::size_t i) const { return data_[head_ + (i < gapAt_ ? i : i + gapLen_)]; }
    void clear() {
        data_.clear();
        head_ = gapAt_ = gapLen_ = 0;
    }
    // clear, also releasing the buffer.
    void release() {
        std::vector<T>().swap(data_);
        head_ = gapAt_ = gapLen_ = 0;
    }
    // The slots the buffer holds (the elements, the gap and the dead head).
    std::size_t capacity() const { return data_.capacity(); }
    // n value-initialised elements.
    void reset(std::size_t n) {
        clear();
        data_.resize(n);
    }
    void assign(std::size_t n, const T& v) {
        clear();
        data_.assign(n, v);
    }
    void assign(std::vector<T> v) {
        data_ = std::move(v);
        head_ = gapAt_ = gapLen_ = 0;
    }
    // n value-initialised elements before index at (clamped to size()).
    void insert(std::size_t at, std::size_t n) {
        at = std::min(at, size());
        if (n == 0) return;
        if (gapLen_ < n) grow(n);
        moveGap(at);
        for (std::size_t i = 0; i < n; ++i) data_[head_ + gapAt_ + i] = T{};
        gapAt_ += n;
        gapLen_ -= n;
    }
    // `v` by value: it may be one of this vector's elements, which inserting can move.
    void insert(std::size_t at, std::size_t n, T v) {
        insert(at, n);
        for (std::size_t i = 0; i < n; ++i) (*this)[std::min(at, size() - n) + i] = v;
    }
    // Erases [at, at + n) (clamped).
    void erase(std::size_t at, std::size_t n) {
        at = std::min(at, size());
        n = std::min(n, size() - at);
        if (n == 0) return;
        if (at + n <= gapAt_ && at < gapAt_ - (at + n)) {
            // Before the gap and nearer the front: the at elements before the range move up by n
            // (releasing what the range held) and the head grows by n.
            const auto b = data_.begin() + static_cast<std::ptrdiff_t>(head_);
            std::move_backward(b, b + static_cast<std::ptrdiff_t>(at), b + static_cast<std::ptrdiff_t>(at + n));
            count(at);
            for (std::size_t i = head_; i < head_ + n; ++i) data_[i] = T{};
            head_ += n;
            gapAt_ -= n;
            return;
        }
        moveGap(at + n);
        for (std::size_t i = at; i < at + n; ++i) data_[head_ + i] = T{};  // release what they hold
        gapAt_ = at;
        gapLen_ += n;
    }
    void setCounter(std::uint64_t* counter) { counter_ = counter; }

private:
    void count(std::size_t n) {
        if (counter_) *counter_ += n;
    }
    // Puts the gap's start at logical index at.
    void moveGap(std::size_t at) {
        // Without a gap there is nothing to move (moving would assign elements to themselves,
        // which empties a std::vector or std::string).
        if (gapLen_ == 0) {
            gapAt_ = at;
            return;
        }
        const auto b = data_.begin() + static_cast<std::ptrdiff_t>(head_);
        if (at < gapAt_) {
            std::move_backward(b + static_cast<std::ptrdiff_t>(at), b + static_cast<std::ptrdiff_t>(gapAt_),
                               b + static_cast<std::ptrdiff_t>(gapAt_ + gapLen_));
            count(gapAt_ - at);
        } else if (at > gapAt_) {
            std::move(b + static_cast<std::ptrdiff_t>(gapAt_ + gapLen_), b + static_cast<std::ptrdiff_t>(at + gapLen_),
                      b + static_cast<std::ptrdiff_t>(gapAt_));
            count(at - gapAt_);
        }
        gapAt_ = at;
    }
    // Room for n more: a new buffer (no head) with a gap of n plus half the size (amortised
    // growth).
    void grow(std::size_t n) {
        const std::size_t len = size(), gap = n + len / 2 + 16;
        std::vector<T> next(len + gap);
        for (std::size_t i = 0; i < gapAt_; ++i) next[i] = std::move(data_[head_ + i]);
        for (std::size_t i = gapAt_; i < len; ++i) next[i + gap] = std::move(data_[head_ + i + gapLen_]);
        count(len);
        data_ = std::move(next);
        head_ = 0;
        gapLen_ = gap;
    }

    std::vector<T> data_;
    std::size_t head_ = 0;  // dead slots before the first element
    std::size_t gapAt_ = 0, gapLen_ = 0;
    std::uint64_t* counter_ = nullptr;
};

// The capacity classes of a line's block of spans in a SpanStore: 1, 2, 3, 4, 6, 8, 12, 16, then
// x1.5 rounded up, ending at TextEdit::kMaxSpansPerLine.
inline constexpr std::size_t kSpanClassCount = [] {
    std::size_t n = 8;
    for (std::size_t c = 16; c < TextEdit::kMaxSpansPerLine; ++n)
        c = std::min<std::size_t>(c + (c + 1) / 2, TextEdit::kMaxSpansPerLine);
    return n;
}();
inline constexpr std::array<std::uint16_t, kSpanClassCount> kSpanCapacities = [] {
    std::array<std::uint16_t, kSpanClassCount> a{1, 2, 3, 4, 6, 8, 12, 16};
    for (std::size_t i = 8; i < kSpanClassCount; ++i)
        a[i] = static_cast<std::uint16_t>(
            std::min<std::size_t>(a[i - 1] + (a[i - 1] + 1u) / 2, TextEdit::kMaxSpansPerLine));
    return a;
}();
static_assert(kSpanCapacities.back() == TextEdit::kMaxSpansPerLine);

// One span layer's spans: a SpanRef slot per line in a GapVector (moved as lines are added or
// removed, and counted like every per-line table) into one pool of spans for the layer. A line's
// spans are a block of the pool whose capacity is a class of kSpanCapacities; the block is reused
// in place while the line's spans fit it, and a freed block waits on its class's free list (the
// next free block's offset is kept in its first span's begin, so the lists cost nothing). The
// pool grows to max(needed, size + size / 8 + 64) spans. compactIfSparse rebuilds it, every
// block at its count's class, into a new vector of that size plus 1/8 once more than half of it
// is unused (and at least one span per 8 lines, so the pass over the lines is paid for by the
// spans freed since the last), and releases it once no line holds spans.
class SpanStore {
public:
    std::size_t size() const { return lines_.size(); }
    bool empty() const { return lines_.empty(); }
    // n lines without spans (everything released first).
    void reset(std::size_t n) {
        release();
        lines_.reset(n);
    }
    // No lines, and every buffer released.
    void release();
    std::span<const TextSpan> line(std::size_t i) const {
        const SpanRef r = lines_[i];
        if (r.count == 0) return {};
        return {pool_.data() + r.offset, r.count};
    }
    // Replaces line i's spans with the first TextEdit::kMaxSpansPerLine of `spans` (which must
    // not point into this store).
    void set(std::size_t i, std::span<const TextSpan> spans);
    void clearLine(std::size_t i) { freeBlock(lines_[i]); }
    // n lines without spans before line at.
    void insertLines(std::size_t at, std::size_t n) { lines_.insert(at, n); }
    // Erases the lines [at, at + n) (clamped) with their spans.
    void eraseLines(std::size_t at, std::size_t n);
    // Compacts or releases the pool as described above; called after each whole operation.
    void compactIfSparse();
    // The pool's capacity plus the per-line slots, in bytes.
    std::size_t memoryBytes() const {
        return pool_.capacity() * sizeof(TextSpan) + lines_.capacity() * sizeof(SpanRef);
    }
    // `moved` counts the slots moved as lines are added or removed, `compactions` each pass that
    // rebuilds the pool.
    void setCounters(std::uint64_t* moved, std::uint64_t* compactions) {
        lines_.setCounter(moved);
        compactions_ = compactions;
    }

private:
    // A line's block: count spans at pool_[offset], with room for capacity (0: no block).
    struct SpanRef {
        std::uint32_t offset = 0;
        std::uint16_t count = 0, capacity = 0;
    };
    static_assert(sizeof(SpanRef) == 8);
    static constexpr std::uint32_t kNoBlock = 0xFFFFFFFFu;
    static constexpr std::array<std::uint32_t, kSpanClassCount> emptyHeads() {
        std::array<std::uint32_t, kSpanClassCount> a{};
        a.fill(kNoBlock);
        return a;
    }
    // Puts r's block on its class's free list and empties r.
    void freeBlock(SpanRef& r);
    // A block with room for n spans (1 <= n <= kMaxSpansPerLine), count 0; capacity 0 when the
    // pool's 32-bit offsets are exhausted.
    SpanRef allocate(std::size_t n);

    GapVector<SpanRef> lines_;
    std::vector<TextSpan> pool_;
    std::array<std::uint32_t, kSpanClassCount> freeHeads_ = emptyHeads();
    std::size_t live_ = 0;  // the spans the lines hold
    std::uint64_t* compactions_ = nullptr;
};

// Each line's visual row count (0 for a hidden line), with prefix sums in a Fenwick tree.
// setRows is O(log n) (O(1) while the sums are stale). Lines appended at the end, and lines
// erased near the front (a capped log), keep the sums: appended lines extend the tree, and erased
// front lines become a dead prefix of the tree (its row sum subtracted from every query) until it
// outgrows the live lines. Other insertLines and eraseLines move the gap of a GapVector and mark
// the sums stale; the next query rebuilds them in one linear pass, so a batch of line inserts and
// removes costs one rebuild.
class RowMap {
public:
    void reset(std::size_t lines, std::uint32_t rowsEach);
    // Every line's rows at once (one linear pass).
    void assign(std::vector<std::uint32_t> rows);
    void setRows(std::size_t line, std::uint32_t rows);
    void insertLines(std::size_t at, std::size_t n, std::uint32_t rows);
    void eraseLines(std::size_t at, std::size_t n);
    std::uint32_t rows(std::size_t line) const { return line < rows_.size() ? rows_[line] : 0; }
    // The rows of every line before `line`.
    std::size_t firstRow(std::size_t line) const;
    std::size_t totalRows() const { return total_; }
    std::size_t lineCount() const { return rows_.size(); }
    // The line holding visual row `row` and the row's index within it (hidden lines skipped).
    // A row past the end gives the last row of the last line with rows ({0, 0} when none has).
    std::pair<std::size_t, std::size_t> lineAtRow(std::size_t row) const;
    // Where to count the entries moved and the prefix sums rebuilt (TextEditStats::
    // lineEntriesMoved); may be null.
    void setCounter(std::uint64_t* counter) {
        counter_ = counter;
        rows_.setCounter(counter);
    }

private:
    // Erased lines this near the front keep the sums (the lines before them move up in the tree).
    static constexpr std::size_t kFrontErase = 64;
    // Rebuilds the prefix sums when stale.
    void sync() const;
    // The sum of the tree's first k entries (dead ones included).
    std::size_t prefix(std::size_t k) const;
    // Adds delta to the tree's entry k (0-based).
    void add(std::size_t k, std::int64_t delta);
    GapVector<std::uint32_t> rows_;
    // 1-based Fenwick tree over the dead entries, then rows_; valid while !stale_.
    mutable std::vector<std::size_t> tree_;
    mutable std::size_t dead_ = 0, deadRows_ = 0;  // the dead entries and their rows
    mutable bool stale_ = false;
    std::size_t total_ = 0;
    std::uint64_t* counter_ = nullptr;
};

// A run of a line's bytes [begin, end) that a span sets in face `family` (an index into
// TextEdit::Impl::spanFamilies: a family, weight and italic; never 0).
struct FamilyRun {
    std::uint32_t begin = 0, end = 0;
    std::uint16_t family = 0;
    friend bool operator==(const FamilyRun&, const FamilyRun&) = default;
};

// The look spans give a run of a line's bytes [begin, end) (fields from the winning spans;
// family 0: the TextEdit's own).
struct StyleRun {
    std::uint32_t begin = 0, end = 0;
    std::optional<Color> foreground, background;
    std::uint16_t family = 0;
};

// The codes of the direction marks (isBidiControl), as TextEdit::setDirectionMarksShown shows them.
inline constexpr std::array<std::string_view, 12> kMarkCodes{"061C", "200E", "200F", "202A", "202B", "202C",
                                                             "202D", "202E", "2066", "2067", "2068", "2069"};

// One measured piece of a line: at most TextEdit::kChunkBytes bytes, a single tab or a single shown
// direction mark (`mark`: its stops are its box's edges, and its run is TextEdit::Impl::markLabels'). `stops`
// are its own FontProvider::caretStops (bytes and x from the chunk's start; a tab's are set when
// its row is placed: it advances from the row's start). flags[k] describes the cluster that
// starts at stop k: kBlank (detail::isBlank: it may hang past the row's edge), kBreak (a row may
// start at it, detail::lineBreaks) and kJoined (it continues the character before it, so no row ever
// starts at it). `hash` (of its bytes, its family and its direction) lets an
// edited line keep the chunks whose bytes did not change. In a mixed line (LineLayout::mixed) a chunk has one
// level: it is measured and shaped as a piece of one direction (TextOptions::singleRun), so its stops only
// rise, or only fall when `rtl`. `family` is the span font family it is
// measured and shaped in (0: the TextEdit's own; see FamilyRun).
// The breaks also depend on `entry`, what the rules remember of the line before the chunk, and on the
// bytes up to reach() after it: only while those are the same too are they kept.
struct Chunk {
    static constexpr std::uint8_t kBlank = 1, kBreak = 2, kJoined = 4;
    std::size_t begin = 0, end = 0;
    std::uint64_t hash = 0;
    std::uint16_t family = 0;
    std::vector<CaretStop> stops;
    std::vector<std::uint8_t> flags;
    float width = 0;  // the widest stop's x
    float minX = 0;   // the narrowest stop's x
    LineBreakState entry, exit;  // before and after its bytes
    bool breakAfter = false;     // a row may start at `end`
    bool midCharacter = false;   // it starts inside a character too long for one chunk
    bool tab = false;
    bool rtl = false;            // its level is odd
    std::uint8_t mark = 0;       // a shown direction mark, alone in the chunk: its index in kMarkCodes plus 1

    std::size_t reach() const { return exit.wordBytes > 0 ? kMaxWordBytes : kLineBreakReach; }
};

// One shaped piece of a line on one row: the part of chunk `chunk` between its stops `first`
// and `last` (inclusive). `begin`/`end` are byte offsets in the line; `x` is where it starts on
// its row, and a stop's x in it is the chunk's x minus `base` (the smallest x among its stops).
// `run` is shaped when the segment is first painted (null before, and always for a tab or a shown mark), under
// the provider's `atlasGeneration`.
//
// In a mixed line a segment also has one direction on screen, `rtl`: its chunk's, but for blanks at a row's
// end or before a tab, which stand in the paragraph's (UAX #9, L1). Its box is [x, x + width) with the letter
// spacing that belongs to it, so that a row's boxes touch: `inset` of it before the text in reading order.
// `glyphX` is where the run starts in the box.
struct Segment {
    std::size_t begin = 0, end = 0;
    float x = 0;
    std::uint32_t row = 0;
    std::uint32_t chunk = 0, first = 0, last = 0;
    float base = 0;
    float width = 0;  // the widest stop's x, from base
    std::shared_ptr<const GlyphRun> run;
    std::uint64_t atlasGeneration = 0;
    bool tab = false;
    bool mixed = false, rtl = false;
    float inset = 0, glyphX = 0;
};

// A caret's side (TextEdit::Impl::trailing): CaretPlace::after, told apart by what may set it. On a plain
// line a caret at a row's break is at the start of the later row, or with kRowEnd at the end of the earlier
// one. On a mixed line kRowEnd and kAfter are the same: at the far edge of the cluster that ends there.
// kAfter says nothing on a plain line, so an edit can set it before the line is laid out.
inline constexpr std::uint8_t kBefore = 0, kRowEnd = 1, kAfter = 2;

// A laid-out line: its chunks, and their segments in byte order (rows ascending), its row
// count and its widest row.
struct LineLayout {
    static constexpr std::size_t kClean = std::numeric_limits<std::size_t>::max();
    std::vector<Chunk> chunks;
    std::vector<Segment> segments;
    // The line's directions; no runs for a plain line (see mixed).
    BidiParagraph bidi;
    // A mixed line's segments row by row in the order they are shown, left to right: a row's are at the
    // places its segments have in `segments`. Empty for a plain line, whose segments are shown in byte order.
    std::vector<std::uint32_t> visual;
    // Per row: the end of the bytes wrapping read to place it (the overflowing cluster's end, or
    // SIZE_MAX when it read to the line's end), and the widest row so far. A re-layout keeps the rows that read only
    // unchanged chunks. `hang`: how much of a row is blanks at its end that hang past the edge where the
    // rows start, when the row reads against it (rowHang). All of them; on the line's last row, of a line read
    // from the left, those past the wrap width. A row read from the right has blanks past the wrap width left of
    // its x 0, not counted here.
    struct RowInfo {
        std::size_t scanEnd = 0;
        float widest = 0;
        float hang = 0;
    };
    std::vector<RowInfo> rowInfo;
    std::uint32_t rows = 1;
    float width = 0;
    // The row width the segments were made for (infinity: not wrapped).
    float wrapWidth = std::numeric_limits<float>::infinity();
    std::uint64_t lastUsed = 0;  // the paint or placement stamp that last touched it
    // The first column an edit changed since the layout was made (kClean: unchanged). The line
    // is laid out again at its next use, keeping the chunks whose bytes are unchanged.
    std::size_t dirtyFrom = kClean;
    // Whether an edit since then may have made a plain line mixed: only new text, or another line joined to it, can.
    bool mayMix = false;

    // Up to where an edited line's text is known to need no direction work.
    std::size_t plainTo() const { return mixed() ? 0 : mayMix ? dirtyFrom : kClean; }
    // Whether the line holds right-to-left text or direction marks, or reads right to left: where its text
    // stands is not where its bytes are. Every other line is plain.
    bool mixed() const { return !bidi.runs.empty(); }
    // Whether its paragraph reads right to left (also of an empty line).
    bool rtl() const { return bidi.base == 1; }
    // The i-th segment as shown, counted through all rows.
    const Segment& shown(std::size_t i) const { return segments[mixed() ? visual[i] : i]; }
    Segment& shown(std::size_t i) { return segments[mixed() ? visual[i] : i]; }
};

// A segment's shaped run kept across a re-layout of its line: keyed by its chunk's hash, its
// stops' bytes in that chunk and its direction.
struct SavedRun {
    std::uint64_t hash = 0;
    std::uint32_t a = 0, b = 0;
    bool rtl = false;
    std::shared_ptr<const GlyphRun> run;
    std::uint64_t atlasGeneration = 0;
};
using RunCache = std::unordered_map<std::uint64_t, SavedRun>;

}  // namespace wb::detail

namespace wb {

struct TextEdit::Impl {
    static constexpr float kUnset = std::numeric_limits<float>::quiet_NaN();

    explicit Impl(TextEdit& owner) : self(owner) {
        rows.setCounter(&stats.lineEntriesMoved);
        layouts.setCounter(&stats.lineEntriesMoved);
        estimated.setCounter(&stats.lineEntriesMoved);
        lineBytes.setCounter(&stats.lineEntriesMoved);
    }

    TextEdit& self;
    std::shared_ptr<TextDocument> doc;
    ScopedConnection adjustConn, resetConn;

    // Selections (sorted, never overlapping, at least one) with each one's sticky x (NaN: none), an
    // across() place.
    std::vector<TextSelection> sels{TextSelection{}};
    std::vector<float> sticky{kUnset};
    // The side of its byte each selection's caret stands on (detail::kBefore, kRowEnd, kAfter). kRowEnd: at
    // a wrapped row's break byte but drawn (and moving) at the end of the earlier row (End, a click past a
    // row's end, Up/Down to a row's end); every other move or edit clears it. kAfter: where the direction
    // changes, with the text before the caret (a move, a click, typing).
    std::vector<std::uint8_t> trailing{detail::kBefore};
    // What a moveCarets callback sets for the caret it returns.
    std::uint8_t nextTrailing = detail::kBefore;
    std::size_t primary = 0;
    // True while this view applies its own edit (a caret at the insertion point moves past it).
    bool editing = false;
    // While this view's own edit runs (edit(), undo, redo), its changes are queued here instead of
    // moving every selection per change (n carets on one line would cost n * n), and applied to
    // the selections in one pass (flushSels) when the call returns, or earlier when anything reads
    // them (a document handler calling this view). Each change is in the coordinates of the
    // selections as they are: one applyEdits emits from the last change to the first.
    bool batchSels = false;
    struct SelChange {
        TextRange before;
        TextPosition afterEnd;
        bool after = false;  // a caret at its insertion point moves past the text (`editing`)
    };
    std::vector<SelChange> selQueue;

    // What this view's own edit (while batchSels) did, for the sides its carets take after it
    // (sidesAfterEdit). The changes come from the last to the first; one out of that order starts anew.
    struct EditTrace {
        static constexpr std::size_t kNoRow = static_cast<std::size_t>(-1);
        TextPosition start, end, afterEnd;  // the replaced range, and where the new text ends
        std::size_t row = kNoRow;           // the row in removedRows it removed `span` from
        detail::ByteSpan span;
    };
    std::vector<EditTrace> editTrace;
    // A row of a mixed line before the edit: its stops from its first byte and its left edge on, and as
    // much of its text as was removed. Nothing is known of it once text came in (`changed`).
    struct RemovedRow {
        const detail::LineLayout* line = nullptr;
        std::uint32_t row = 0;
        bool changed = false;
        std::vector<CaretStop> stops;
        std::string text;
    };
    std::vector<RemovedRow> removedRows;
    // Notes a change before the layouts follow it.
    void traceEdit(const TextChange& c);
    // Sets each caret's side after an edit: with the text that came in before it, or where the removed text
    // would show, typed again; else as it was in `before` (empty: kBefore).
    void sidesAfterEdit(std::span<const std::uint8_t> before);
    // Before text is removed from `line`: lays it out if it is mixed.
    void prepareRemoval(std::size_t line);

    bool readOnly = false;
    // The edit gate's rules (TextEdit::setMaxLength, setInputFilter, setValidator).
    std::size_t maxLength = 0;
    std::function<bool(char32_t)> inputFilter;
    std::function<bool(std::string_view)> validator;
    // An input edit the gate refused or cut down: rejected is owed at the event's end.
    bool rejectedPending = false;
    // The document's cluster count as of (clusterDoc, clusterRevision) (0: none yet), measured
    // with clusterProvider at its fontsGeneration clusterFonts.
    std::uint64_t clusterDoc = 0, clusterRevision = 0;
    const FontProvider* clusterProvider = nullptr;
    std::uint64_t clusterFonts = 0;
    std::size_t clusterTotal = 0;
    bool indentSpaces = false;
    int indentWidth = 4;
    bool tabMovesFocus = false;
    std::size_t lineLimit = 0;
    // The phone keyboard's options (TextEdit::textInputOptions), and whether the app set the two
    // that a CodeEditor changes.
    TextInputOptions keyboard;
    bool autocorrectSet = false;
    bool capitalizationSet = false;
    bool enterSubmits = false;
    // Enter submitted in the current event; submitted is emitted at its end.
    bool submitPending = false;
    // An edit by input or a public edit call happened; edited is emitted at the end of it.
    bool editedPending = false;
    // The direction of the last plain stop deletion (-1 Backspace, 1 Delete, 0 none): a change
    // of direction starts a new undo step.
    int lastDeleteDir = 0;
    std::string placeholder;
    std::size_t minLines = 3, maxLines = 3;
    WrapMode wrap = WrapMode::Off;
    int tabWidth = 4;
    TextDirection direction = TextDirection::Auto;
    bool marksShown = false;  // setDirectionMarksShown

    // ---- layout (text_edit_layout.cpp) ----
    detail::RowMap rows;
    detail::GapVector<std::unique_ptr<detail::LineLayout>> layouts;  // one slot per line
    std::size_t laidOut = 0;                                   // non-null slots
    std::uint64_t stamp = 0;
    float maxWidth = 0;      // the widest line laid out since setText (wrapping off)
    bool widthGrew = false;  // placeContent found a line wider than the content
    // A reveal for the next arrange: a position (with its affinity), or the caret inside the
    // preedit.
    struct Reveal {
        TextPosition pos;
        std::uint8_t trailing = detail::kBefore;
        bool preedit = false;
        RevealAlign align = RevealAlign::Nearest;
        bool animate = false;  // revealPosition's: smooth scrolling may animate it
        // Where the text that was just put in before pos starts: shown too (showTyped).
        std::optional<TextPosition> typedFrom = std::nullopt;
    };
    std::optional<Reveal> reveal;
    // Wrapping: whether the row map holds wrapped counts, and the text box width they are for.
    bool wrapOn = false;
    float keyWrap = kUnset;
    // Per line: its row count is an estimate (refined kWrapBatchLines per update on a 0-delay
    // timer, or measured when shown).
    detail::GapVector<std::uint8_t> estimated;
    // While wrapping: every line's length in bytes (what estimates are made from), so a width or
    // font change re-estimates without asking the document for each line. Empty otherwise.
    detail::GapVector<std::uint32_t> lineBytes;
    std::size_t estimatedCount = 0, refineNext = 0;
    TimerId refineTimer = TimerId::Invalid;
    std::shared_ptr<int> alive = std::make_shared<int>(0);  // the refine timer's liveness token
    // Scroll anchoring: the first visible row's start (line and column) and the offset's distance
    // from it, captured before the first row-count change since the last arrange; the next
    // arrange puts that position back at the same y (plus any user scroll since, baseY).
    struct Anchor {
        TextPosition pos;
        float dy = 0, baseY = 0;
    };
    std::optional<Anchor> anchor;
    bool placed = false;      // arranged at least once (the offset means something)
    float placedWidth = 0;    // the text box's width in the last arrange
    // The primary caret's line in the last arrange, not wrapped (keepAcross).
    struct PlacedLine {
        std::size_t line = 0;
        bool fromRight = false;    // the paragraph's direction
        float end = 0, caret = 0;  // across() places: farEnd, and the caret's box
    };
    std::optional<PlacedLine> placedLine;
    bool arranging = false;   // inside prepareArrange (no invalidateLayout)
    bool rowsChanged = false; // a row count changed (prepareArrange's passes)
    bool rowsPending = false; // placeContent met a line whose rows are not the map's
    bool measureStale = false;  // measure() depends on rows that changed in an arrange
    TextEditStats stats;
    // Accessibility (TextEdit::describeAccessibility, const: reached through impl_): the document's
    // text as of the document `accessDoc` (its id; 0: none yet) at `accessRevision`, copied again
    // only when either differs, and how many times it was copied (TestAccess).
    std::string accessValue;
    std::uint64_t accessDoc = 0, accessRevision = 0;
    std::uint64_t accessStamp = 0;  // accessValue's AccessInfo::valueRevision (0: not copied yet)
    std::size_t accessCopies = 0;
    // What the layouts were made with; a difference drops them all.
    const FontProvider* keyProvider = nullptr;
    std::uint64_t keyFonts = 0;
    std::uint64_t keyWords = 0;  // its wordBreakerGeneration()
    bool keyKorean = false;      // Context::keepKoreanWords()
    std::string keyFamily;
    int keyWeight = 400;
    bool keyItalic = false;
    float keySpacing = 0, keyLineHeight = 0;  // the style's letter spacing and line height, cleaned
    float keySize = 0, keyScale = 0;
    int keyTab = 0;
    TextDirection keyDirection = TextDirection::Auto;
    bool keyMarks = false;
    float spaceAdvance = -1;  // lazily measured; < 0: not yet
    float spacingGap = kUnset;  // the letter spacing as the provider applies it (NaN: not yet measured)
    // The boxes of shown direction marks, by their index in kMarkCodes: the width they take in a line (NaN: not
    // yet measured) and the code, shaped when first painted.
    struct MarkLabel {
        float width = kUnset;
        std::shared_ptr<const GlyphRun> run;
        std::uint64_t atlasGeneration = 0;
    };
    std::array<MarkLabel, detail::kMarkCodes.size()> markLabels;
    std::optional<bool> directionKnown;  // whether the provider tells directions (unset: not yet asked)
    std::string lineBuf;      // scratch
    // A window of one line's bytes for word movement, Home and double clicks, so they never copy a
    // whole (possibly megabyte) line. Dropped by every document change.
    struct LineWindow {
        static constexpr std::size_t kHalf = 2048;
        std::size_t line = static_cast<std::size_t>(-1), base = 0;
        std::string text;
        bool toEnd = false;  // the window reaches the line's end
    };
    LineWindow window;

    // ---- input state (text_edit.cpp) ----
    TimerId blinkTimer = TimerId::Invalid;
    bool caretOn = true;
    bool dragging = false;
    PointerType dragType = PointerType::Mouse;
    std::uint64_t dragId = 0;
    Vec2 dragPos{};
    // What the press selected: 0 a caret (the drag extends by stops), 1 a word, 2 a line (the
    // drag extends by that unit from dragOrigin).
    int dragUnit = 0;
    TextSelection dragOrigin;
    // An Alt press adds its selection: the selections it keeps (empty otherwise), with their
    // caret affinity.
    std::vector<TextSelection> dragBase;
    std::vector<std::uint8_t> dragBaseTrailing;
    // dragTo's scratch: dragBase with the dragged selection, and their affinities.
    std::vector<TextSelection> dragAll;
    std::vector<std::uint8_t> dragAllTrailing;
    // The selections before an outer event (runEvent and TextEdit::handleEvent; nested events,
    // eventDepth > 0, never touch it), reused so an event allocates nothing.
    std::vector<TextSelection> eventSelsBefore;
    // A column drag (Alt+Shift or the middle button): the press's line, row in it and x (from
    // the rows' origin).
    bool dragColumn = false;
    // Text drag and drop (text_drag.hpp): the press and the drag of the primary selection, the
    // dragged range and its document while that drag runs, the drop caret and the switch.
    detail::TextDragState textDrag;
    TextRange dragRange;
    std::weak_ptr<TextDocument> dragDoc;
    std::optional<TextPosition> dropAt;
    std::uint8_t dropSide = detail::kBefore;
    bool dropEnabled = true;
    // Starts the drag of the primary selection from the armed press (false: the session refused).
    bool startTextDrag(const PointerEvent& p);
    // A Move of this editor's drag to another widget: deletes the dragged range as one input edit
    // (nothing when the document changed meanwhile).
    void dragMovedOut();
    // Drops, inside an input event: `text` inserted at `at`, or the dragged range moved there.
    bool dropInsert(TextPosition at, std::string text);
    bool dropMove(TextPosition at);
    void clearDropCaret();
    std::size_t colLine = 0;
    std::uint32_t colSub = 0;
    float colX = 0;  // an across() place
    TimerId autoTimer = TimerId::Invalid;
    double autoLast = 0;
    bool tapPending = false, tapPanned = false;
    PointerType tapType = PointerType::Touch;
    std::uint64_t tapId = 0;
    bool overBar = false;  // the mouse hovers a scrollbar (Arrow cursor)

    // What this view last put on the clipboard, piece by piece in document order: each caret
    // line once (with its break; selections inside it absorbed), each other selection (merged
    // where they overlap). wholeLine marks a piece made of whole lines that a caret took; group
    // numbers the runs of pieces whose ranges touch (a cut leaves one caret per group). A paste
    // of that same text puts one piece at each selection when there are as many, else one group
    // at each when there are as many groups.
    struct Copied {
        std::string text;
        std::vector<std::string> pieces;
        std::vector<std::uint8_t> wholeLine;
        std::vector<std::size_t> group;
    };
    // The document ranges copy and cut take (see Copied): `lastLine` when the range ends with the
    // last line that a caret took (its piece gets a '\n' the document does not have).
    struct CopyRange {
        TextRange range;
        bool caret = false, lastLine = false, whole = false;
    };
    // Fills `out` (its capacity kept).
    void copyRanges(std::vector<CopyRange>& out) const;
    Copied copied;
    // copyRanges' and collectCopy's scratch (capacity kept: a steady-state copy allocates
    // nothing): the unmerged ranges, the merged ones, a line's text.
    mutable std::vector<CopyRange> copyScratch, copyList;
    mutable std::string copyLineBuf;
    // The selections the last Primary+D left, and whether it matches whole words (it started
    // from a word); any other change of the selections ends the run.
    std::vector<TextSelection> occurrenceSels;
    bool occurrenceWhole = false;

    // ---- IME composition (text_edit.cpp; drawn by text_edit_layout.cpp) ----
    std::string preedit;            // empty: not composing
    std::size_t preeditCursor = 0;  // the caret in it, a byte offset
    // An empty TextEditingEvent ended a composition (imeEnded, set by that event), so a
    // TextInputEvent in the next event is its commit (imeJustEnded, set for that event).
    bool imeEnded = false, imeJustEnded = false;
    // The primary selection's start line as shown while composing, and its layout (built on use).
    std::string composeText;
    std::unique_ptr<detail::LineLayout> composeLine;

    // ---- document (text_edit.cpp) ----
    void attach(std::shared_ptr<TextDocument> d);
    void onAdjusting(const TextChange& c);
    // Moves the selections through one change (those on its lines one by one, the later ones by
    // its line delta) and merges around it.
    void mapSelections(const TextChange& c);
    void onReset();
    // Collapses to {0, 0}, ends a drag, drops every layout.
    void resetView();

    // ---- selections (text_edit.cpp) ----
    // Applies the queued changes (selQueue) to the selections: each position mapped once, then one
    // merge pass.
    void flushSels();
    // Clamps, sorts and merges sels (with sticky and trailing), keeping `primary` on its
    // selection.
    void normalize();
    // Merges overlapping (or touching non-empty, or identical) neighbours among sels[from, to)
    // (sorted and valid) in one linear pass, keeping `primary` on its selection.
    void mergeSorted(std::size_t from = 0, std::size_t to = static_cast<std::size_t>(-1));
    // Replaces the selections (abandoning a composition, ending the undo run unless `keepRun`);
    // `trail` is each one's caret side (one it leaves out: endSide).
    void setAll(std::vector<TextSelection> s, std::size_t prim, std::vector<std::uint8_t> trail = {},
                bool keepRun = false);
    // setAll with one selection, reusing the vectors' capacity (no allocation in steady state).
    void setOne(TextSelection s, std::optional<std::uint8_t> trail = std::nullopt, bool keepRun = false);
    // The caret's side where nothing says it: a selection's later end stands with the selected text before it.
    static std::uint8_t endSide(const TextSelection& s) { return s.caret > s.anchor ? detail::kAfter : detail::kBefore; }
    // One side for each selection: endSide for those `trailing` does not reach.
    void fillSides();
    // setAll from views (copied into the vectors' capacity); the views must not alias sels or
    // trailing.
    void setAllFrom(std::span<const TextSelection> s, std::size_t prim, std::span<const std::uint8_t> trail);
    // Applies a caret move to every selection (keeping the anchors when extending), then
    // normalizes, ends the undo run, restarts the blink and (revealCaret) reveals the primary caret.
    template <class F>
    void moveCarets(F&& to, bool extend, bool keepSticky = false, bool revealAfter = true);
    void vertical(long long rowsBy, bool extend);
    // PageDown (dir 1) or PageUp (-1): vertical by the text box's whole rows less one (at least 1).
    void pageCarets(int dir, bool extend);
    // The code point starting at byte b (a code-point boundary) of `line`, through `window`.
    char32_t codePointAt(std::size_t line, std::size_t b);
    // One caret stop left or right of p, crossing line ends.
    TextPosition stepLeft(TextPosition p);
    TextPosition stepRight(TextPosition p);
    TextPosition wordLeft(TextPosition p);
    TextPosition wordRight(TextPosition p);
    TextPosition home(TextPosition p);
    // Where Left or Right (`word`: with Primary) takes selection i's caret, setting nextTrailing: by the text
    // on a plain line, on a mixed one over what is shown there. At a row's edge it goes on in the next row
    // when the paragraph ends on that side, else in the one before; each press crosses one cluster (or word)
    // or one line break.
    TextPosition stepOver(std::size_t i, bool right, bool word);
    // Where Left or Right collapses selection i to: its start or end, on a mixed line its edge on that side.
    // Over lines of both directions the caret's line says which end is on which side.
    TextPosition collapseTo(std::size_t i, bool right);
    // The start (forward) or the end of a line that a caret comes to over a line break, as shown.
    TextPosition enterLine(TextPosition p, bool forward);
    // Whether the word (or the blanks) that a word move crossed up to `to`, the row's edge, goes on in the
    // next row on the way.
    bool wordGoesOn(std::size_t line, std::uint32_t row, detail::CaretPlace to, bool right, bool forward);
    // Whether a line is plain (LineLayout::mixed), without laying it out.
    bool plainLine(std::size_t line);
    // One row's stops, as one row of caret_moves.hpp, bytes and x as in its line. The row asked for last is
    // kept, for many carets on it: forgotten by forgetRow.
    struct RowStops {
        const detail::LineLayout* line = nullptr;
        std::uint32_t row = 0;
        bool mixed = false;  // detail::isMixed
        std::vector<CaretStop> stops;
        std::size_t textLine = static_cast<std::size_t>(-1);
        std::string text;  // textLine's
    };
    RowStops rowScratch;
    const RowStops& rowStops(const detail::LineLayout& L, std::uint32_t row);
    // The whole text of a line, kept as the stops are.
    std::string_view rowText(std::size_t line);
    void forgetRow() {
        rowScratch.line = nullptr;
        rowScratch.textLine = static_cast<std::size_t>(-1);
    }
    TextSelection wordAt(TextPosition p);
    TextSelection lineAt(std::size_t line) const;
    // What copy and cut put on the clipboard (see Copied), written into `out` in place.
    void collectCopy(Copied& out) const;
    void endDrag();
    // Extends the drag's selection to `at` by the drag's unit (beside dragBase); by words, to the one at
    // `word`.
    void dragTo(TextPosition at, std::uint8_t side, TextPosition word);
    // Follows the pointer at a window point: dragTo, or columnTo in a column drag.
    void dragAt(Vec2 windowPoint);
    // A column selection from the press's row and x to the row and x of a window point: one
    // selection per visual row, the primary on the pointer's row.
    void columnTo(Vec2 windowPoint);
    // Shift+Alt+Up/Down: a caret on the row above (dir -1) or below (1) the outermost caret at
    // its sticky x.
    void addCaretVertical(int dir);
    // Primary+D (see TextEdit::addNextOccurrence). Returns whether the selections changed.
    bool addNextOccurrence();
    // The first occurrence of `needle` at or after `from`, wrapping to the document's start,
    // that overlaps no non-empty selection (whole words only when `wholeWord`).
    std::optional<TextRange> findOccurrence(std::string_view needle, TextPosition from, bool wholeWord);
    void armAutoScroll();
    void autoScrollStep();
    void restartBlink();
    void stopBlink();
    bool handleKey(const KeyEvent& k);
    bool handlePointer(const Event& e, const PointerEvent& p);
    bool handleText(const TextInputEvent& t);
    bool handleEditing(const TextEditingEvent& t);

    // ---- editing (text_edit.cpp) ----
    // Applies one replacement per selection (in selection order; overlapping ranges are joined)
    // as one recorded applyEdits. `collapse`: every selection becomes a caret after its inserted
    // text; otherwise the selections are mapped, an insertion at a selection's edge leaving it
    // before the text. `past` (empty: zeros) moves replacement i's collapsed caret that many
    // columns past its inserted text (a whole line pasted above a caret keeps its column).
    // Returns whether the document changed (then edited is pending).
    bool edit(std::vector<TextReplace> perSelection, EditMerge merge, bool collapse,
              std::vector<std::size_t> past = {});
    void typeText(std::string_view text, EditMerge merge);
    // The edit gate (input_gate.hpp) for the edits of an input event (eventDepth > 0; edits by
    // code pass untouched): may trim an edit's text; Refused and Trimmed owe rejected.
    // `structured` (TextEdit::applyEdits: plug-ins, formatters, completions) is atomic: never
    // filtered or trimmed (see detail::gateEdits).
    detail::GateResult gate(std::vector<TextReplace>& edits, bool structured = false);
    // The caret stops (byte offsets) of text that may span lines, as the font provider gives them
    // for the editor's own font line by line (code points where it breaks the contract): the
    // gate's clusters. Counts nothing in stats.
    std::vector<std::size_t> gateStops(std::string_view text);
    // The document's clusters as gateStops counts them, cached per document revision.
    std::size_t documentClusters();
    void deleteKey(bool back, bool word);
    void indent();
    void outdent();
    // The lines the selections touch, ascending (a selection ending at column 0 of a later line
    // does not touch that line).
    std::vector<std::size_t> touchedLines() const;
    bool cut();
    bool paste();
    bool undoRedo(bool redo);
    // Emits edited when an edit is pending.
    void flushEdited();
    // Ends the composition, telling the platform (a throw swallowed).
    void abandonComposition();
    // Ends the composition without telling the platform.
    void clearPreedit();

    // ---- input plug-ins and events (text_edit_plugins.cpp) ----
    struct PluginEntry {
        std::shared_ptr<TextEditPlugin> plugin;
        int priority = 0;
    };
    // In call order: descending priority, ties in the order added.
    std::vector<PluginEntry> plugins;
    // Nested input events (handleEvent, the public edit commands, find-bar and menu actions);
    // the outermost one ends the event.
    int eventDepth = 0;
    // The current event recorded an edit: every later one is recorded with EditMerge::Join.
    bool eventRecorded = false;
    // The current event's edited hooks ran (they run once per event).
    bool editedHooksRan = false;
    // textInput hooks running (typeText from one throws).
    int textInputDepth = 0;
    // Marks an input event (see eventDepth) for its lifetime; safe when the editor dies inside.
    struct EventScope {
        Impl& d;
        std::weak_ptr<int> token;
        bool outer;
        explicit EventScope(Impl& impl);
        ~EventScope();
        EventScope(const EventScope&) = delete;
        EventScope& operator=(const EventScope&) = delete;
    };
    // The merge an edit in progress is recorded with: Join after the event's first recorded edit;
    // otherwise `merge`, with Join (nothing of this event to join) as Never.
    EditMerge eventMerge(EditMerge merge) const;
    // After an edit was recorded: later edits of the event join it.
    void noteRecorded() {
        if (eventDepth > 0) eventRecorded = true;
    }
    // Whether the plug-in is added.
    bool hasPlugin(const TextEditPlugin& p) const;
    // Calls `call(plugin)` for each plug-in of a snapshot still added, in order, under a
    // DispatchGuard; returns true when one returned true (consumed) or the editor was destroyed
    // (then the caller must not touch it).
    template <class F>
    bool offer(F&& call);
    // The hooks (each returns false when the editor was destroyed).
    bool offerKey(const KeyEvent& k, bool& consumed);
    bool offerText(std::string_view text, bool& consumed);
    bool offerPress(const PointerEvent& p, TextPosition at, bool& consumed);
    // The edited hooks, once per event when it edited (outermost event only).
    bool editedHooks();
    // The selectionChanged hooks.
    bool selectionHooks();
    // Runs f as an input event of the editor (a public edit command, a find-bar or context-menu
    // action). The outermost one ends it: the edited hooks; with `signalSelection`, when the
    // selections changed, the selectionChanged hooks and signal; then edited, then submitted (an Enter
    // that submits). A nested one leaves that to the outer event.
    template <class F>
    void runEvent(bool signalSelection, F&& f);
    // Typed text (cleaned): the textInput hooks, then typing at every selection; `commit` makes
    // it an undo step of its own (an IME commit).
    void typed(const std::string& text, bool commit);
    // TextEdit::typeText's body.
    void typePublic(std::string_view text);

    // ---- styled ranges (text_edit_spans.cpp) ----
    struct SpanLayer {
        std::string name;
        int priority = 0;
        // One slot per document line, or none while the layer has never held spans.
        detail::SpanStore spans;
    };
    std::vector<SpanLayer> spanLayers;           // by id
    std::uint64_t spanGeneration = 0;            // clearAllSpans calls (TextEdit::spanGeneration)
    std::vector<std::uint16_t> layerOrder;       // indices by ascending precedence (priority, then index)
    std::vector<std::string> spanClasses{""};   // by class id; 0 is "no class"
    std::unordered_map<std::string, std::uint16_t> classIds;
    std::vector<std::optional<TextSpanStyle>> spanOverrides{std::nullopt};  // by class id
    // Each class's resolved look, for the theme object and generation it was resolved against.
    struct SpanLook {
        std::optional<Color> foreground, background;
        std::uint16_t family = 0;
    };
    std::vector<SpanLook> spanLooks;
    const Theme* lookTheme = nullptr;
    std::uint64_t lookGeneration = 0;
    bool looksValid = false;
    bool anyFamily = false;           // some class's look sets a family
    bool familiesStale = false;       // a layer's priority changed under family spans
    // A span class's face: each unset field is the TextEdit's own.
    struct SpanFace {
        std::string family;          // empty: the TextEdit's family
        std::optional<int> weight;   // clamped to [100, 900] when used
        std::optional<bool> italic;
        bool operator==(const SpanFace&) const = default;
    };
    // Interned faces (ids never change meaning, so an id compares as its face); 0: the TextEdit's
    // own face. Mutable: resolveSpans interns the faces that overlapping spans merge into. A deque,
    // so a face's family stays where it is (FontKeys view it) as faces are added.
    mutable std::deque<SpanFace> spanFamilies{SpanFace{}};
    // visibleLines() as last reported by visibleLinesChanged; `visibleForce` reports it again.
    std::pair<std::size_t, std::size_t> visibleReported{0, 0};
    bool visibleForce = false;
    // Re-resolves the looks when the theme changed (or a class or override did). Returns whether
    // a family of an existing class changed (the layouts are then stale).
    bool refreshLooks();
    // refreshLooks, marking the layouts stale (for the next syncKey) when a family changed.
    void ensureLooks();
    // The id of `face`, interned on first use (0 for the TextEdit's own face).
    std::uint16_t internFamily(const SpanFace& face) const;
    // The looks of line's spans across the layers, merged by precedence: runs that set at least
    // one field, sorted and disjoint. The faces merge field by field too: a run's face is each
    // covering span's family, weight and italic laid over the ones below where that span sets
    // them (italic over bold is bold italic), interned. `familyOnly` resolves only the families. Reads the looks as
    // last resolved (syncKey and the span calls refresh them), so painting and laying out change
    // nothing here.
    void resolveSpans(std::size_t line, std::vector<detail::StyleRun>& out, bool familyOnly) const;
    // The line's family runs (empty while no class sets a family).
    std::vector<detail::FamilyRun> lineFamilies(std::size_t line) const;
    // Lays a line out again at its next use (its spans' families changed).
    void relayoutLine(std::size_t line);
    // Moves every layer's spans through one document change.
    void mapSpans(const TextChange& c);
    // mapSpans' working copies (cleared per layer, capacity kept: a change allocates nothing).
    std::vector<TextSpan> spanScratchFirst, spanScratchLast, spanScratchTop, spanScratchBottom;
    // Drops every span (the document's reset, setDocument).
    void clearAllSpans();

    // ---- decorations (text_edit_decorations.cpp) ----
    struct DecorationLayer {
        std::string name;
        int priority = 0;
        std::vector<TextDecoration> items;  // sorted by start
        // The indices (ascending) of the items that span lines. The others meet only their start
        // line, so the items meeting line L are the multi-line ones before the first item
        // starting on L (scanned linearly: few), then the items from there (binary search).
        std::vector<std::size_t> multi;
    };
    std::vector<DecorationLayer> decoLayers;          // by id
    std::vector<std::uint16_t> decoOrder;             // indices by ascending precedence (priority, then index)
    // Each class's resolved look, for the theme object and generation it was resolved against.
    struct DecorationLook {
        Color background{0, 0, 0, 0}, foreground{0, 0, 0, 0}, border{0, 0, 0, 0};
        float borderWidth = 0, radius = 0;
    };
    std::unordered_map<std::string, DecorationLook> decoLooks;
    const Theme* decoTheme = nullptr;
    std::uint64_t decoGeneration = 0;
    // A decoration in view with its look (painting).
    struct ShownDecoration {
        const TextDecoration* d;
        const DecorationLook* look;
    };
    // A layer's decorations meeting the lines in view: the multi-line ones, and the single-line
    // ones sorted by start with the longest one's length (for culling by column).
    struct ShownLayer {
        std::vector<ShownDecoration> multi, single;
        std::size_t maxLength = 0;
    };
    // The class's look (resolved from the theme on first use, again after a theme change).
    const DecorationLook& decorationLook(const std::string& cls);
    // The index of a layer's first item starting on line `line` or later.
    static std::size_t firstStartingAt(const DecorationLayer& layer, std::size_t line);
    // Moves every layer's decorations through one document change.
    void mapDecorations(const TextChange& c);
    // Drops every decoration (the document's reset, setDocument).
    void clearAllDecorations();
    bool anyDecorations() const;
    // The decorations meeting lines [firstLine, lastLine], per layer in ascending precedence,
    // with their looks.
    void collectDecorations(std::size_t firstLine, std::size_t lastLine, std::vector<ShownLayer>& out);
    // Paints the decorations of `kind` among `shown` on one row (`sub` of `line`, laid out as L,
    // its top at y) that meet one of the shown columns [first, second] of `cols` (the row's columns in
    // view).
    void paintDecorations(Painter& p, std::span<const ShownLayer> shown, DecorationKind kind, std::size_t line,
                          const detail::LineLayout& L, std::uint32_t sub, float y,
                          std::span<const std::pair<std::size_t, std::size_t>> cols, std::vector<Rect>& scratch);
    // The rects of the columns [from, to) (as shown) on row `sub` of L at y, one per run of
    // touching segments, on a mixed line only of those in view (shownSegments); an empty range covers the
    // cluster at `from`, or 4 units at the line's end (on a mixed line, right of the row; in a
    // right-to-left layout left of every row).
    // `lineBreak` adds the line-break cell (one space advance past the line's last row), as the
    // selection shows it.
    void columnRects(const detail::LineLayout& L, std::uint32_t sub, std::size_t from, std::size_t to, float y,
                     std::vector<Rect>& out, bool lineBreak = false);
    // The shown columns of row `sub` of L whose clusters are in the text box (all of them on the
    // composing line; the row's end when no segment of the row is in view): one range, on a mixed line as
    // many as there are, ascending. Valid until the next call.
    std::span<const std::pair<std::size_t, std::size_t>> columnsInView(std::size_t line, const detail::LineLayout& L,
                                                                       std::uint32_t sub);
    std::vector<std::pair<std::size_t, std::size_t>> viewColumns;
    // The segments [first, last) of row `sub` as shown (LineLayout::shown) that painting has to look at: all
    // of a plain line's, a mixed line's in view, and a line height beside it.
    std::pair<std::size_t, std::size_t> shownSegments(const detail::LineLayout& L, std::uint32_t sub) const;

    // ---- gutters (text_edit_gutter.cpp) ----
    struct GutterEntry {
        std::size_t line = 0;
        GutterMarker marker;
    };
    // A marker column: its markers sorted by line, one per line.
    struct Gutter {
        std::string id;
        float width = 0;
        int order = 0;
        std::vector<GutterEntry> markers;
    };
    std::vector<Gutter> gutters;  // in the order added
    bool lineNumbers = false;
    // One column of the gutter as laid out: a marker column (`gutter` its index in gutters), the
    // line numbers (kLineNumbers) or the folding column (kFolding), x from the side where the gutter starts.
    struct GutterColumn {
        static constexpr std::size_t kLineNumbers = static_cast<std::size_t>(-1);
        static constexpr std::size_t kFolding = static_cast<std::size_t>(-2);
        std::size_t gutter = kLineNumbers;
        float x = 0, width = 0;
    };
    // The columns left to right (rebuilt on use: few).
    std::vector<GutterColumn> gutterColumns() const;
    // The advance of "0" in the TextEdit's font, cached for what it was measured with.
    mutable float digitAdvance = -1;
    mutable const FontProvider* digitProvider = nullptr;
    mutable std::uint64_t digitFonts = 0;
    mutable std::string digitFamily;
    mutable int digitWeight = 400;
    mutable bool digitItalic = false;
    mutable float digitSize = 0, digitScale = 0;
    float digitWidth() const;
    // The line numbers' column width (0 while they are off).
    float lineNumbersWidth() const;
    float gutterWidth() const;
    // The gutter's strip: between the padding and the text box, gutterWidth() wide, as high as the text box.
    Rect gutterBox() const;
    // The box of column `c` in the gutter `gb`, as high as it.
    Rect columnBox(const GutterColumn& c, Rect gb) const;
    // Each marker class's foreground, for the theme object and generation it was resolved against.
    std::unordered_map<std::string, Color> markerLooks;
    const Theme* markerTheme = nullptr;
    std::uint64_t markerGeneration = 0;
    Color markerColor(const std::string& cls);
    Gutter* findGutter(std::string_view id);
    const Gutter* findGutter(std::string_view id) const;
    bool anyMarkers() const;
    // Moves every column's markers through one document change.
    void mapMarkers(const TextChange& c);
    // Drops every marker (the document's reset, setDocument).
    void clearAllMarkers();
    // The gutter column and the line under a window point on a row (nullopt off the gutter or
    // below the last row). Needs the layouts sized.
    struct GutterHit {
        std::size_t column = 0;  // index into gutterColumns()
        std::size_t line = 0;
        Rect cell;               // the column's cell on the line's first row
    };
    std::optional<GutterHit> gutterAt(Vec2 windowPoint) const;
    // The id gutterPressed reports for a column.
    std::string columnId(const GutterColumn& c) const;
    // A press in the gutter waiting for gutterPressed at the end of the event.
    struct GutterPress {
        std::string id;
        std::size_t line = 0;
        PointerEvent event;
    };
    std::optional<GutterPress> gutterPress;
    bool overGutter = false;  // the mouse hovers the gutter (Arrow cursor)
    // A mouse or pen press at a gutter hit: the line numbers select (button 0), every column
    // queues gutterPressed.
    void pressGutter(const GutterHit& hit, const PointerEvent& p);
    // Paints the gutter's rows [first, last) (backgrounds, line numbers, markers).
    void paintGutter(Painter& p, std::size_t first, std::size_t last);
    std::optional<TooltipSpot> gutterTooltipAt(Vec2 windowPoint) const;

    // ---- folding (text_edit_folding.cpp) ----
    static constexpr std::size_t kNoFold = static_cast<std::size_t>(-1);
    // The regions sorted by start line (one per start line, nested or disjoint), each one's folded
    // flag, and its parent: the innermost region holding it (kNoFold at the top level). Every
    // region holding a line L with a start before L is the region starting last before L or one
    // of its ancestors, so the regions holding a line are found by walking parents.
    std::vector<FoldRegion> folds;
    std::vector<std::uint8_t> folded;
    std::vector<std::size_t> foldParent;
    bool foldMarkers = true;
    // Input folded or unfolded a region (foldsChanged at the end of the event).
    bool foldsInput = false;
    // A selection or an edit unfolded one (foldsChanged from the next afterLayout).
    bool foldsPending = false;
    // A run of lines [first, last] (inclusive).
    using LineSpan = std::pair<std::size_t, std::size_t>;
    // The index of the region starting on `line` (kNoFold when none does).
    std::size_t foldIndex(std::size_t line) const;
    // The index of the first region starting on `line` or later.
    std::size_t foldsFrom(std::size_t line) const;
    // Sorts the regions (start ascending, the outermost first on one start) and drops the
    // invalid ones (see TextEdit "Folding"), carrying their folded flags; the hidden lines of
    // dropped folded regions go to `dirty` (when set). Rebuilds the parents.
    void normalizeFolds(std::vector<LineSpan>* dirty);
    void rebuildFoldParents();
    // The lines the folded regions hide, as sorted disjoint spans.
    std::vector<LineSpan> hiddenSpans() const;
    // Gives each line of the spans (they may overlap or be out of order) the rows the folded
    // regions now say: 0 when hidden, else its estimate (wrapping) or 1.
    void syncHidden(std::span<const LineSpan> dirty);
    bool lineHidden(std::size_t line) const { return line < rows.lineCount() && rows.rows(line) == 0; }
    // The outermost folded region hiding a line (kNoFold when it is shown).
    std::size_t outermostHiding(std::size_t line) const;
    // Unfolds every folded region hiding a line, adding their lines to dirty.
    void unfoldHiding(std::size_t line, std::vector<LineSpan>& dirty);
    // Unfolds the regions hiding a selection's end (normalize; then foldsChanged is owed).
    void unfoldAtSelections();
    // Moves the selection ends hidden lines hold to the end of the outermost folded region's
    // start line (after folding).
    void evictSelections();
    // A position a caret move landed on, moved out of hidden lines: forward to the next shown
    // line's start, else back to the folded start line's end.
    TextPosition outOfFold(TextPosition p, bool forward) const;
    // Primary+Shift+[ and ]: folds (unfolds) the innermost region holding the primary caret's line.
    void foldAtCaret(bool on);
    // Moves the regions through one document change (see TextEdit "Folding").
    void mapFolds(const TextChange& c);
    // Drops every region (the document's reset, setDocument).
    void clearAllFolds();
    float foldColumnWidth() const;
    // The box's width (the fold part's horizontal padding and U+2026), and the room a folded start
    // line keeps for it after its text (one space advance and the box).
    float foldBoxWidth() const;
    float foldExtent();
    // Whether `line` starts a folded region.
    bool foldedStart(std::size_t line) const;
    // The row width a line wraps to: wrapWidth(), less foldExtent() for a folded start line.
    float lineWrapWidth(std::size_t line);
    // A start line's fold state changed: its wrapped rows (which keep room for the box) become an
    // estimate until it is laid out again.
    void foldStartChanged(std::size_t line);
    // The box after a folded start line's text (window units; needs the line laid out).
    Rect foldBox(std::size_t line);
    // The folded start line whose box is under a window point.
    std::optional<std::size_t> foldBoxAt(Vec2 windowPoint);
    // Paints the boxes of the folded start lines with a row in [first, last).
    void paintFoldBoxes(Painter& p, std::size_t first, std::size_t last);

    // ---- anchored pop-ups, hover and the context menu (text_edit_popups.cpp) ----
    // A popup opened by openPopupAt: its position (mapped through every change) and affinity, the
    // rect it was last placed against, and `lost` once the document was reset or replaced (it
    // closes at the next afterLayout).
    struct TrackedPopup {
        Popup* popup = nullptr;
        TextPosition pos;
        std::uint8_t trailing = detail::kBefore;
        bool lost = false;
        std::optional<Rect> placed;
        ScopedConnection closedConn, goneConn;
    };
    std::vector<std::unique_ptr<TrackedPopup>> popups;
    TrackedPopup* findTracked(const Popup* p);
    void dropTracked(const Popup* p);
    // Moves the tracked positions through one document change (text_edit.cpp).
    void mapPopups(const TextChange& c);
    // Re-places the tracked popups whose rect moved and closes those whose position left the
    // view (or that were lost); drops the ones found closed. Runs user code (closed handlers).
    void placePopups(const std::weak_ptr<int>& token);

    // What placeContent compares to tell the text may have moved on screen: the rows' origin,
    // the text box, the line height, the wrap width, the row count and viewGen (bumped by every
    // document change, the document's reset and every dropped or re-laid-out line layout).
    struct ViewKey {
        Vec2 origin;
        Rect box;
        float lineHeight = 0, wrap = 0;
        std::size_t rows = 0;
        std::uint64_t gen = 0;
        bool operator==(const ViewKey&) const = default;
    };
    std::optional<ViewKey> viewKey;
    std::uint64_t viewGen = 0;
    // Bumped by every document change and reset (a rested hover ends when it moves).
    std::uint64_t textGen = 0;
    // viewChanged (and the popups' re-placement) are owed to the next afterLayout.
    bool viewOwed = false;
    // placeContent: compares the view key, owing viewChanged when it differs.
    void checkView();

    // Hover: the cluster under a resting mouse or pen (set by a Move; the rest timer runs), where
    // the pointer is, and the scroll offset and textGen it started at.
    struct Hover {
        TextPosition pos;
        Vec2 point;
        Vec2 offset;
        std::uint64_t textGen = 0;
    };
    std::optional<Hover> hover;
    bool hoverRestedNow = false;  // hoverRested was emitted for `hover`
    bool hoverDue = false;        // the rest timer fired: hoverRested from the next afterLayout
    bool hoverEndNow = false;     // hoverEnded at the end of the current event
    bool hoverEndOwed = false;    // hoverEnded from the next afterLayout
    // pointerMoved: the cluster last reported (nullopt: none, or the pointer left), and whether a
    // move changed it in the current event (emitted at its end).
    std::optional<TextPosition> pointerAt;
    bool pointerMovedNow = false;
    void notePointer(std::optional<TextPosition> at) {
        if (at == pointerAt) return;
        pointerAt = at;
        pointerMovedNow = true;
    }
    TimerId hoverTimer = TimerId::Invalid;
    // The cluster under a window point: its position, when the point is in the text box over a
    // laid-out row's text (not past its end).
    std::optional<TextPosition> clusterAt(Vec2 windowPoint);
    // A mouse or pen Move without a drag: keeps, restarts or ends the hover.
    void hoverMove(const PointerEvent& p);
    // Ends the hover (cancelling the rest); after a rest, hoverEnded is owed to the end of the
    // event (`fromHandler`) or to the next afterLayout.
    void endHover(bool fromHandler);
    // afterLayout: ends a rested hover the view or the text moved (a scroll, an edit, or a view
    // change that put another cluster under the pointer), and emits hoverRested when due.
    void restHover(const std::weak_ptr<int>& token);
    void cancelHoverTimer();

    // The TextEdit's own context menu.
    detail::EditMenu menu;
    // setEditMenu: whether the own menu is built and installed.
    bool editMenuOn = true;
    // A plug-in consumed the current click's secondary press: its context menu opens nothing
    // (read once by contextMenuFor; cleared by the next press).
    bool pressTookMenu = false;
    // Builds the menu in the window's overlay when there is none, installing it as the context
    // menu unless the host set another. No-op outside a window and while the own menu is off.
    void ensureMenu();
    // A secondary press on the text at pos (its own frame): outside every non-empty selection,
    // one caret goes there; then the menu is built (ensureMenu). Also a touch hold's
    // touchContextPress.
    void contextPressAt(Vec2 pos);
    // aboutToOpen: refills the menu and emits contextMenuOpening (only while it is the TextEdit's
    // context menu, and only for the TextEdit itself as the target; otherwise it is left empty).
    void menuOpening(Widget& target);
    // Runs a menu action as input: selectionChanged when the selections changed, then edited.
    template <class F>
    void menuAction(F&& f);
    // What a menu item, the edit bar and Window::performEdit run, as input. Whether it did anything.
    bool runCommand(EditAction action);
    // The afterLayout part of this section: popups, hover, viewChanged, and the menu.
    void popupsAfterLayout(const std::weak_ptr<int>& token);

    // ---- find and replace (text_find_bar.cpp) ----
    struct Find {
        TextFindBar* bar = nullptr;
        // Highlighting and searching: on from openFind or setSearch until closeFind.
        bool active = false;
        SearchPattern pattern;
        // The matches found, sorted and disjoint (findAll's, line by line).
        std::vector<TextRange> matches;
        // What is still to search: sorted, disjoint pieces from `start` (a line's start, or the
        // column a search stopped at inside it) to the start of line `last`.
        struct Pending {
            TextPosition start;
            std::size_t last = 0;
        };
        std::vector<Pending> pending;
        // Where a slice stopped inside a line, and findAll's state there (continued exactly while
        // the document is unchanged).
        TextPosition resumeAt;
        std::shared_ptr<const SearchState> resumeState;
        // Document changes not yet applied to `matches` and `pending`: those of one applyEdits
        // (emitted from the last to the first, each before the others), applied together in one
        // pass at the next use (flushFind).
        struct Change {
            TextPosition start, end;  // the replaced range
            std::size_t afterEnd = 0; // the line its text ends on
        };
        std::vector<Change> changes;
        // A match Next or Previous selected that the list cannot hold (past SearchPattern::kMaxMatches).
        std::optional<TextRange> offList;
        // While replaceAll applies its edit: the per-change upkeep is skipped (all is searched
        // again after it).
        bool bulk = false;
        // What Replace All did, shown in the status instead of the count until the next find
        // action ("Replaced 3").
        struct Replaced {
            std::size_t count = 0;
            bool complete = true;  // false: the search stopped early
        };
        std::optional<Replaced> replaced;
        TimerId searchTimer = TimerId::Invalid, debounceTimer = TimerId::Invalid;
    };
    Find find;
    // Queues a document change for the matches and the pending lines (flushFind applies it).
    void findAdjust(const TextChange& c);
    // Applies the queued changes in one pass: the changed lines' matches go and those lines are
    // searched again; the later matches and pending pieces move with the line deltas.
    void flushFind();
    // Drops the matches and searches every line again (when active).
    void findRestart();
    // A new pattern: compiled, then findRestart.
    void setPattern(std::string text, SearchOptions options);
    // The bar's find text and toggles as the pattern, now (a pending debounce is dropped).
    void applyBarPattern();
    void armSearch();
    void cancelFindTimers();
    // One slice: the pending visible lines, then the others in order, within `budget` steps.
    void searchSlice(std::uint64_t budget);
    // Searches the pending part of lines [lo, hi) in order while budget is left.
    void searchRange(std::size_t lo, std::size_t hi, std::uint64_t& left);
    // Searches from `from` (a pending position) to the start of line `end` within `budget`:
    // the matches found merged, what was searched no longer pending.
    SearchResult searchLines(TextPosition from, std::size_t end, std::uint64_t budget);
    // Whether some of the line is still to search, and where its pending part starts.
    bool linePending(std::size_t line) const;
    TextPosition pendingFrom(std::size_t line) const;
    void markSearched(TextPosition a, TextPosition b);
    bool searchDone();
    // The lines [first, last) with rows in view.
    std::pair<std::size_t, std::size_t> visibleLines() const;
    std::optional<std::size_t> currentMatch();
    // findNext / findPrevious: selects (and reveals) the match; returns whether one was found.
    bool findStep(bool forward);
    bool replaceCurrent(std::string_view replacement);
    std::size_t replaceAll(std::string_view replacement);
    // The status Label's text and tag from the search.
    void refreshStatus();
    // Runs a bar action as input: selectionChanged when the selections changed, then edited.
    template <class F>
    void barAction(F&& f);

    // ---- layout (text_edit_layout.cpp) ----
    // Drops every layout when the font, scale or tab width changed (re-estimating wrapped rows).
    // Returns whether it did.
    bool syncKey();
    // The row width lines wrap to (infinity when not wrapping).
    float wrapWidth() const;
    // A line's estimated rows: ceil(bytes * 0.6 * fontSize / width), clamped to [1, bytes + 1],
    // from lineBytes (or the document when it is not kept).
    std::uint32_t estimateRows(std::size_t line);
    // Reads every line's length into lineBytes (one lookup per line).
    void readLineBytes();
    // Every line's rows estimated (hidden lines kept), or 1 each when not wrapping.
    void estimateAll();
    void unwrapAll();
    // Sets a line's exact rows (capturing the anchor first); a hidden line keeps 0.
    void setLineRows(std::size_t line, std::uint32_t n);
    // The line as shown, its rows made exact in the row map.
    detail::LineLayout& measured(std::size_t line);
    // measured() for the lines of rows [first, last).
    void measureRows(std::pair<std::size_t, std::size_t> r);
    // Measures up to kWrapBatchLines estimated lines (stops only).
    void refineBatch();
    void armRefine();
    void cancelRefine();
    void captureAnchor();
    // The anchored vertical offset.
    float resolveAnchor();
    // The least scroll from `off` that shows the reveal target.
    Vec2 revealOffset(const Reveal& rv, Vec2 off, float vw, float vh);
    // `offX` scrolled as little as shows the letters [from, to) of a line, the last one when they are wider
    // than the view. A caret after letters that push the text to its other side does not show them.
    float showTyped(const detail::LineLayout& L, std::size_t from, std::size_t to, float offX, float vw);
    // The sideways offset after an edit, or for a text box now `boxW` wide, not wrapped. The caret's paragraph
    // may start at the edge where the rows end: its start keeps its distance from that edge, or stays in
    // view. When an edit turned the paragraph its caret keeps its place, and when the layout's direction
    // changed, a caret in view stays in view. nullopt: as it is. `revealing`: a reveal is pending, as after
    // every edit.
    std::optional<float> keepAcross(float boxW, bool revealing);
    static float caretAcross(const detail::LineLayout& L, float x, bool right);
    // Where an unwrapped row ends, with a caret's room.
    static float farEnd(const detail::LineLayout& L, bool right);
    // Notes what keepAcross goes by; `inView`: the rows this arrange shows.
    void notePlaced(float boxW, std::pair<std::size_t, std::size_t> inView);
    // Has the pending reveal of the primary caret show the text of `inserted` that ends there.
    void revealTyped(std::span<const TextRange> inserted);
    // Reveals the primary caret (inside the preedit while composing) at the next arrange.
    void revealCaret();
    // The editor's own reveal of the primary caret, on its side (an edit, undo, a plug-in edit,
    // accessibility): Nearest and instant, whatever smooth scrolling says (revealPosition is the app's,
    // which may animate). After normalize, which may merge the caret into another.
    void revealInstant();
    void dropLayouts();
    float scale() const;
    float lineHeight() const;
    // The style's padding, its left (the side where the layout starts) grown by the gutter's width.
    Insets padding() const;
    // The content viewport inset by the padding.
    Rect textBox() const;
    // Window units of the corner where row 0 starts: the text box's top-left, in a right-to-left layout its
    // top-right, moved by the scroll offset. Only rowX() tells where a row's own x 0 is.
    Vec2 origin() const;
    // The window x where row `sub`'s own x 0 stands. In a right-to-left layout every row ends at origin().x,
    // but for the blanks that hang there, and in a left-to-right one it starts there but for those (rowHang).
    float rowX(const detail::LineLayout& L, std::uint32_t sub) const;
    // The window x of a caret at x of a row. It is inside the edge where the rows start, where it would be cut
    // in a right-to-left layout or after blanks that hang.
    float caretAt(const detail::LineLayout& L, std::uint32_t sub, float x) const;
    // The window x of a box `width` wide, `gap` after the end of a row: right of it, in a right-to-left
    // layout left of it.
    float afterRow(const detail::LineLayout& L, std::uint32_t sub, float gap, float width) const;
    // The row x at the text box's left edge.
    float viewLeft(const detail::LineLayout& L, std::uint32_t sub) const;
    // A row x counted from the edge where the rows start, which is the same place on rows of any width; and
    // the way back. `right`: from the right.
    static float across(const detail::LineLayout& L, std::uint32_t sub, float x, bool right);
    static float fromAcross(const detail::LineLayout& L, std::uint32_t sub, float at, bool right);
    // Whether arrow keys go through a line from the right: it reads so, or it is empty, its direction is left to
    // the text, and the rows start there.
    bool readsFromRight(const detail::LineLayout& L) const;
    // The same of a plain line `length` bytes long.
    bool emptyFromRight(std::size_t length) const;
    // The rows [first, last) the text box shows at vertical offset offY.
    std::pair<std::size_t, std::size_t> visibleRows(float offY, float boxH) const;
    std::pair<std::size_t, std::size_t> visibleRows() const;
    // The line's layout, laid out first when missing or dirty.
    detail::LineLayout& layout(std::size_t line);
    void layoutLine(std::size_t line);
    // Lays out the lines of rows [first, last).
    void layoutRows(std::pair<std::size_t, std::size_t> r);
    void trimCache();
    void adjustLayouts(const TextChange& c);
    // `rtl`: a piece of a mixed line, all of it in that direction.
    std::vector<CaretStop> measureStops(std::string_view text, std::uint16_t family = 0,
                                        std::optional<bool> rtl = std::nullopt);
    // The directions of a line's text: none (no runs, reading left to right) for a plain line, also where the
    // provider tells no directions. The only caller of resolveBidi. `plainTo`: the text before it is known to
    // need none.
    detail::BidiParagraph lineLevels(std::string_view s, std::size_t plainTo = 0);
    bool knowsDirection();
    // A shown mark: its two stops, and its box painted at x on a row whose top is y.
    std::vector<CaretStop> markStops(std::uint8_t mark, bool rtl);
    void paintMark(Painter& p, std::uint8_t mark, float x, float y);
    // The room letterSpacing takes between two clusters of a mixed line.
    float letterGap();
    // The family name a chunk is measured and shaped in.
    const std::string& familyName(std::uint16_t family) const;
    // The font a chunk is measured and shaped in: face `family`'s family, weight and italic, each
    // unset one the TextEdit's own (as of the last syncKey).
    FontKey keyFont(std::uint16_t family = 0) const;
    // The options a chunk is measured and shaped with: the TextEdit's letter spacing and line
    // height (as of the last syncKey).
    TextOptions keyOptions(std::optional<bool> rtl = std::nullopt) const;
    // keyOptions() without the letter spacing: the gutter's numbers and the fold marker sit in the
    // rows' line pitch but are not spaced.
    TextOptions pitchOptions() const;
    float spaceWidth();
    void shape(detail::Segment& g, std::size_t line, std::uint16_t family);
    void shapeBytes(detail::Segment& g, std::string_view bytes, std::uint16_t family);
    // Lays s out into L's chunks and segments, keeping old's chunks whose bytes (and family) are
    // unchanged (and their segments' runs), and their breaks where nothing those depend on changed.
    // `fams` are the line's family runs (chunks break at their edges).
    void fillLayout(detail::LineLayout& L, std::string_view s, detail::LineLayout* old,
                    std::span<const detail::FamilyRun> fams = {});
    // Splits L's chunks into rows of at most `width` (segments, rows, width), reusing runs; it
    // continues after the segments (and rows) L already holds, a prefix kept by fillLayout. `s`, the line's
    // text, is read for a mixed line only.
    void wrapLayout(detail::LineLayout& L, std::string_view s, float width, const detail::RunCache* runs);
    // Puts the segments of L's last row, from `lo` on, where a mixed line shows them, splitting them where
    // the row's directions do. Returns the row's right edge. Sets `hang` for a line read from the right
    // (RowInfo::hang).
    float orderRow(detail::LineLayout& L, std::string_view s, std::size_t lo, float width, bool lastRow, float& hang);
    // wrapLayout at `width` (NaN: the current wrapWidth()), keeping L's own runs.
    void rewrap(detail::LineLayout& L, std::string_view s, float width = kUnset);

    // ---- the composition as shown (text_edit_layout.cpp) ----
    // The primary selection's start line, and the columns [a, b) of it the preedit replaces.
    std::size_t composeLineIndex() const;
    std::pair<std::size_t, std::size_t> composeSpan() const;
    // The side of the caret in the preedit: with the text composed before it.
    std::uint8_t composeSide() const { return preeditCursor > 0 ? detail::kAfter : detail::kBefore; }
    bool composeOn(std::size_t line) const { return !preedit.empty() && line == composeLineIndex(); }
    // The composing line's layout (built on first use).
    detail::LineLayout& composeLayout();
    // The layout a line is shown with, and a column of it as shown (the composing line moves
    // columns after the preedit).
    detail::LineLayout& shown(std::size_t line);
    std::size_t shownColumn(std::size_t line, std::size_t col) const;
    // Selection i's caret as shown: its line and x (inside the preedit for the primary while
    // composing), and its row (in the whole view).
    std::size_t caretLine(std::size_t i) const;
    float caretX(std::size_t i);
    std::size_t caretRow(std::size_t i);

    // Caret stops of a laid-out line (columns are line byte offsets).
    static std::size_t lineLength(const detail::LineLayout& L);
    static std::size_t snapColumn(const detail::LineLayout& L, std::size_t col);
    static std::optional<std::size_t> nextStop(const detail::LineLayout& L, std::size_t col);
    static std::optional<std::size_t> prevStop(const detail::LineLayout& L, std::size_t col);
    // x of a column on its row, on its `side` (detail::kBefore, kRowEnd, kAfter).
    static float xOf(const detail::LineLayout& L, std::size_t col, std::uint8_t side = detail::kBefore);
    // The stop of a plain line's row nearest to x.
    static std::size_t stopAtX(const detail::LineLayout& L, std::uint32_t row, float x);
    // The caret place on a row for x: the nearest stop, on a mixed line the nearer edge of the cluster there
    // (detail::placeAt).
    struct ColumnPlace {
        std::size_t col = 0;
        std::uint8_t side = detail::kBefore;
    };
    static ColumnPlace placeAtX(const detail::LineLayout& L, std::uint32_t row, float x);
    // The cluster of a mixed line's row that x is over.
    static std::optional<std::size_t> clusterAtX(const detail::LineLayout& L, std::uint32_t row, float x);
    // The side to keep for a caret after (`after`) the cluster that ends at col: kBefore where both sides are
    // one place.
    static std::uint8_t sideOf(const detail::LineLayout& L, std::size_t col, bool after);
    // The row in its line of a column (`side` as for xOf).
    static std::uint32_t rowIn(const detail::LineLayout& L, std::size_t col, std::uint8_t side = detail::kBefore);
    // The first and the end column of a row of the line, and the row's width.
    static std::size_t rowStartCol(const detail::LineLayout& L, std::uint32_t row);
    static std::size_t rowEndCol(const detail::LineLayout& L, std::uint32_t row);
    static float rowWidth(const detail::LineLayout& L, std::uint32_t row);
    // The x of its left end: 0, or less where blanks hang there.
    static float rowLeft(const detail::LineLayout& L, std::uint32_t row);
    // How much of it hangs past the edge where the rows start: the right one when `right`. 0 for a row that
    // reads from that edge.
    static float rowHang(const detail::LineLayout& L, std::uint32_t row, bool right);
    // Whether a column starts a continuation row (it is also the end of the row before).
    static bool rowBreakAt(const detail::LineLayout& L, std::size_t col);
    // Whether the cluster starting at col is a space or tab.
    static bool blankAt(const detail::LineLayout& L, std::size_t col);
    // The position's row (first row of its line plus its row in the line), leading.
    std::size_t rowOf(TextPosition p);
    TextPosition snap(TextPosition p);
    // `side` (optional) is the caret's there: kRowEnd past the end of a plain row that ends at a break.
    TextPosition positionAt(Vec2 windowPoint, std::uint8_t* side = nullptr);
    // The caret place under a window point and the position whose cluster a word is taken at: the caret's, on
    // a mixed line the cluster under the point. `past`: the point is beside the row's text.
    struct PointHit {
        TextPosition at, word;
        std::uint8_t side = detail::kBefore;
        bool past = false;
    };
    PointHit hitAt(Vec2 windowPoint);
    // Whether a point is on a selection's text.
    bool hitInside(const PointHit& h, TextRange r) const;
    // The row under a window point (clamped into the text box) as its line and row in it, and
    // the point's x on that row, and as an across() place. Needs at least one row and the layouts sized.
    struct RowPoint {
        std::size_t line = 0;
        std::uint32_t sub = 0;
        float x = 0, across = 0;
    };
    RowPoint rowPointAt(Vec2 windowPoint);
    // Selection i's row ends for End and Home (P9).
    TextPosition rowEnd(std::size_t i);
    TextPosition rowHome(std::size_t i);
    std::optional<Rect> rectAt(TextPosition p, std::uint8_t side = detail::kBefore);
    // Before ScrollArea::arrange: lays out the rows the viewport will show and applies a reveal.
    void prepareArrange(Rect r);
    void paint(Painter& p);
    // paint()'s scratch (cleared at each paint, capacity kept): the current-line rows, a row's
    // rects, a segment's glyph colours.
    std::vector<std::size_t> paintCurrent;
    std::vector<Rect> paintRects;
    std::vector<Color> paintGlyphColors;

    // ---- touch selection (text_edit.cpp, text_edit_popups.cpp; Layer 4b D3) ----
    // The touch selection's view of the editor: the primary selection. Rects and points are in
    // window layout units.
    struct TouchHost final : detail::TouchSelectionHost {
        Impl& d;
        explicit TouchHost(Impl& impl) : d(impl) {}
        Widget& hostWidget() override { return d.self; }
        Rect endRect(bool caretEnd) const override;
        Rect visibleTextBox() const override;
        std::optional<Rect> selectionBounds() const override;
        bool hasSelection() const override;
        bool selectionIsAll() const override;
        bool editable() const override { return !d.readOnly && d.self.enabled(); }
        bool password() const override { return false; }
        bool dragEndTo(bool caretEnd, Vec2 windowPoint, bool caretOnly) override;
        void autoScrollToward(Vec2 windowPoint) override;
        bool canRun(EditAction a) const override { return d.self.canPerformEditAction(a); }
        void runAction(EditAction a) override;
        bool openMoreMenu(Vec2 windowPoint) override;
        bool moreApplies() override;
        void handleDragEnded() override;
    };
    TouchHost touchHost{*this};
    bool barActs = false;  // the edit bar runs the action: its handles stay
    // The finger a touch hold gave the editor (touchHeld) until its Up or Cancel: through
    // `dragging` (dragUnit 1 from the held word) its drag extends the selection by words, or it
    // moves the caret (holdCaret: a Lollipop hold on the caret). holdMoved: it has left the
    // touch slop around holdPos.
    bool holdDrag = false, holdMoved = false, holdCaret = false;
    bool barOwed = false;  // forgetPress ended such a drag: afterLayout() brings the edit bar back
    std::uint64_t holdId = 0;
    Vec2 holdPos{};
    // A handle held near or past the viewport's edge: the point it was last dragged to (own
    // frame) and the end it moves; autoTimer scrolls toward it and the end follows.
    struct HandleScroll {
        Vec2 point;
        bool caretEnd = false, caretOnly = false;
    };
    std::optional<HandleScroll> handleScroll;
    bool lastCaretEnd = false, lastCaretOnly = false;  // the last handle drag's end
    // contextMenuFor answers for the edit bar's More (and whether it applies): the point is the
    // bar's, so the gutter test and a plug-in's taken press do not apply.
    bool barMenu = false;
    detail::TouchSelection& touchSelection();
    // Hides the handles, the caret handle and the bar at once (no signal; a no-op before the
    // first use).
    void hideTouch();
    bool touchShown() const;
    // A tap placed the caret: the caret handle (Teardrop, focused, enabled and editable).
    void showCaretHandle();
    // The caret line of a position (own frame): on its row when the row is in view, else at its
    // line's row outside the text box's visible rows (no line laid out for it).
    Rect caretLine(TextPosition p, std::uint8_t side);
    // A handle drag to a point (own frame), as input (selectionChanged follows). Returns whether
    // the end (the caret) moved to another caret stop.
    bool handleDragTo(bool caretEnd, Vec2 local, bool caretOnly);
    // The hold's drag at a point (own frame): by words, or the caret.
    void holdDragAt(Vec2 local);
    // The hold's finger lifted or left: what the drag left shows, then the drag ends.
    void endHoldDrag();
    // Ends the hold's drag where it is (no show); beside forgetPress the one place holdDrag is cleared.
    void stopHoldDrag();
    // The controller, created at the first use. Declared last: destroyed first, while the host
    // and the state it reads are alive (the destructor also resets it first).
    std::unique_ptr<detail::TouchSelection> touchSel;
};

template <class F>
void TextEdit::Impl::runEvent(bool signalSelection, F&& f) {
    const std::weak_ptr<int> token = alive;
    flushSels();
    const bool outer = eventDepth == 0;
    std::vector<TextSelection>& before = eventSelsBefore;
    if (signalSelection && outer) before.assign(sels.begin(), sels.end());
    bool selectionMoved = false;
    {
        EventScope scope(*this);
        // A throw ends the event here; an edited it owes stays pending for the next one (2e-1).
        f();
        if (token.expired() || !outer) return;
        if (!editedHooks()) return;
        if (signalSelection) {
            flushSels();
            if (sels != before) {
                selectionMoved = true;
                refreshStatus();  // the find bar's "3 of 120" follows the primary selection
                if (!selectionHooks()) return;
            }
        }
    }
    const bool submits = std::exchange(submitPending, false);
    if (selectionMoved) {
        self.selectionChanged.emit();
        if (token.expired()) return;
    }
    flushEdited();
    if (submits && !token.expired()) self.submitted.emit();
}

}  // namespace wb
