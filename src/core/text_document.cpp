#include "widgetbox/text_document.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <stdexcept>

#include "text_document_impl.hpp"
#include "widgetbox/detail/text_layout.hpp"

namespace wb {

namespace {

// UTF-16 code units of the code point a byte starts (0 for a continuation byte).
std::size_t utf16Units(char c) {
    const auto b = static_cast<unsigned char>(c);
    if ((b & 0xC0) == 0x80) return 0;
    return b >= 0xF0 ? 2 : 1;
}

} // namespace

void TextDocument::Impl::normalise(std::string_view in, std::string& out, bool* firstBreakCrLf) {
    out.reserve(out.size() + in.size());
    bool seenBreak = false;
    std::size_t i = 0;
    while (i < in.size()) {
        // Copy the run of plain ASCII bytes in one go.
        std::size_t j = i;
        while (j < in.size()) {
            const auto b = static_cast<unsigned char>(in[j]);
            if (b >= 0x80 || b == '\r' || b == '\n') break;
            ++j;
        }
        out.append(in.data() + i, j - i);
        i = j;
        if (i >= in.size()) break;
        const char c = in[i];
        if (c == '\n' || c == '\r') {
            const bool crlf = c == '\r' && i + 1 < in.size() && in[i + 1] == '\n';
            if (!seenBreak && firstBreakCrLf) *firstBreakCrLf = crlf;
            seenBreak = true;
            out.push_back('\n');
            i += crlf ? 2 : 1;
            continue;
        }
        std::size_t k = i;
        detail::decodeUtf8(in, k);
        if (k - i == 1) out.append("\xEF\xBF\xBD");
        else out.append(in.data() + i, k - i);
        i = k;
    }
}



bool TextDocument::Impl::change(TextDocument& self, const std::shared_ptr<bool>& token,
                                std::size_t start, std::size_t end, std::string_view text,
                                std::string& removedOut, std::exception_ptr& first,
                                std::size_t remaining) {
    removedOut = slice(start, end);
    const TextRange before{positionOf(start), positionOf(end)};
    edit(start, end - start, text);
    ++revision;
    const TextChange c{before, {before.start, positionOf(start + text.size())}, removedOut, text,
                       revision, remaining};
    // A handler may destroy the document: stop touching it at once.
    emitKeeping(first, self.adjusting, c);
    if (!*token) return false;
    emitKeeping(first, self.changed, c);
    return *token;
}

namespace {
// Documents may be built on any thread: the ids come from one atomic counter.
std::atomic<std::uint64_t> gNextDocumentId{1};
}  // namespace

TextDocument::TextDocument() : impl_(std::make_unique<Impl>()) {
    impl_->id = gNextDocumentId.fetch_add(1, std::memory_order_relaxed);
}

TextDocument::TextDocument(std::string_view text) : TextDocument() { impl_->setText(text); }

TextDocument::~TextDocument() = default;

void TextDocument::setText(std::string_view text) {
    impl_->checkNotEmitting();
    std::exception_ptr first;
    const std::shared_ptr<bool> alive = impl_->alive;
    {
        Impl::BusyGuard guard(impl_->busy, alive);
        Impl& d = *impl_;
        d.setText(text);
        ++d.revision;
        d.dropHistoryForUnrecordedEdit();
        d.mark = d.position();
        Impl::emitKeeping(first, reset);  // may destroy *this
    }
    if (*alive) {
        impl_->applyPendingUnmodified();
        impl_->notifyModified(*this, alive, first);  // may destroy *this
    }
    if (first) std::rethrow_exception(first);
}

std::string TextDocument::text() const { return impl_->slice(0, impl_->length()); }

std::string TextDocument::text(TextRange r) const {
    std::size_t a = impl_->offsetOf(r.start), b = impl_->offsetOf(r.end);
    if (a > b) std::swap(a, b);
    return impl_->slice(a, b);
}

std::string TextDocument::textWithLineEndings() const {
    if (impl_->ending == LineEnding::Lf) return text();
    std::string out;
    out.reserve(impl_->length() + impl_->nodes[impl_->root].lines);
    impl_->forEachChunk(0, impl_->length(), [&](std::string_view s) {
        for (char c : s) {
            if (c == '\n') out.push_back('\r');
            out.push_back(c);
        }
    });
    return out;
}

LineEnding TextDocument::lineEnding() const { return impl_->ending; }

TextDocument& TextDocument::setLineEnding(LineEnding ending) {
    impl_->ending = ending;
    return *this;
}

std::size_t TextDocument::lineCount() const { return impl_->lineCount(); }

std::size_t TextDocument::length() const { return impl_->length(); }

std::string TextDocument::lineText(std::size_t line) const {
    std::string out;
    lineText(line, out);
    return out;
}

void TextDocument::lineText(std::size_t line, std::string& out) const {
    out.clear();
    if (line >= impl_->lineCount()) return;
    const std::size_t a = impl_->lineStart(line), b = impl_->lineEnd(line);
    out.reserve(b - a);
    impl_->forEachChunk(a, b, [&](std::string_view s) { out.append(s); });
}

std::size_t TextDocument::lineLength(std::size_t line) const {
    if (line >= impl_->lineCount()) return 0;
    return impl_->lineEnd(line) - impl_->lineStart(line);
}

std::size_t TextDocument::offsetOf(TextPosition p) const { return impl_->offsetOf(p); }

TextPosition TextDocument::positionOf(std::size_t offset) const { return impl_->positionOf(offset); }

TextPosition TextDocument::clamp(TextPosition p) const { return impl_->clamp(p); }

TextPosition TextDocument::endPosition() const { return impl_->endPosition(); }

std::size_t TextDocument::utf16Column(TextPosition p) const {
    p = impl_->clamp(p);
    const std::size_t start = impl_->lineStart(p.line);
    std::size_t units = 0;
    impl_->forEachChunk(start, start + p.column, [&](std::string_view s) {
        for (char c : s) units += utf16Units(c);
    });
    return units;
}

TextPosition TextDocument::fromUtf16(std::size_t line, std::size_t units) const {
    if (line >= impl_->lineCount()) return impl_->endPosition();
    const std::size_t start = impl_->lineStart(line), end = impl_->lineEnd(line);
    std::size_t column = 0, left = units;
    impl_->forEachChunk(start, end, [&](std::string_view s) {
        for (char c : s) {
            const std::size_t u = utf16Units(c);
            if (u > 0) {  // a code point starts here
                if (u > left) return false;
                left -= u;
            }
            ++column;
        }
        return true;
    });
    return {line, column};  // stops at a lead byte or the line's end: a code-point boundary
}

std::vector<TextRange> TextDocument::applyEdits(std::span<const TextReplace> edits,
                                                const EditOptions& options) {
    impl_->checkNotEmitting();
    Impl& d = *impl_;

    struct Prepared {
        std::size_t index;
        std::size_t start, end;  // byte offsets in the document before the call
        std::string text;  // normalised
        std::string removed;
    };
    std::vector<Prepared> prep;
    prep.reserve(edits.size());
    for (std::size_t i = 0; i < edits.size(); ++i) {
        TextPosition a = d.clamp(edits[i].range.start), b = d.clamp(edits[i].range.end);
        if (b < a) std::swap(a, b);
        Prepared p{i, d.offsetOf(a), d.offsetOf(b), {}, {}};
        Impl::normalise(edits[i].text, p.text);
        prep.push_back(std::move(p));
    }
    std::stable_sort(prep.begin(), prep.end(), [](const Prepared& x, const Prepared& y) {
        return x.start != y.start ? x.start < y.start : x.end < y.end;
    });
    for (std::size_t i = 1; i < prep.size(); ++i)
        if (prep[i - 1].end > prep[i].start)
            throw std::invalid_argument("TextDocument::applyEdits: overlapping ranges");

    // Final offsets of each inserted text, in sorted order. Whether every real change is an
    // insertion at the end (an append, which keeps the history when unrecorded).
    std::vector<std::size_t> finalStart(prep.size());
    bool anyChange = false, append = true;
    std::size_t changes = 0;  // the edits that change something (TextChange::remaining)
    {
        const std::size_t length = d.length();
        std::ptrdiff_t delta = 0;
        for (std::size_t i = 0; i < prep.size(); ++i) {
            const Prepared& p = prep[i];
            finalStart[i] = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(p.start) + delta);
            delta += static_cast<std::ptrdiff_t>(p.text.size()) -
                     static_cast<std::ptrdiff_t>(p.end - p.start);
            if (p.start == p.end && p.text.empty()) continue;
            anyChange = true;
            ++changes;
            if (p.start != p.end || p.start != length) append = false;
        }
    }

    std::exception_ptr first;
    const std::shared_ptr<bool> alive = d.alive;
    {
        Impl::BusyGuard guard(d.busy, alive);
        for (std::size_t i = prep.size(); i-- > 0;) {
            Prepared& p = prep[i];
            if (p.start == p.end && p.text.empty()) continue;
            if (!d.change(*this, alive, p.start, p.end, p.text, p.removed, first, --changes)) break;
        }
    }
    if (!*alive) {
        if (first) std::rethrow_exception(first);
        return {};
    }

    std::vector<TextRange> out(prep.size());
    for (std::size_t i = 0; i < prep.size(); ++i)
        out[prep[i].index] = {d.positionOf(finalStart[i]),
                              d.positionOf(finalStart[i] + prep[i].text.size())};

    if (anyChange) {
        if (options.recordUndo) {
            Impl::Step step;
            step.edits.reserve(prep.size());
            for (std::size_t i = 0; i < prep.size(); ++i) {
                Prepared& p = prep[i];
                if (p.start == p.end && p.text.empty()) continue;
                step.edits.push_back(
                    {p.start, finalStart[i], {}, std::move(p.removed), std::move(p.text)});
            }
            d.record(std::move(step), options.merge, options);
        } else if (append) {
            d.keepHistoryForAppend();
        } else {
            d.dropHistoryForUnrecordedEdit();
        }
    }
    d.applyPendingUnmodified();
    d.notifyModified(*this, alive, first);  // may destroy *this
    if (first) std::rethrow_exception(first);
    return out;
}

TextRange TextDocument::replace(TextRange r, std::string_view text, EditMerge merge) {
    const TextReplace edit{r, std::string(text)};
    EditOptions options;
    options.merge = merge;
    const auto ranges = applyEdits(std::span<const TextReplace>(&edit, 1), options);
    return ranges.empty() ? TextRange{} : ranges.front();  // empty: a handler destroyed *this
}

std::uint64_t TextDocument::revision() const { return impl_->revision; }

std::uint64_t TextDocument::id() const { return impl_->id; }

void TextDocument::compact() {
    impl_->checkNotEmitting("TextDocument compacted from its own change signal");
    impl_->compact();
}

std::size_t TextDocument::pieceCount() const { return impl_->live; }

std::size_t TextDocument::treeHeight() const { return impl_->height(); }

std::size_t TextDocument::lineIndexBytes() const {
    return (impl_->buffers[0].lineStarts.capacity() + impl_->buffers[1].lineStarts.capacity()) *
           sizeof(std::size_t);
}

} // namespace wb
