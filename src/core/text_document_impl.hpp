// Internal: the definition of TextDocument's pimpl, shared by text_document.cpp (the piece tree,
// edits) and text_history.cpp (the undo history).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "widgetbox/text_document.hpp"

namespace wb {

struct TextDocument::Impl {
    static constexpr std::uint32_t kNil = 0;

    // Splitmix64: deterministic, well-spread treap priorities from a counter.
    static std::uint64_t mix64(std::uint64_t x) {
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        return x ^ (x >> 31);
    }

    static bool isContinuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

    // A stack that lives inline up to N entries (deeper than any tree the treap builds in practice)
    // and spills to the heap beyond that.
    template <class T, std::size_t N>
    class SmallStack {
    public:
        void push(const T& v) {
            if (n_ < N) inline_[n_] = v;
            else spill_.push_back(v);
            ++n_;
        }
        T pop() {
            --n_;
            if (n_ < N) return inline_[n_];
            T v = spill_.back();
            spill_.pop_back();
            return v;
        }
        bool empty() const { return n_ == 0; }

    private:
        T inline_[N]{};
        std::size_t n_ = 0;
        std::vector<T> spill_;
    };

    // Appends `in` to `out` normalised: CRLF and lone CR become LF, each byte that does not start
    // a valid UTF-8 sequence becomes U+FFFD. Sets `firstBreakCrLf` from the first line break seen
    // (left untouched when there is none).
    static void normalise(std::string_view in, std::string& out, bool* firstBreakCrLf = nullptr);

    struct Buffer {
        std::string text;
        // The offset just after each '\n', ascending.
        std::vector<std::size_t> lineStarts;

        void append(std::string_view s) {
            const std::size_t base = text.size();
            text.append(s);
            for (std::size_t i = 0; i < s.size(); ++i)
                if (s[i] == '\n') lineStarts.push_back(base + i + 1);
        }
    };

    // A run of one buffer's bytes; its line breaks are lineStarts[lf, lf + nl).
    struct Piece {
        std::uint32_t buf = 0;
        std::size_t start = 0, len = 0, lf = 0, nl = 0;
    };

    struct Node {
        Piece p;
        std::uint32_t left = kNil, right = kNil;
        std::uint64_t prio = 0;
        std::size_t bytes = 0, lines = 0;  // the subtree's totals
    };

    Buffer buffers[2];  // 0: original, 1: add
    std::vector<Node> nodes{Node{}};  // nodes[0] is the nil sentinel (zero totals)
    std::vector<std::uint32_t> freeList;
    std::uint32_t root = kNil;
    std::size_t live = 0;
    std::uint64_t prioCounter = 0;
    std::uint64_t revision = 0;
    std::uint64_t id = 0;  // TextDocument::id
    LineEnding ending = LineEnding::Lf;
    int busy = 0;  // > 0 while an edit or setText runs (its emissions included)
    // Cleared when the document is destroyed: a call that emits copies it first and stops
    // touching the document once a handler has destroyed it.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);

    // ---- undo history ----

    // One replacement as recorded: `before` is its start offset in the document before its
    // step, `after` in the document after it; the removed text was replaced by `inserted`. The
    // removed text is `removedFront` reversed followed by `removed`: a Backspace run grows it at
    // the front, which `removedFront` takes in amortised constant time per byte.
    struct Edit {
        std::size_t before = 0, after = 0;
        std::string removedFront, removed, inserted;

        std::size_t removedSize() const { return removedFront.size() + removed.size(); }
        std::string removedText() const {
            return std::string(removedFront.rbegin(), removedFront.rend()) + removed;
        }
    };
    // One applyEdits call's changes, sorted by position.
    struct Step {
        std::vector<Edit> edits;
    };
    struct Group {
        std::uint64_t id = 0;  // the history position after this group
        EditMerge merge = EditMerge::Never;
        std::vector<Step> steps;
        std::vector<TextSelection> selectionsBefore, selectionsAfter;
        std::size_t bytes = 0;  // the steps' stepBytes
        // The changes undo or redo emit for it (TextChange::remaining).
        std::size_t editCount() const {
            std::size_t n = 0;
            for (const Step& st : steps) n += st.edits.size();
            return n;
        }
    };

    static constexpr std::uint64_t kUnreachable = 0;  // a mark no position ever has

    std::deque<Group> undo;
    std::vector<Group> redo;
    std::size_t undoLimit = TextDocument::kUndoLimit;
    std::size_t byteLimit = TextDocument::kUndoByteLimit;
    std::size_t bytes = 0;  // the groups' bytes, undo and redo lists together
    std::uint64_t nextId = 2;
    std::uint64_t baseId = 1;  // the position with every group undone
    std::uint64_t mark = 1;    // the position setUnmodified marked
    bool lastModified = false;  // what modifiedChanged last reported
    bool mergeBroken = true;
    int groupDepth = 0;
    bool groupStarted = false;  // the open undo group has its entry on `undo`
    bool selectionsSettable = false;  // setUndoSelectionsAfter may change undo.back()
    bool pendingUnmodified = false;
    std::size_t mergeBytesCopied = 0;  // diagnostic: bytes coalesce has copied or moved  // setUnmodified ran in a handler of the running operation

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    ~Impl() { *alive = false; }

    // ---- pieces and nodes ----

    Piece makePiece(std::uint32_t buf, std::size_t start, std::size_t len) const {
        const auto& ls = buffers[buf].lineStarts;
        const auto first = std::lower_bound(ls.begin(), ls.end(), start + 1);
        const auto last = std::lower_bound(first, ls.end(), start + len + 1);
        return {buf, start, len, static_cast<std::size_t>(first - ls.begin()),
                static_cast<std::size_t>(last - first)};
    }

    // Shrinks `p` to its first `c` bytes and returns the rest.
    Piece cutPiece(Piece& p, std::size_t c) const {
        const auto& ls = buffers[p.buf].lineStarts;
        const auto begin = ls.begin() + static_cast<std::ptrdiff_t>(p.lf);
        const auto end = begin + static_cast<std::ptrdiff_t>(p.nl);
        const auto mid = std::upper_bound(begin, end, p.start + c);
        const auto leftNl = static_cast<std::size_t>(mid - begin);
        Piece r{p.buf, p.start + c, p.len - c, p.lf + leftNl, p.nl - leftNl};
        p.len = c;
        p.nl = leftNl;
        return r;
    }

    // Line breaks within a piece's first `c` bytes.
    std::size_t breaksBefore(const Piece& p, std::size_t c) const {
        const auto& ls = buffers[p.buf].lineStarts;
        const auto begin = ls.begin() + static_cast<std::ptrdiff_t>(p.lf);
        const auto end = begin + static_cast<std::ptrdiff_t>(p.nl);
        return static_cast<std::size_t>(std::upper_bound(begin, end, p.start + c) - begin);
    }

    std::uint32_t alloc(const Piece& p) {
        std::uint32_t i;
        if (!freeList.empty()) {
            i = freeList.back();
            freeList.pop_back();
        } else {
            i = static_cast<std::uint32_t>(nodes.size());
            nodes.emplace_back();
        }
        Node& n = nodes[i];
        n = Node{};
        n.p = p;
        n.prio = mix64(prioCounter++);
        n.bytes = p.len;
        n.lines = p.nl;
        ++live;
        return i;
    }

    void pull(std::uint32_t t) {
        Node& n = nodes[t];
        n.bytes = nodes[n.left].bytes + n.p.len + nodes[n.right].bytes;
        n.lines = nodes[n.left].lines + n.p.nl + nodes[n.right].lines;
    }

    void freeTree(std::uint32_t t) {
        if (t == kNil) return;
        std::vector<std::uint32_t> stack{t};
        while (!stack.empty()) {
            const std::uint32_t n = stack.back();
            stack.pop_back();
            if (nodes[n].left != kNil) stack.push_back(nodes[n].left);
            if (nodes[n].right != kNil) stack.push_back(nodes[n].right);
            freeList.push_back(n);
            --live;
        }
    }

    void clearTree() {
        nodes.assign(1, Node{});
        freeList.clear();
        root = kNil;
        live = 0;
    }

    // ---- treap (recursion depth bounded by the tree height) ----

    std::uint32_t merge(std::uint32_t a, std::uint32_t b) {
        if (a == kNil) return b;
        if (b == kNil) return a;
        if (nodes[a].prio > nodes[b].prio) {
            const std::uint32_t r = merge(nodes[a].right, b);
            nodes[a].right = r;
            pull(a);
            return a;
        }
        const std::uint32_t l = merge(a, nodes[b].left);
        nodes[b].left = l;
        pull(b);
        return b;
    }

    // Splits `t` so the first tree holds exactly its first `k` bytes; a piece straddling `k` is
    // cut in two.
    std::pair<std::uint32_t, std::uint32_t> split(std::uint32_t t, std::size_t k) {
        if (t == kNil) return {kNil, kNil};
        const std::size_t lb = nodes[nodes[t].left].bytes;
        const std::size_t len = nodes[t].p.len;
        if (k == lb) {
            const std::uint32_t l = nodes[t].left;
            nodes[t].left = kNil;
            pull(t);
            return {l, t};
        }
        if (k == lb + len) {
            const std::uint32_t r = nodes[t].right;
            nodes[t].right = kNil;
            pull(t);
            return {t, r};
        }
        if (k < lb) {
            const auto [a, b] = split(nodes[t].left, k);
            nodes[t].left = b;
            pull(t);
            return {a, t};
        }
        if (k > lb + len) {
            const auto [a, b] = split(nodes[t].right, k - lb - len);
            nodes[t].right = a;
            pull(t);
            return {t, b};
        }
        const Piece rest = cutPiece(nodes[t].p, k - lb);
        const std::uint32_t n = alloc(rest);  // may reallocate `nodes`
        const std::uint32_t r = nodes[t].right;
        nodes[t].right = kNil;
        pull(t);
        return {t, merge(n, r)};
    }

    // ---- reads ----

    std::size_t length() const { return nodes[root].bytes; }
    std::size_t lineCount() const { return nodes[root].lines + 1; }

    // Calls fn(string_view) for the bytes in [a, b), in order; fn may return false to stop.
    template <class F>
    void forEachChunk(std::size_t a, std::size_t b, F&& fn) const {
        b = std::min(b, length());
        if (a >= b) return;
        struct Frame {
            std::uint32_t node;
            std::size_t start;  // absolute offset of the node's piece
        };
        SmallStack<Frame, 128> stack;
        std::uint32_t t = root;
        std::size_t base = 0;
        while (t != kNil) {
            const Node& n = nodes[t];
            const std::size_t s = base + nodes[n.left].bytes;
            if (a < s) {
                stack.push(Frame{t, s});
                t = n.left;
            } else if (a >= s + n.p.len) {
                base = s + n.p.len;
                t = n.right;
            } else {
                stack.push(Frame{t, s});
                break;
            }
        }
        while (!stack.empty()) {
            const Frame f = stack.pop();
            const Node& n = nodes[f.node];
            const std::size_t from = std::max(a, f.start);
            const std::size_t to = std::min(b, f.start + n.p.len);
            const std::string_view chunk =
                std::string_view(buffers[n.p.buf].text).substr(n.p.start + (from - f.start), to - from);
            if constexpr (std::is_same_v<decltype(fn(chunk)), bool>) {
                if (!fn(chunk)) return;
            } else {
                fn(chunk);
            }
            if (f.start + n.p.len >= b) return;
            std::size_t sub = f.start + n.p.len;
            for (std::uint32_t c = n.right; c != kNil; c = nodes[c].left) {
                const std::size_t start = sub + nodes[nodes[c].left].bytes;
                stack.push(Frame{c, start});
            }
        }
    }

    std::string slice(std::size_t a, std::size_t b) const {
        std::string out;
        if (b > a) out.reserve(b - a);
        forEachChunk(a, b, [&](std::string_view s) { out.append(s); });
        return out;
    }

    // The offset where `line` starts (the byte after its preceding '\n'); length() past the end.
    std::size_t lineStart(std::size_t line) const {
        if (line == 0) return 0;
        if (line > nodes[root].lines) return length();
        std::size_t k = line;  // find the k-th '\n' (1-based)
        std::size_t base = 0;
        std::uint32_t t = root;
        while (t != kNil) {
            const Node& n = nodes[t];
            const Node& l = nodes[n.left];
            if (k <= l.lines) {
                t = n.left;
                continue;
            }
            k -= l.lines;
            base += l.bytes;
            if (k <= n.p.nl) {
                const std::size_t after = buffers[n.p.buf].lineStarts[n.p.lf + k - 1];
                return base + (after - n.p.start);
            }
            k -= n.p.nl;
            base += n.p.len;
            t = n.right;
        }
        return length();  // unreachable with consistent totals
    }

    std::size_t lineEnd(std::size_t line) const {
        return line + 1 < lineCount() ? lineStart(line + 1) - 1 : length();
    }

    // Line breaks in [0, off).
    std::size_t breaksBeforeOffset(std::size_t off) const {
        std::size_t lines = 0, base = 0;
        std::uint32_t t = root;
        while (t != kNil) {
            const Node& n = nodes[t];
            const Node& l = nodes[n.left];
            if (off <= base + l.bytes) {
                t = n.left;
                continue;
            }
            lines += l.lines;
            base += l.bytes;
            if (off <= base + n.p.len) return lines + breaksBefore(n.p, off - base);
            lines += n.p.nl;
            base += n.p.len;
            t = n.right;
        }
        return lines;
    }

    char byteAt(std::size_t off) const {
        std::size_t base = 0;
        std::uint32_t t = root;
        while (t != kNil) {
            const Node& n = nodes[t];
            const std::size_t s = base + nodes[n.left].bytes;
            if (off < s) {
                t = n.left;
            } else if (off >= s + n.p.len) {
                base = s + n.p.len;
                t = n.right;
            } else {
                return buffers[n.p.buf].text[n.p.start + (off - s)];
            }
        }
        return '\0';
    }

    TextPosition endPosition() const {
        const std::size_t last = lineCount() - 1;
        return {last, length() - lineStart(last)};
    }

    TextPosition clamp(TextPosition p) const {
        if (p.line >= lineCount()) return endPosition();
        const std::size_t start = lineStart(p.line);
        std::size_t col = std::min(p.column, lineEnd(p.line) - start);
        while (col > 0 && isContinuation(byteAt(start + col))) --col;
        return {p.line, col};
    }

    std::size_t offsetOf(TextPosition p) const {
        p = clamp(p);
        return lineStart(p.line) + p.column;
    }

    TextPosition positionOf(std::size_t off) const {
        off = std::min(off, length());
        while (off > 0 && off < length() && isContinuation(byteAt(off))) --off;
        const std::size_t line = breaksBeforeOffset(off);
        return {line, off - lineStart(line)};
    }

    // ---- writes ----

    void setText(std::string_view text) {
        std::string normalised;
        bool crlf = false;
        normalise(text, normalised, &crlf);
        setTextNormalised(std::move(normalised));
        ending = crlf ? LineEnding::CrLf : LineEnding::Lf;
    }

    // Replaces [off, off + removeLen) with `ins` (already normalised).
    void edit(std::size_t off, std::size_t removeLen, std::string_view ins) {
        auto [left, rest] = split(root, off);
        auto [mid, right] = split(rest, removeLen);
        Buffer& add = buffers[1];
        // Backspace after typing: when the removed bytes are exactly the add buffer's tail, drop
        // them (no piece refers to them any more), so the next keystroke extends the piece
        // before the edit again.
        if (mid != kNil && nodes[mid].left == kNil && nodes[mid].right == kNil &&
            nodes[mid].p.buf == 1 && nodes[mid].p.start + nodes[mid].p.len == add.text.size()) {
            add.text.resize(nodes[mid].p.start);
            add.lineStarts.resize(nodes[mid].p.lf);
        }
        freeTree(mid);
        if (!ins.empty()) {
            // Typing: extend the add buffer's tail piece when it ends right at the edit.
            std::uint32_t last = kNil;
            for (std::uint32_t t = left; t != kNil; t = nodes[t].right) last = t;
            if (last != kNil && nodes[last].p.buf == 1 &&
                nodes[last].p.start + nodes[last].p.len == add.text.size()) {
                const std::size_t before = add.lineStarts.size();
                add.append(ins);
                const std::size_t breaks = add.lineStarts.size() - before;
                nodes[last].p.len += ins.size();
                nodes[last].p.nl += breaks;
                // `last` ends the right spine: every node on it gains the bytes and breaks.
                for (std::uint32_t t = left; t != kNil; t = nodes[t].right) {
                    nodes[t].bytes += ins.size();
                    nodes[t].lines += breaks;
                }
            } else {
                const std::size_t start = add.text.size();
                add.append(ins);
                left = merge(left, alloc(makePiece(1, start, ins.size())));
            }
        }
        root = merge(left, right);
    }

    void compact() { setTextNormalised(slice(0, length())); }

    // Makes `text` (already normalised) the original buffer, indexed in one pass, as one piece.
    void setTextNormalised(std::string text) {
        Buffer orig;
        orig.text = std::move(text);
        orig.lineStarts.reserve(
            static_cast<std::size_t>(std::count(orig.text.begin(), orig.text.end(), '\n')));
        for (std::size_t i = 0; i < orig.text.size(); ++i)
            if (orig.text[i] == '\n') orig.lineStarts.push_back(i + 1);
        buffers[0] = std::move(orig);
        buffers[1] = Buffer{};
        clearTree();
        if (!buffers[0].text.empty()) root = alloc(makePiece(0, 0, buffers[0].text.size()));
    }

    std::size_t height() const {
        std::size_t best = 0;
        std::vector<std::pair<std::uint32_t, std::size_t>> stack;
        if (root != kNil) stack.push_back({root, 1});
        while (!stack.empty()) {
            const auto [t, d] = stack.back();
            stack.pop_back();
            best = std::max(best, d);
            if (nodes[t].left != kNil) stack.push_back({nodes[t].left, d + 1});
            if (nodes[t].right != kNil) stack.push_back({nodes[t].right, d + 1});
        }
        return best;
    }

    // ---- history bookkeeping (text_history.cpp) ----

    std::uint64_t position() const { return undo.empty() ? baseId : undo.back().id; }
    bool modified() const { return position() != mark; }
    static std::size_t stepBytes(const Step& step);
    // Drops the oldest groups past the group limit, and past the byte limit while more than
    // one group is left.
    void trimToLimit();
    void clearRedo();
    // Drops every group, keeping the current position's identity.
    void clearHistory();
    // After an unrecorded edit that shifted recorded offsets: every stored position is stale.
    void dropHistoryForUnrecordedEdit();
    // After an unrecorded append at the end: positions stay valid, but no reachable state
    // matches the marked text any more.
    void keepHistoryForAppend();
    // Applies a setUnmodified() made from a handler, once the operation that ran it ends.
    void applyPendingUnmodified();
    // Composes `next` (whose offsets are in the document after `prev`) into `prev` when each of
    // its edits touches only the matching edit of `prev`; returns false (and leaves `prev`
    // alone) otherwise.
    // `copied` grows by the bytes the composition copies or moves (undoMergeBytesCopied).
    static bool coalesce(Step& prev, const Step& next, std::size_t& copied);
    void record(Step step, EditMerge merge, const EditOptions& options);

    // Replaces [start, end) with `text` (normalised) and emits the change (text_document.cpp).
    // `removedOut` receives the replaced bytes. Returns false when a handler destroyed the
    // document (checked through `token`, a copy of `alive`; nothing may touch it then).
    // `remaining` is the changes the call emits after this one (TextChange::remaining).
    bool change(TextDocument& self, const std::shared_ptr<bool>& token, std::size_t start,
                std::size_t end, std::string_view text, std::string& removedOut,
                std::exception_ptr& first, std::size_t remaining = 0);

    // Emits modifiedChanged when modified() differs from what was last reported. Must run
    // outside the busy guard; `token` (a copy of `alive`) is checked first.
    void notifyModified(TextDocument& self, const std::shared_ptr<bool>& token,
                        std::exception_ptr& first);

    void checkNotEmitting(const char* what = "TextDocument edited from its own change signal") const {
        if (busy > 0) throw std::logic_error(what);
    }

    // Holds Impl::busy raised for the lifetime of an edit, its emissions included.
    // Skips the decrement when a handler destroyed the document meanwhile.
    struct BusyGuard {
        int& busy;
        std::shared_ptr<bool> alive;
        BusyGuard(int& b, std::shared_ptr<bool> a) : busy(b), alive(std::move(a)) { ++busy; }
        ~BusyGuard() {
            if (*alive) --busy;
        }
        BusyGuard(const BusyGuard&) = delete;
        BusyGuard& operator=(const BusyGuard&) = delete;
    };

    // Emits, keeping the first exception a slot throws.
    template <class Sig, class... Args>
    static void emitKeeping(std::exception_ptr& first, Sig& sig, Args&&... args) {
        try {
            sig.emit(std::forward<Args>(args)...);
        } catch (...) {
            if (!first) first = std::current_exception();
        }
    }
};

} // namespace wb
