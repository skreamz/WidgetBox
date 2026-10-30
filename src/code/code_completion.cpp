// CodeEditor's completion: the session (the word being completed, its requests and their
// staleness), merging the services' answers, scoring and filtering them, the list in its popup
// (keys, presses, the detail line) and the accept at every caret.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "code_detail.hpp"
#include "lex_scan.hpp"
#include "widgetbox/code/code_editor.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_selection.hpp"

namespace wb::code {

// ---- scoring ------------------------------------------------------------------------------------

namespace detail {

namespace {

constexpr unsigned char lower(unsigned char c) { return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c + 32) : c; }
constexpr bool isUpper(unsigned char c) { return c >= 'A' && c <= 'Z'; }
constexpr bool isLower(unsigned char c) { return c >= 'a' && c <= 'z'; }
constexpr bool isAlnum(unsigned char c) { return isAsciiLetter(c) || isDigit(c) || c >= 0x80; }

bool wordStartAt(std::string_view s, std::size_t i) {
    if (i == 0) return true;
    const auto prev = static_cast<unsigned char>(s[i - 1]), c = static_cast<unsigned char>(s[i]);
    return !isAlnum(prev) || (isUpper(c) && isLower(prev));
}

}  // namespace

int scoreCompletion(std::string_view candidate, std::string_view typed) {
    if (typed.empty()) return 3;
    // A case-insensitive subsequence (greedy, so linear).
    std::size_t j = 0;
    for (std::size_t i = 0; i < candidate.size() && j < typed.size(); ++i)
        if (lower(static_cast<unsigned char>(candidate[i])) == lower(static_cast<unsigned char>(typed[j]))) ++j;
    if (j < typed.size()) return -1;
    if (candidate.starts_with(typed)) return 3;
    bool prefix = typed.size() <= candidate.size();
    for (std::size_t i = 0; prefix && i < typed.size(); ++i)
        prefix = lower(static_cast<unsigned char>(candidate[i])) == lower(static_cast<unsigned char>(typed[i]));
    if (prefix) return 2;
    // Every typed character at a word start (greedy over the word starts: earliest is best).
    j = 0;
    for (std::size_t i = 0; i < candidate.size() && j < typed.size(); ++i)
        if (wordStartAt(candidate, i) &&
            lower(static_cast<unsigned char>(candidate[i])) == lower(static_cast<unsigned char>(typed[j])))
            ++j;
    return j == typed.size() ? 1 : 0;
}

}  // namespace detail

// ---- the list ------------------------------------------------------------------------------------

namespace {

// A ListView that never takes the focus, so typing goes on in the TextEdit.
class CompletionList final : public ListView {
public:
    bool focusable() const override { return false; }
    bool focusOnPress() const override { return false; }
};

constexpr float kListWidth = 240;

// The start column of the identifier that ends at `col` (`col` when there is none).
std::size_t identStartBefore(std::string_view line, std::size_t col) {
    col = std::min(col, line.size());
    std::size_t b = col;
    while (b > 0 && detail::isIdentByte(static_cast<unsigned char>(line[b - 1]))) --b;
    return b;
}

// The document's line-break normalisation, so the accept can place the carets itself.
std::string normalisedBreaks(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r') {
            out += '\n';
            if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
        } else {
            out += s[i];
        }
    }
    return out;
}

TextRange clamped(TextRange r, const TextDocument& doc) {
    r.start = doc.clamp(r.start);
    r.end = doc.clamp(r.end);
    if (r.end < r.start) std::swap(r.start, r.end);
    return r;
}

// Two edits that may not go into one applyEdits together: overlapping, or starting at the same
// position (whose order the accept does not want to depend on).
bool clash(const TextRange& a, const TextRange& b) {
    return (a.start < b.end && b.start < a.end) || a.start == b.start;
}

// The text an item inserts. Snippet expansion is Task 9's (the text goes in as written).
std::string insertTextOf(const CompletionItem& item) {
    return normalisedBreaks(item.insertText.empty() ? item.label : item.insertText);
}

}  // namespace

struct CodeEditor::Impl::CompletionModel final : ListModel {
    const Impl* ed;
    explicit CompletionModel(const Impl& e) : ed(&e) {}
    std::size_t rowCount() const override { return ed ? ed->comp.shown.size() : 0; }
    std::string text(std::size_t row, std::size_t column) const override {
        if (!ed || column != 0 || row >= ed->comp.shown.size()) return {};
        return ed->comp.entries[ed->comp.shown[row].entry].item->label;
    }
    void changed() { reset.emit(); }
};

// ---- hooks ----------------------------------------------------------------------------------------

bool CodeEditor::Impl::Plugin::textInput(TextEdit&, std::string_view) {
    if (ed && ed->te) ed->comp.typed = true;
    return false;
}

void CodeEditor::Impl::Plugin::edited(TextEdit&) {
    if (ed && ed->te) ed->completionEdited();
}

void CodeEditor::Impl::Plugin::selectionChanged(TextEdit&) {
    if (ed && ed->te) ed->completionSelectionChanged();
}

bool CodeEditor::Impl::completionKey(const KeyEvent& k) {
    comp.typed = false;  // a key starts a new event; its text input (if any) comes after
    const bool primaryMod = (k.mods.ctrl || k.mods.super) && !k.mods.alt;
    if (k.key == Key::Space && primaryMod && !k.mods.shift) return self.triggerCompletion();
    if (!comp.active) return false;
    if (k.key == Key::Escape) {
        // An open list took Escape before the TextEdit (the popup is dismissible); here the
        // session is waiting for its answers: it ends, and Escape goes on to the TextEdit.
        if (!self.completionOpen()) {
            Guard g(te);
            endCompletion();
            flushOrThrow();
        }
        return false;
    }
    if (!self.completionOpen() || k.mods.ctrl || k.mods.alt || k.mods.super || k.mods.shift) return false;
    const long page = static_cast<long>(kCompletionRows) - 1;
    switch (k.key) {
        case Key::Down: moveCompletionHighlight(1); return true;
        case Key::Up: moveCompletionHighlight(-1); return true;
        case Key::PageDown: moveCompletionHighlight(page); return true;
        case Key::PageUp: moveCompletionHighlight(-page); return true;
        case Key::Enter:
        case Key::Tab: {
            Guard g(te);
            acceptCompletion(comp.list && comp.list->currentIndex() ? *comp.list->currentIndex() : 0);
            return true;
        }
        default: return false;
    }
}

void CodeEditor::Impl::completionEdited() {
    const bool typed = std::exchange(comp.typed, false);
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te) return;
    if (!typed) {
        if (!comp.active) return;
        if (te->document().canRedo()) {  // an undo or redo: the word is not being typed
            endCompletion();
            return flushOrThrow();
        }
        return filterCompletion(true);
    }
    const TextSelection& p = te->selections()[te->primary()];
    if (!p.range().empty()) {
        endCompletion();
        return flushOrThrow();
    }
    const TextPosition caret = p.caret;
    te->document().lineText(caret.line, comp.line);
    const std::size_t col = std::min(caret.column, comp.line.size());
    if (col == 0) {
        endCompletion();
        return flushOrThrow();
    }
    const char last = comp.line[col - 1];
    const std::uint64_t revision = te->document().revision();
    // Trigger characters, read from each service now (P10): those services are asked.
    std::vector<const Service*> triggered;
    const std::shared_ptr<const DocumentInfo> doc = info;
    const std::vector<std::shared_ptr<Service>> snapshot = services;
    for (const auto& e : snapshot) {
        if (e->removed || !e->open || !doc) continue;
        const std::shared_ptr<LanguageService> svc = e->service;
        const bool offers = (svc->features() & FeatureCompletion) != 0;
        if (!*a || !te || info != doc) return;
        if (!offers) continue;
        const std::string triggers = svc->completionTriggers(*doc);
        if (!*a || !te || info != doc) return;
        if (triggers.find(last) != std::string::npos) triggered.push_back(e.get());
    }
    if (te->caret() != caret || te->document().revision() != revision) return;  // host code moved on
    if (!triggered.empty()) {
        startCompletion(caret, true);
        if (!askCompletion(TriggerKind::Character, std::string(1, last), &triggered) && *a && te) endCompletion();
        return;
    }
    if (!detail::isIdentByte(static_cast<unsigned char>(last))) {
        endCompletion();
        return flushOrThrow();
    }
    const std::size_t ws = identStartBefore(comp.line, col);
    if (detail::isDigit(static_cast<unsigned char>(comp.line[ws]))) {  // a number, not a word
        endCompletion();
        return flushOrThrow();
    }
    const TextPosition start{caret.line, ws};
    if (comp.active && comp.start == start) {
        // The same word: filtered locally; services whose answer was incomplete are asked again.
        filterCompletion(false);
        if (!*a || !te || !comp.active) return;
        std::vector<const Service*> again;
        for (const auto& e : services)
            if (e->answered && e->incomplete) again.push_back(e.get());
        if (!again.empty()) askCompletion(TriggerKind::Incomplete, {}, &again);
        return;
    }
    startCompletion(start, false);
    if (!askCompletion(TriggerKind::Invoked, {}, nullptr) && *a && te) endCompletion();
}

void CodeEditor::Impl::completionSelectionChanged() {
    if (!comp.active) return;
    Guard g(te);
    filterCompletion(false);
}

// ---- requests ---------------------------------------------------------------------------------------

bool CodeEditor::Impl::invokeCompletion() {
    const auto a = alive;
    const TextPosition caret = te->caret();
    te->document().lineText(caret.line, comp.line);
    startCompletion({caret.line, identStartBefore(comp.line, caret.column)}, true);
    const bool asked = askCompletion(TriggerKind::Invoked, {}, nullptr);
    if (!asked && *a && te) endCompletion();
    return asked;
}

void CodeEditor::Impl::startCompletion(TextPosition start, bool invoked) {
    endCompletion();
    comp.active = true;
    comp.invoked = invoked;
    comp.start = start;
}

bool CodeEditor::Impl::askCompletion(TriggerKind kind, const std::string& character,
                                     const std::vector<const Service*>* only) {
    const auto a = alive;
    const std::uint64_t serial = comp.serial;
    std::exception_ptr error;  // from an on-stale callback: rethrown after the round
    if (!flushStale(error)) {  // the editor went
        if (error) std::rethrow_exception(error);
        return false;
    }
    bool asked = false;
    if (te && info && comp.active && comp.serial == serial) {
        CompletionRequest req;
        static_cast<Request&>(req) = request(te->caret());
        req.trigger = kind;
        req.triggerCharacter = character;
        const std::vector<std::shared_ptr<Service>> snapshot = services;
        for (const auto& e : snapshot) {
            if (only && std::find(only->begin(), only->end(), e.get()) == only->end()) continue;
            if (e->removed || !e->open) continue;
            const std::shared_ptr<LanguageService> svc = e->service;
            const bool offers = (svc->features() & FeatureCompletion) != 0;
            if (!*a || !te || info != req.doc || comp.serial != serial) break;
            if (!offers || e->removed || !e->open) continue;
            Service* raw = e.get();
            const std::uint64_t revision = req.revision;
            Reply<CompletionResult> reply = makeReply<CompletionResult>(
                e->completion, [this, raw, serial, revision](CompletionResult&& r) {
                    onCompletionAnswer(*raw, serial, revision, std::move(r));
                });
            asked = true;
            // The superseded reply's on-stale callback, before the new request.
            if (!flushStale(error)) break;
            if (!te || info != req.doc || comp.serial != serial || e->removed || !e->open) break;
            try {
                svc->complete(req, std::move(reply));
            } catch (...) {
                // The round stops and the session ends (its replies stale), so the next keystroke
                // asks again; the service's exception wins over an on-stale one.
                if (*a && te && comp.serial == serial) {
                    endCompletion();
                    std::exception_ptr ignored;
                    flushStale(ignored);
                }
                throw;
            }
            if (!*a || !te || info != req.doc || comp.serial != serial) break;
        }
    }
    if (error) std::rethrow_exception(error);
    return asked;
}

void CodeEditor::Impl::onCompletionAnswer(Service& s, std::uint64_t serial, std::uint64_t revision,
                                          CompletionResult&& r) {
    if (!te) return;
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te || !comp.active || comp.serial != serial) return;
    // The caret left the word since the request (moved by code: no input saw it go): the answer
    // went stale before it came.
    const TextSelection& p = te->selections()[te->primary()];
    te->document().lineText(p.caret.line, comp.line);
    if (!p.range().empty() || !inCompletionWord(p.caret)) {
        ++stats.staleReplies;
        endCompletion();
        return flushOrThrow();
    }
    if (r.items.size() > kMaxCompletionItems) {
        stats.completionItemsDropped += r.items.size() - kMaxCompletionItems;
        r.items.erase(r.items.begin() + static_cast<std::ptrdiff_t>(kMaxCompletionItems), r.items.end());
    }
    comp.entries.clear();  // they point into the answers
    s.items = std::move(r.items);
    s.itemsRevision = revision;
    s.incomplete = r.incomplete;
    s.answered = true;
    mergeCompletion();
    filterCompletion(false);
}

// By priority (the services' order): a later item with the label and insert text of an earlier
// one is dropped; at most kMaxCompletionItems in all.
void CodeEditor::Impl::mergeCompletion() {
    comp.entries.clear();
    comp.filtered = false;
    std::size_t total = 0;
    for (const auto& e : services)
        if (e->answered) total += e->items.size();
    std::unordered_set<std::string> seen;
    seen.reserve(std::min(total, kMaxCompletionItems));
    for (const auto& e : services) {
        if (!e->answered) continue;
        for (const CompletionItem& item : e->items) {
            if (comp.entries.size() >= kMaxCompletionItems) return;
            std::string key = item.label;
            key += '\0';
            key += item.insertText.empty() ? item.label : item.insertText;
            if (!seen.insert(std::move(key)).second) continue;
            comp.entries.push_back({&item, e->itemsRevision});
        }
    }
}

void CodeEditor::Impl::completionServiceGone(Service& s) {
    if (!s.answered) return;
    comp.entries.clear();
    s.items.clear();
    s.answered = s.incomplete = false;
    if (!comp.active || !te) return;
    mergeCompletion();
    filterCompletion(false);
}

// ---- filtering and the list -------------------------------------------------------------------------

bool CodeEditor::Impl::inCompletionWord(TextPosition caret) const {
    return caret.line == comp.start.line && caret.column >= comp.start.column &&
           caret.column <= comp.line.size() && identStartBefore(comp.line, caret.column) == comp.start.column;
}

void CodeEditor::Impl::filterCompletion(bool deletion) {
    if (!comp.active || !te) return;
    const TextSelection& p = te->selections()[te->primary()];
    const TextPosition caret = p.caret;
    te->document().lineText(caret.line, comp.line);
    if (!p.range().empty() || !inCompletionWord(caret)) {
        endCompletion();
        return flushOrThrow();
    }
    const std::string_view typed(comp.line.data() + comp.start.column, caret.column - comp.start.column);
    if (typed.empty() && deletion && !comp.invoked) {
        endCompletion();
        return flushOrThrow();
    }
    const std::uint64_t revision = te->document().revision();
    if (comp.filtered && comp.filteredCaret == caret && comp.filteredRevision == revision) return;
    comp.filtered = true;
    comp.filteredCaret = caret;
    comp.filteredRevision = revision;
    comp.shown.clear();
    for (std::size_t i = 0; i < comp.entries.size(); ++i) {
        const CompletionItem& item = *comp.entries[i].item;
        const int score = detail::scoreCompletion(item.filterText.empty() ? item.label : item.filterText, typed);
        if (score >= 0) comp.shown.push_back({score, static_cast<std::uint32_t>(i)});
    }
    stats.completionItemsScored += comp.entries.size();
    const auto& entries = comp.entries;
    std::sort(comp.shown.begin(), comp.shown.end(), [&entries](const CompletionShown& x, const CompletionShown& y) {
        if (x.score != y.score) return x.score > y.score;
        const CompletionItem& a = *entries[x.entry].item;
        const CompletionItem& b = *entries[y.entry].item;
        const std::string& ka = a.sortText.empty() ? a.label : a.sortText;
        const std::string& kb = b.sortText.empty() ? b.label : b.sortText;
        if (const int c = ka.compare(kb); c != 0) return c < 0;
        if (const int c = a.label.compare(b.label); c != 0) return c < 0;
        return x.entry < y.entry;
    });
    if (comp.model) comp.model->changed();
    if (comp.shown.empty()) return hideCompletionList();  // the session goes on: more typing may match
    showCompletionList();
}

void CodeEditor::Impl::showCompletionList() {
    if (!ensureCompletionPopup()) return;
    comp.wantOpen = false;
    selectCompletionRow(0);
    updateCompletionDetail();
    if (!comp.popup->isOpen() && !te->openPopupAt(*comp.popup, comp.start)) {
        comp.wantOpen = true;  // the word's row is not laid out yet: retried after the layout
        return;
    }
    const std::size_t rows = std::min(comp.shown.size(), kCompletionRows);
    if (rows != comp.rows) {
        comp.rows = rows;
        comp.list->layout().preferred = Size{kListWidth, static_cast<float>(rows) * comp.list->rowHeight()};
    }
}

void CodeEditor::Impl::hideCompletionList() {
    comp.wantOpen = false;
    if (!comp.popup || !comp.popup->isOpen()) return;
    comp.selfClosing = true;
    struct Reset {
        bool& flag;
        ~Reset() { flag = false; }
    } reset{comp.selfClosing};
    comp.popup->close();
}

bool CodeEditor::Impl::ensureCompletionPopup() {
    Window* w = te->window();
    if (!w) return false;
    if (comp.popup && comp.popup->window() != w) removeCompletionPopup();  // the TextEdit moved
    if (comp.popup) return true;
    if (!comp.model) comp.model = std::make_shared<CompletionModel>(*this);
    Popup& popup = w->overlay().add<Popup>();
    popup.setTag("code-completion");
    popup.setDismissible(true);
    popup.setPassThrough(te);
    auto& list = popup.add<CompletionList>();
    list.setModel(comp.model);
    auto& detail = popup.add<Label>(std::string());
    detail.setTag("code-completion-detail");
    detail.setElide(true);
    detail.setVisible(false);
    comp.popup = &popup;
    comp.list = &list;
    comp.detail = &detail;
    comp.rows = 0;
    comp.popupGone = popup.destroyed.connect([this] {
        // The window's teardown (its popups go first) or a removal by the host: an open session
        // ends here. Teardown cannot propagate, so an on-stale callback's exception is dropped.
        forgetCompletionPopup();
        if (!comp.active) return;
        endCompletion();
        std::exception_ptr dropped;
        flushStale(dropped);
    });
    comp.popupClosed = popup.closed.connect([this] {
        // Escape, a press outside, the word scrolled away, the document reset: the session ends.
        if (comp.selfClosing || !te || !comp.active) return;
        Guard g(te);
        endCompletion();
        flushOrThrow();
    });
    comp.activated = list.activated.connect([this](ItemKey key) {
        if (!te || !self.completionOpen()) return;
        Guard g(te);
        acceptCompletion(static_cast<std::size_t>(key));
    });
    comp.current = list.currentChanged.connect([this](std::optional<ItemKey>) { updateCompletionDetail(); });
    return true;
}

void CodeEditor::Impl::forgetCompletionPopup() {
    comp.popupGone.disconnect();
    comp.popupClosed.disconnect();
    comp.activated.disconnect();
    comp.current.disconnect();
    comp.popup = nullptr;
    comp.list = nullptr;
    comp.detail = nullptr;
    comp.rows = 0;
}

void CodeEditor::Impl::removeCompletionPopup() {
    Popup* p = comp.popup;
    forgetCompletionPopup();
    if (p) p->remove();  // an open popup removed closes without emitting closed
}

void CodeEditor::Impl::selectCompletionRow(std::size_t row) {
    if (!comp.list) return;
    comp.list->setCurrent(row);
    ItemSelection s;
    s.add(row, row);
    comp.list->setSelection(std::move(s));
    comp.list->scrollToIndex(row);
}

void CodeEditor::Impl::moveCompletionHighlight(long by) {
    if (!comp.list || comp.shown.empty()) return;
    const auto n = static_cast<long>(comp.shown.size());
    const auto cur = static_cast<long>(comp.list->currentIndex().value_or(0));
    selectCompletionRow(static_cast<std::size_t>(std::clamp(cur + by, 0L, n - 1)));
}

void CodeEditor::Impl::updateCompletionDetail() {
    if (!comp.detail || !comp.list) return;
    const std::optional<std::size_t> row = comp.list->currentIndex();
    const std::string* d = nullptr;
    if (row && *row < comp.shown.size()) d = &comp.entries[comp.shown[*row].entry].item->detail;
    if (!d || d->empty()) {
        if (comp.detail->visible()) comp.detail->setVisible(false);
        return;
    }
    if (comp.detail->text() != *d) comp.detail->setText(*d);
    if (!comp.detail->visible()) comp.detail->setVisible(true);
}

void CodeEditor::Impl::endCompletion() {
    comp.active = false;
    comp.invoked = false;
    ++comp.serial;
    comp.filtered = false;
    for (const auto& e : services) stale(e->completion);
    const bool shown = !comp.shown.empty();
    comp.shown.clear();
    comp.entries.clear();
    if (shown && comp.model) comp.model->changed();  // before the answers they point into go
    for (const auto& e : services) {
        e->items.clear();
        e->answered = e->incomplete = false;
    }
    hideCompletionList();
}

void CodeEditor::Impl::completionTearDown() {
    blurConn.disconnect();
    if (te) removeCompletionPopup();
    else forgetCompletionPopup();
    endCompletion();
    if (comp.model) {
        comp.model->ed = nullptr;
        comp.model->changed();
    }
}

void CodeEditor::Impl::mapCompletionStart(const TextChange& c) {
    TextPosition& p = comp.start;
    if (p < c.before.start) return;
    if (p == c.before.start && c.before.empty()) return;  // an insertion at the start: the word grows after it
    if (p < c.before.end) {
        p = c.after.start;
        return;
    }
    if (p.line == c.before.end.line) p = {c.after.end.line, c.after.end.column + (p.column - c.before.end.column)};
    else p.line = p.line - c.before.end.line + c.after.end.line;
}

// ---- the accept -------------------------------------------------------------------------------------

// At every caret, the item's text replaces the identifier before it (or the selection); at the
// primary caret the item's range does instead when the answer is for the current revision (P11),
// and only then do its additional edits apply (those clashing with a replacement are dropped).
// One applyEdits with EditMerge::Typing: one undo step with the typing it completes.
void CodeEditor::Impl::acceptCompletion(std::size_t row) {
    if (!te || !comp.active || row >= comp.shown.size()) return;
    const auto a = alive;
    const CompletionEntry entry = comp.entries[comp.shown[row].entry];
    const CompletionItem item = *entry.item;  // the session's end frees the answers
    const TextDocument& doc = te->document();
    const bool current = entry.revision == doc.revision();
    endCompletion();

    struct Edit {
        TextRange r;
        std::string text;
        std::size_t selection;  // the caret it places, or npos for an additional edit
    };
    constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    const std::vector<TextSelection> sels = te->selections();
    const std::size_t primary = te->primary();
    const std::string text = insertTextOf(item);
    std::vector<Edit> edits;
    edits.reserve(sels.size() + item.additionalEdits.size());
    std::string line;
    for (std::size_t i = 0; i < sels.size(); ++i) {
        const TextSelection& s = sels[i];
        TextRange r;
        if (i == primary && current && item.range) {
            r = clamped(*item.range, doc);
        } else if (!s.range().empty()) {
            r = s.range();
        } else {
            doc.lineText(s.caret.line, line);
            r = {{s.caret.line, identStartBefore(line, s.caret.column)}, s.caret};
        }
        edits.push_back({r, text, i});
    }
    std::stable_sort(edits.begin(), edits.end(), [](const Edit& x, const Edit& y) { return x.r.start < y.r.start; });
    for (std::size_t k = 1; k < edits.size(); ++k) {  // carets in one word: no overlapping replacements
        TextRange& r = edits[k].r;
        if (r.start < edits[k - 1].r.end) {
            r.start = edits[k - 1].r.end;
            if (r.end < r.start) r.end = r.start;
        }
    }
    if (current) {
        const std::size_t carets = edits.size();
        for (const TextReplace& extra : item.additionalEdits) {
            const TextRange r = clamped(extra.range, doc);
            bool ok = true;
            for (const Edit& e : edits) ok = ok && !clash(r, e.r);
            if (ok) edits.push_back({r, normalisedBreaks(extra.text), kNone});
        }
        if (edits.size() > carets)
            std::stable_sort(edits.begin(), edits.end(), [](const Edit& x, const Edit& y) { return x.r.start < y.r.start; });
    }
    // Where each insertion ends in the final document (edits in order: each start moves by what
    // the earlier ones changed above it and, on the line where the previous one ended, by its
    // column change).
    std::vector<TextSelection> after(sels.size());
    std::vector<TextReplace> replaces;
    replaces.reserve(edits.size());
    long lineDelta = 0, colDelta = 0;
    std::size_t lastLine = kNone;
    for (Edit& e : edits) {
        TextPosition start{static_cast<std::size_t>(static_cast<long>(e.r.start.line) + lineDelta), e.r.start.column};
        if (e.r.start.line == lastLine) start.column = static_cast<std::size_t>(static_cast<long>(start.column) + colDelta);
        std::size_t breaks = 0, lastBreak = 0;
        for (std::size_t i = 0; i < e.text.size(); ++i)
            if (e.text[i] == '\n') {
                ++breaks;
                lastBreak = i + 1;
            }
        const TextPosition end = breaks == 0 ? TextPosition{start.line, start.column + e.text.size()}
                                             : TextPosition{start.line + breaks, e.text.size() - lastBreak};
        if (e.selection != kNone) after[e.selection] = {end, end};
        lineDelta += static_cast<long>(breaks) - static_cast<long>(e.r.end.line - e.r.start.line);
        lastLine = e.r.end.line;
        colDelta = static_cast<long>(end.column) - static_cast<long>(e.r.end.column);
        replaces.push_back({e.r, std::move(e.text)});
    }
    try {
        te->applyEdits(std::move(replaces), std::move(after), EditMerge::Typing);
    } catch (...) {
        std::exception_ptr ignored;  // the edit's exception wins
        if (*a) flushStale(ignored);
        throw;
    }
    if (*a) flushOrThrow();
}

}  // namespace wb::code
