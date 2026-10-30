// TextDocument's undo history: groups of recorded edits, merged runs, limits and the modified
// state. The pimpl is shared with text_document.cpp through text_document_impl.hpp.
#include <algorithm>
#include <exception>
#include <stdexcept>

#include "text_document_impl.hpp"

namespace wb {

// ---- bookkeeping ----

std::size_t TextDocument::Impl::stepBytes(const Step& step) {
    std::size_t n = 0;
    for (const Edit& e : step.edits) n += e.removedSize() + e.inserted.size();
    return n;
}

void TextDocument::Impl::trimToLimit() {
    while (undo.size() > undoLimit || (bytes > byteLimit && undo.size() > 1)) {
        baseId = undo.front().id;
        bytes -= undo.front().bytes;
        undo.pop_front();
    }
}

void TextDocument::Impl::clearRedo() {
    for (const Group& g : redo) bytes -= g.bytes;
    redo.clear();
}

void TextDocument::Impl::clearHistory() {
    baseId = position();
    undo.clear();
    redo.clear();
    bytes = 0;
    groupStarted = false;
    mergeBroken = true;
    selectionsSettable = false;
}

void TextDocument::Impl::dropHistoryForUnrecordedEdit() {
    clearHistory();
    baseId = nextId++;
}

void TextDocument::Impl::keepHistoryForAppend() {
    mark = kUnreachable;
    mergeBroken = true;
    selectionsSettable = false;
}

void TextDocument::Impl::applyPendingUnmodified() {
    if (!pendingUnmodified) return;
    pendingUnmodified = false;
    mark = position();
    mergeBroken = true;
}

bool TextDocument::Impl::coalesce(Step& prev, const Step& next, std::size_t& copied) {
    const std::size_t n = prev.edits.size();
    if (next.edits.size() != n) return false;
    for (std::size_t i = 0; i < n; ++i) {
        const Edit& p = prev.edits[i];
        const Edit& e = next.edits[i];
        const std::size_t f = p.after, fl = p.after + p.inserted.size();
        const std::size_t x = e.before, y = e.before + e.removedSize();
        if (x > fl || y < f) return false;  // must touch its own edit's text
        if (i > 0 && x < prev.edits[i - 1].after + prev.edits[i - 1].inserted.size()) return false;
        if (i + 1 < n && y > prev.edits[i + 1].after) return false;
    }
    for (std::size_t i = 0; i < n; ++i) {
        Edit& p = prev.edits[i];
        const Edit& e = next.edits[i];  // a fresh edit: its removed text is all in `removed`
        const std::size_t f = p.after, fl = p.after + p.inserted.size();
        const std::size_t x = e.before, y = e.before + e.removed.size();
        if (x >= f && y <= fl) {
            // Within its own inserted text (typing on): edit that text in place.
            p.inserted.replace(x - f, y - x, e.inserted);
            copied += e.inserted.size() + (fl - y);  // the new text, and the tail it moves
            continue;
        }
        const std::size_t u0 = std::min(x, f);
        // The union's text after `prev`: part of e.removed (pre), p.inserted, part of e.removed
        // (post). The new inserted text is that union with [x, y) replaced by e.inserted.
        const std::string_view eRemoved(e.removed);
        const std::string_view pre = eRemoved.substr(0, f - u0);
        const std::string_view post = y > fl ? eRemoved.substr(fl - x) : std::string_view();
        std::string inserted;
        if (p.inserted.empty()) {
            // Deleting runs: with nothing inserted, `e` removed the whole union (x = u0, and
            // [x, y) covers pre and post), so the result is just its own text, and nothing of
            // the run so far is copied.
            inserted = e.inserted;
        } else {
            std::string t;
            t.reserve(pre.size() + p.inserted.size() + post.size());
            t.append(pre);
            t += p.inserted;
            t.append(post);
            inserted.assign(t, 0, x - u0);
            inserted += e.inserted;
            inserted.append(t, y - u0);
            copied += t.size();
        }
        copied += inserted.size() + pre.size() + post.size();
        p.removedFront.append(pre.rbegin(), pre.rend());
        p.removed.append(post);
        p.inserted = std::move(inserted);
        // Offsets between edits i-1 and i shift by the same delta as edit i's start.
        const std::ptrdiff_t shift =
            static_cast<std::ptrdiff_t>(p.after) - static_cast<std::ptrdiff_t>(p.before);
        p.before = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(u0) - shift);
    }
    std::ptrdiff_t delta = 0;
    for (Edit& p : prev.edits) {
        p.after = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(p.before) + delta);
        delta += static_cast<std::ptrdiff_t>(p.inserted.size()) -
                 static_cast<std::ptrdiff_t>(p.removedSize());
    }
    return true;
}

void TextDocument::Impl::record(Step step, EditMerge merge, const EditOptions& options) {
    const bool settable = selectionsSettable;
    clearRedo();
    selectionsSettable = true;
    const std::size_t added = stepBytes(step);
    if (groupDepth > 0 && groupStarted && !undo.empty()) {
        Group& g = undo.back();
        g.steps.push_back(std::move(step));
        g.bytes += added;
        bytes += added;
        g.selectionsAfter = options.selectionsAfter;
        g.id = nextId++;
    } else if (merge == EditMerge::Join && settable && !undo.empty()) {
        // Joins the newest group and leaves its run as it was (the next Typing edit may merge).
        Group& g = undo.back();
        g.steps.push_back(std::move(step));
        g.bytes += added;
        bytes += added;
        g.selectionsAfter = options.selectionsAfter;
        g.id = nextId++;
        if (groupDepth > 0) groupStarted = true;
    } else if (!mergeBroken && merge != EditMerge::Never && merge != EditMerge::Join && !undo.empty() &&
               undo.back().merge == merge &&
               undo.back().steps.back().edits.size() == step.edits.size()) {
        Group& g = undo.back();
        Step& last = g.steps.back();
        const std::size_t old = stepBytes(last);
        if (coalesce(last, step, mergeBytesCopied)) {
            const std::size_t now = stepBytes(last);
            g.bytes = g.bytes - old + now;
            bytes = bytes - old + now;
        } else {
            g.steps.push_back(std::move(step));
            g.bytes += added;
            bytes += added;
        }
        g.selectionsAfter = options.selectionsAfter;
        g.id = nextId++;
    } else {
        Group g;
        g.id = nextId++;
        g.merge = merge == EditMerge::Join ? EditMerge::Never : merge;
        g.steps.push_back(std::move(step));
        g.bytes = added;
        g.selectionsBefore = options.selectionsBefore;
        g.selectionsAfter = options.selectionsAfter;
        undo.push_back(std::move(g));
        bytes += added;
        mergeBroken = false;
        if (groupDepth > 0) groupStarted = true;
    }
    trimToLimit();
}

void TextDocument::Impl::notifyModified(TextDocument& self, const std::shared_ptr<bool>& token,
                                        std::exception_ptr& first) {
    if (!*token) return;
    const bool m = modified();
    if (m == lastModified) return;
    lastModified = m;
    emitKeeping(first, self.modifiedChanged, m);  // may destroy the document
}

// ---- public history API ----

bool TextDocument::canUndo() const { return !impl_->undo.empty(); }

bool TextDocument::canRedo() const { return !impl_->redo.empty(); }

std::optional<std::vector<TextSelection>> TextDocument::undo() {
    impl_->checkNotEmitting();
    Impl& d = *impl_;
    if (d.groupDepth > 0) throw std::logic_error("TextDocument::undo inside an undo group");
    if (d.undo.empty()) return std::nullopt;
    // Moved out first: a handler may clear or trim the history while the group applies.
    Impl::Group g = std::move(d.undo.back());
    d.undo.pop_back();
    d.bytes -= g.bytes;
    d.mergeBroken = true;
    d.selectionsSettable = false;

    std::exception_ptr first;
    const std::shared_ptr<bool> alive = d.alive;
    {
        Impl::BusyGuard guard(d.busy, alive);
        std::string scratch;
        std::size_t remaining = g.editCount();
        for (std::size_t s = g.steps.size(); s-- > 0 && *alive;) {
            const auto& es = g.steps[s].edits;
            for (std::size_t i = es.size(); i-- > 0;) {
                const Impl::Edit& e = es[i];
                if (!d.change(*this, alive, e.after, e.after + e.inserted.size(), e.removedText(),
                              scratch, first, --remaining))
                    break;
            }
        }
    }
    if (!*alive) {
        if (first) std::rethrow_exception(first);
        return std::nullopt;
    }
    std::vector<TextSelection> selections = g.selectionsBefore;
    d.bytes += g.bytes;
    d.redo.push_back(std::move(g));
    d.applyPendingUnmodified();
    d.notifyModified(*this, alive, first);  // may destroy *this
    if (first) std::rethrow_exception(first);
    return selections;
}

std::optional<std::vector<TextSelection>> TextDocument::redo() {
    impl_->checkNotEmitting();
    Impl& d = *impl_;
    if (d.groupDepth > 0) throw std::logic_error("TextDocument::redo inside an undo group");
    if (d.redo.empty()) return std::nullopt;
    Impl::Group g = std::move(d.redo.back());
    d.redo.pop_back();
    d.bytes -= g.bytes;
    d.mergeBroken = true;
    d.selectionsSettable = false;

    std::exception_ptr first;
    const std::shared_ptr<bool> alive = d.alive;
    {
        Impl::BusyGuard guard(d.busy, alive);
        std::string scratch;
        std::size_t remaining = g.editCount();
        for (std::size_t s = 0; s < g.steps.size() && *alive; ++s) {
            const auto& es = g.steps[s].edits;
            for (std::size_t i = es.size(); i-- > 0;) {
                const Impl::Edit& e = es[i];
                if (!d.change(*this, alive, e.before, e.before + e.removedSize(), e.inserted,
                              scratch, first, --remaining))
                    break;
            }
        }
    }
    if (!*alive) {
        if (first) std::rethrow_exception(first);
        return std::nullopt;
    }
    std::vector<TextSelection> selections = g.selectionsAfter;
    d.bytes += g.bytes;
    d.undo.push_back(std::move(g));
    d.trimToLimit();
    d.applyPendingUnmodified();
    d.notifyModified(*this, alive, first);  // may destroy *this
    if (first) std::rethrow_exception(first);
    return selections;
}

void TextDocument::breakUndoMerge() { impl_->mergeBroken = true; }

void TextDocument::clearHistory() { impl_->clearHistory(); }

TextDocument& TextDocument::setUndoLimit(std::size_t n) {
    impl_->undoLimit = std::max<std::size_t>(n, 1);
    impl_->trimToLimit();
    return *this;
}

std::size_t TextDocument::undoLimit() const { return impl_->undoLimit; }

TextDocument& TextDocument::setUndoByteLimit(std::size_t bytes) {
    impl_->byteLimit = bytes;
    impl_->trimToLimit();
    return *this;
}

std::size_t TextDocument::undoByteLimit() const { return impl_->byteLimit; }

std::size_t TextDocument::undoMergeBytesCopied() const { return impl_->mergeBytesCopied; }

std::size_t TextDocument::undoCount() const { return impl_->undo.size(); }

std::size_t TextDocument::redoCount() const { return impl_->redo.size(); }

void TextDocument::beginUndoGroup() {
    Impl& d = *impl_;
    if (d.groupDepth++ == 0) {
        d.groupStarted = false;
        d.mergeBroken = true;
    }
}

void TextDocument::endUndoGroup() {
    Impl& d = *impl_;
    if (d.groupDepth == 0) throw std::logic_error("TextDocument::endUndoGroup without beginUndoGroup");
    if (--d.groupDepth == 0) {
        d.groupStarted = false;
        d.mergeBroken = true;
    }
}

void TextDocument::setUndoSelectionsAfter(std::vector<TextSelection> selections) {
    Impl& d = *impl_;
    if (d.selectionsSettable && !d.undo.empty()) d.undo.back().selectionsAfter = std::move(selections);
}

bool TextDocument::modified() const { return impl_->modified(); }

void TextDocument::setUnmodified() {
    Impl& d = *impl_;
    if (d.busy > 0) {
        // From a handler: mark where the running operation ends, so the result is the same
        // whichever operation (applyEdits, undo, redo, setText) is running.
        d.pendingUnmodified = true;
        return;
    }
    d.mark = d.position();
    d.mergeBroken = true;
    std::exception_ptr first;
    const std::shared_ptr<bool> alive = d.alive;
    d.notifyModified(*this, alive, first);
    if (first) std::rethrow_exception(first);
}

} // namespace wb
