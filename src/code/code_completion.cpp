// CodeEditor's completion: the session (the word being completed, its requests and their
// staleness), merging the services' answers, scoring and filtering them, the list in its popup
// (keys, presses, the detail line) and the accept at every caret.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "code_detail.hpp"
#include "lex_scan.hpp"
#include "widgetbox/accessibility.hpp"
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

bool same(char a, char b) { return lower(static_cast<unsigned char>(a)) == lower(static_cast<unsigned char>(b)); }

// A word starts at the candidate's start, after a non-alphanumeric ('_', '.', other punctuation)
// and at an upper-case letter after a lower-case one (a camelCase hump).
bool wordStartAt(std::string_view s, std::size_t i) {
    if (i == 0) return true;
    const auto prev = static_cast<unsigned char>(s[i - 1]), c = static_cast<unsigned char>(s[i]);
    return !isAlnum(prev) || (isUpper(c) && isLower(prev));
}

}  // namespace

int scoreCompletion(std::string_view candidate, std::string_view typed) {
    if (typed.empty()) return 3;
    // The first typed character at a word start (the earliest such one: the rest then has the
    // most room), the others a case-insensitive subsequence after it.
    std::size_t first = 0;
    while (first < candidate.size() && !(wordStartAt(candidate, first) && same(candidate[first], typed[0]))) ++first;
    if (first == candidate.size()) return -1;
    std::size_t j = 1;
    for (std::size_t i = first + 1; i < candidate.size() && j < typed.size(); ++i)
        if (same(candidate[i], typed[j])) ++j;
    if (j < typed.size()) return -1;
    if (candidate.starts_with(typed)) return 3;
    bool prefix = typed.size() <= candidate.size();
    for (std::size_t i = 0; prefix && i < typed.size(); ++i) prefix = same(candidate[i], typed[i]);
    if (prefix) return 2;
    // Contiguous from a word start, or every typed character at a word start.
    for (std::size_t i = first; i + typed.size() <= candidate.size(); ++i) {
        if (!wordStartAt(candidate, i) || !same(candidate[i], typed[0])) continue;
        std::size_t k = 1;
        while (k < typed.size() && same(candidate[i + k], typed[k])) ++k;
        if (k == typed.size()) return 1;
    }
    j = 0;
    for (std::size_t i = first; i < candidate.size() && j < typed.size(); ++i)
        if (wordStartAt(candidate, i) && same(candidate[i], typed[j])) ++j;
    return j == typed.size() ? 1 : 0;
}

}  // namespace detail

// ---- the list ------------------------------------------------------------------------------------

namespace {

// A ListView that never takes the focus, so typing goes on in the TextEdit.
//
// Accessibility: a List (rowCount: the shown items) whose rows in view are its parts (part i is
// the row first + i, first being the top row in view): ListItem, named by the item's label,
// selectable, selected while current (the highlighted item), rowIndex the row. The bound row
// widgets are left out (the parts stand for them). Layer 4e's Task 6 gives every ItemView the
// same parts; then only the List role and the selected-is-current rule are this class's own.
class CompletionList final : public ListView {
public:
    bool focusable() const override { return false; }
    bool focusOnPress() const override { return false; }

protected:
    void describeAccessibility(AccessInfo& out) const override {
        ListView::describeAccessibility(out);
        out.role = AccessRole::List;
        out.rowCount = static_cast<int>(count());
    }
    int accessibilityPartCount() const override {
        const auto [first, end] = rowsInView();
        return static_cast<int>(end - first);
    }
    void describeAccessibilityPart(int index, AccessInfo& out) const override {
        const std::size_t row = rowsInView().first + static_cast<std::size_t>(index);
        out.role = AccessRole::ListItem;
        if (const ListModel* m = model()) out.name = m->text(row, 0);
        out.rowIndex = static_cast<int>(row);
        out.states.selectable = true;
        out.states.selected = currentIndex() == row;
    }
    Rect accessibilityPartRect(int index) const override {
        return itemRect(rowsInView().first + static_cast<std::size_t>(index));
    }
    bool accessibilityHidesChildren() const override { return true; }

private:
    // The rows [first, end) the view shows, as of the last layout (the popup is not transformed:
    // itemRect's window units are the frame of bounds()).
    std::pair<std::size_t, std::size_t> rowsInView() const {
        const std::size_t n = count();
        const float rh = rowHeight();
        if (n == 0 || !(rh > 0)) return {0, 0};
        const Rect b = bounds();
        const float top = itemRect(0).y;  // row 0's top at the current offset
        const auto rowAt = [&](float y, bool up) {
            const float r = std::max(0.f, (y - top) / rh);
            return std::min(n, static_cast<std::size_t>(up ? std::ceil(r) : std::floor(r)));
        };
        const std::size_t first = rowAt(b.y, false);
        return {first, std::max(first, rowAt(b.y + b.h, true))};
    }
};

constexpr float kListWidth = 240;

// The start of the identifier that ends at the end of `text` (text.size() when there is none).
std::size_t identStartBefore(std::string_view text) {
    std::size_t b = text.size();
    while (b > 0 && detail::isIdentByte(static_cast<unsigned char>(text[b - 1]))) --b;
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

// The text an item inserts (a snippet's source), its line breaks normalised.
std::string insertTextOf(const CompletionItem& item) {
    return normalisedBreaks(item.insertText.empty() ? item.label : item.insertText);
}

// Where the byte `offset` of `text` (inserted at `at`) is; `breaks` are the offsets of its '\n's.
TextPosition positionIn(TextPosition at, const std::vector<std::size_t>& breaks, std::size_t offset) {
    const auto k = static_cast<std::size_t>(std::lower_bound(breaks.begin(), breaks.end(), offset) - breaks.begin());
    if (k == 0) return {at.line, at.column + offset};
    return {at.line + k, offset - (breaks[k - 1] + 1)};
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

bool CodeEditor::Impl::Plugin::textInput(TextEdit& edit, std::string_view text) {
    if (!ed || !ed->te) return false;
    Impl* d = ed;
    d->comp.typed = true;
    d->sig.typed = text.empty() ? 0 : text.back();  // a signature trigger, ')'
    // Forgotten when the event ends (a later plug-in may consume the text without editing; an
    // edit made as input afterwards is not typing). Posted jobs run after the events are routed.
    const std::uint64_t serial = ++d->typedSerial;
    if (Context* c = edit.context())
        c->post([d, a = d->alive, serial] {
            if (!*a || d->typedSerial != serial) return;
            d->comp.typed = false;
            d->sig.typed = 0;
        });
    return false;
}

void CodeEditor::Impl::Plugin::edited(TextEdit&) {
    if (!ed || !ed->te) return;
    Impl* d = ed;
    const auto a = d->alive;
    const bool typed = d->comp.typed;
    const char ch = std::exchange(d->sig.typed, '\0');
    d->completionEdited();
    if (*a && d->te) d->cardsEdited(typed, ch);
}

void CodeEditor::Impl::Plugin::selectionChanged(TextEdit&) {
    if (!ed || !ed->te) return;
    Impl* d = ed;
    const auto a = d->alive;
    d->completionSelectionChanged();
    if (*a && d->te) d->cardsSelectionChanged();
}

bool CodeEditor::Impl::completionKey(const KeyEvent& k) {
    comp.typed = false;  // a key starts a new event; its text input (if any) comes after
    const auto a = alive;
    if (te->readOnly()) {  // no completion in read-only (the keys are the host's)
        if (comp.active) {
            Guard g(te);
            endCompletion();
            flushOrThrow();
        }
        return false;
    }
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
    long by = 0;
    switch (k.key) {
        case Key::Down: by = 1; break;
        case Key::Up: by = -1; break;
        case Key::PageDown: by = page; break;
        case Key::PageUp: by = -page; break;
        case Key::Enter:
        case Key::Tab: break;
        default: return false;
    }
    Guard g(te);
    // A caret moved by code since (no hook saw it): the list closes, or follows the caret within
    // the word, before a key acts on it; a closed list leaves the key to the TextEdit.
    filterCompletion(false);
    if (!*a || !te || !self.completionOpen()) return false;
    if (by != 0) {
        moveCompletionHighlight(by);
        return true;
    }
    acceptCompletion(comp.list && comp.list->currentIndex() ? *comp.list->currentIndex() : 0);
    return true;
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
    const auto end = [this] {
        if (!comp.active) return;
        endCompletion();
        flushOrThrow();
    };
    if (comp.choice) endCompletion();  // typing over a choice: completion as anywhere
    const TextSelection& p = te->selections()[te->primary()];
    if (!p.range().empty() || p.caret.column == 0) return end();
    const TextPosition caret = p.caret;
    readBeforeCaret(caret);
    if (comp.text.empty() || comp.textFrom + comp.text.size() != caret.column) return end();
    const char last = comp.text.back();
    const bool ident = detail::isIdentByte(static_cast<unsigned char>(last));
    const std::size_t ws = wordStartRead();
    const TextPosition start{caret.line, ws};
    if (ident && comp.active && comp.start == start) {
        // The same word: filtered locally (the best match highlighted); the services a trigger
        // character did not ask are asked once, and those whose answer was incomplete again.
        filterCompletion(false, true);
        if (!*a || !te || !comp.active) return;
        if (!comp.askedAll) {
            comp.askedAll = true;
            std::vector<const Service*> others;
            for (const auto& e : services)
                if (std::find(comp.triggered.begin(), comp.triggered.end(), e.get()) == comp.triggered.end())
                    others.push_back(e.get());
            if (!others.empty()) askCompletion(TriggerKind::Invoked, {}, &others);
            if (!*a || !te || !comp.active) return;
        }
        std::vector<const Service*> again;
        for (const auto& e : services)
            if (e->answered && e->incomplete) again.push_back(e.get());
        if (!again.empty()) askCompletion(TriggerKind::Incomplete, {}, &again);
        return;
    }
    // Typing inside a string or comment asks nothing (Primary+Space still does).
    if (inStringOrComment({caret.line, caret.column - 1})) return end();
    // Trigger characters, read from each service now (P10): those services are asked.
    const std::uint64_t revision = te->document().revision();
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
        comp.askedAll = false;
        comp.triggered = triggered;
        if (!askCompletion(TriggerKind::Character, std::string(1, last), &triggered) && *a && te) endCompletion();
        return;
    }
    if (!ident) return end();
    if (ws >= comp.textFrom && detail::isDigit(static_cast<unsigned char>(comp.text[ws - comp.textFrom])))
        return end();  // a number, not a word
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
    if (te->readOnly()) return false;
    const auto a = alive;
    const TextPosition caret = te->caret();
    readBeforeCaret(caret);
    startCompletion({caret.line, wordStartRead()}, true);
    const bool asked = askCompletion(TriggerKind::Invoked, {}, nullptr);
    if (!asked && *a && te) endCompletion();
    return asked;
}

void CodeEditor::Impl::startCompletion(TextPosition start, bool invoked) {
    endCompletion();
    comp.active = true;
    comp.invoked = invoked;
    comp.start = start;
    comp.askedAll = true;
    comp.triggered.clear();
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
            // The request's revision, read by the answer (a rebuilt request moves it).
            const auto revision = std::make_shared<std::uint64_t>(req.revision);
            Reply<CompletionResult> reply = makeReply<CompletionResult>(
                e->completion, [this, raw, serial, revision](CompletionResult&& r) {
                    onCompletionAnswer(*raw, serial, *revision, std::move(r));
                });
            asked = true;
            // The superseded reply's on-stale callback, before the new request.
            if (!flushStale(error)) break;
            if (!te || info != req.doc || comp.serial != serial || e->removed || !e->open) break;
            if (te->document().revision() != req.revision) {
                // An on-stale callback (or an earlier service's request) edited the document and
                // the session goes on: the request is made again at the primary caret, so no
                // service gets a request older than the document.
                static_cast<Request&>(req) = request(te->caret());
                *revision = req.revision;
            }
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
    readBeforeCaret(p.caret);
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
    s.itemsGen = ++comp.gens;
    s.incomplete = r.incomplete;
    s.answered = true;
    mergeCompletion();
    filterCompletion(false);  // the highlighted item stays highlighted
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
        for (std::size_t i = 0; i < e->items.size(); ++i) {
            const CompletionItem& item = e->items[i];
            if (comp.entries.size() >= kMaxCompletionItems) return;
            std::string key = item.label;
            key += '\0';
            key += item.insertText.empty() ? item.label : item.insertText;
            if (!seen.insert(std::move(key)).second) continue;
            comp.entries.push_back({&item, e->itemsRevision, e->itemsGen, i});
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

// ---- reading the document -----------------------------------------------------------------------

void CodeEditor::Impl::readBeforeCaret(TextPosition caret) {
    const TextDocument& doc = te->document();
    const std::size_t from = caret.column > kWordWindow ? caret.column - kWordWindow : 0;
    const TextPosition start = doc.clamp({caret.line, from});  // a code-point boundary
    comp.textFrom = start.column;
    comp.text = doc.text({start, caret});
    stats.completionBytesRead += comp.text.size();
}

std::size_t CodeEditor::Impl::wordStartRead() const { return comp.textFrom + identStartBefore(comp.text); }

bool CodeEditor::Impl::inCompletionWord(TextPosition caret) const {
    if (caret.line != comp.start.line || caret.column < comp.start.column) return false;
    if (comp.textFrom + comp.text.size() != caret.column) return false;
    const std::size_t ws = wordStartRead();
    // A word longer than the window: its bytes in the window are all identifier bytes.
    return ws == comp.start.column || (ws == comp.textFrom && comp.textFrom > comp.start.column);
}

bool CodeEditor::Impl::inStringOrComment(TextPosition p) const {
    if (!highlighter) return false;
    for (const TextSpan& sp : te->lineSpans(highlighter->layer(), p.line)) {
        if (sp.begin > p.column) break;
        if (p.column < sp.end) {
            const std::string_view name = te->spanClassName(sp.cls);
            return name == "string" || name == "escape" || name == "comment";
        }
    }
    return false;
}

// ---- filtering and the list -------------------------------------------------------------------------

std::size_t CodeEditor::Impl::shownRowOf(std::uint64_t gen, std::size_t index) const {
    for (std::size_t r = 0; r < comp.shown.size(); ++r) {
        const CompletionEntry& e = comp.entries[comp.shown[r].entry];
        if (e.gen == gen && e.index == index) return r;
    }
    return static_cast<std::size_t>(-1);
}

void CodeEditor::Impl::filterCompletion(bool deletion, bool resetHighlight) {
    if (!comp.active || !te) return;
    const TextSelection& p = te->selections()[te->primary()];
    if (comp.choice) {  // a snippet choice's list: until the selection or the text changes
        if (p == comp.choiceSel && te->document().revision() == comp.choiceRevision) return;
        endCompletion();
        return flushOrThrow();
    }
    const TextPosition caret = p.caret;
    const std::uint64_t revision = te->document().revision();
    if (p.range().empty() && comp.filtered && comp.filteredCaret == caret && comp.filteredRevision == revision &&
        !resetHighlight)
        return;  // nothing moved since the last filter: nothing read
    readBeforeCaret(caret);
    if (!p.range().empty() || !inCompletionWord(caret)) {
        endCompletion();
        return flushOrThrow();
    }
    const std::string_view typed = comp.start.column >= comp.textFrom
                                       ? std::string_view(comp.text).substr(comp.start.column - comp.textFrom)
                                       : std::string_view(comp.text);  // a word longer than the window
    if (typed.empty() && deletion && !comp.invoked) {
        endCompletion();
        return flushOrThrow();
    }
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
    // The highlighted item stays highlighted (a late answer, a caret move), unless typing: then
    // the best match is.
    std::size_t row = 0;
    if (!resetHighlight && comp.highlighted) {
        const std::size_t r = shownRowOf(comp.highlightGen, comp.highlightIndex);
        if (r < comp.shown.size()) row = r;
    }
    if (comp.model) comp.model->changed();
    if (comp.shown.empty()) return hideCompletionList();  // the session goes on: more typing may match
    showCompletionList();
    selectCompletionRow(row);
}

void CodeEditor::Impl::showCompletionList() {
    if (!ensureCompletionPopup()) return;
    comp.wantOpen = false;
    if (!comp.popup->isOpen() && !te->openPopupAt(*comp.popup, comp.start)) {
        comp.wantOpen = true;  // the word's row is not laid out yet: retried after the layout
        return;
    }
    // Popup flips to the side with more room and clamps its height to it on every layout, so
    // the list never covers the word's line (the rows beyond are scrolled).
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
    detail.setVisible(false, Transition::Immediate);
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
        // A double click: the accept runs as an input event (TextEdit::runAsInputEvent), like
        // the keyboard's (edited, the caret revealed, one undo step with the typing).
        if (!te || !self.completionOpen() || key >= comp.shown.size()) return;
        Guard g(te);
        const auto a = alive;
        const CompletionEntry& e = comp.entries[comp.shown[static_cast<std::size_t>(key)].entry];
        const std::uint64_t gen = e.gen;
        const std::size_t index = e.index;
        filterCompletion(false);  // a caret moved by code closes the list first
        if (!*a || !te || !self.completionOpen()) return;
        const std::size_t row = shownRowOf(gen, index);
        if (row >= comp.shown.size()) return;
        te->runAsInputEvent([this, row] { acceptCompletion(row); });
    });
    comp.current = list.currentChanged.connect([this](std::optional<ItemKey> key) {
        if (key && *key < comp.shown.size()) {  // a key move, a row press, a selection by the editor
            const CompletionEntry& e = comp.entries[comp.shown[static_cast<std::size_t>(*key)].entry];
            comp.highlighted = true;
            comp.highlightGen = e.gen;
            comp.highlightIndex = e.index;
        }
        updateCompletionDetail();
    });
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
    if (p) p->remove(Transition::Immediate);  // an open popup removed closes without emitting closed
}

void CodeEditor::Impl::selectCompletionRow(std::size_t row) {
    if (!comp.list || row >= comp.shown.size()) return;
    comp.list->setCurrent(row);
    ItemSelection s;
    s.add(row, row);
    comp.list->setSelection(std::move(s));
    comp.list->scrollToIndex(row);
    const CompletionEntry& e = comp.entries[comp.shown[row].entry];
    comp.highlighted = true;
    comp.highlightGen = e.gen;
    comp.highlightIndex = e.index;
    updateCompletionDetail();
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
        if (comp.detail->visible()) comp.detail->setVisible(false, Transition::Immediate);
        return;
    }
    if (comp.detail->text() != *d) comp.detail->setText(*d);
    if (!comp.detail->visible()) comp.detail->setVisible(true, Transition::Immediate);
}

void CodeEditor::Impl::endCompletion() {
    comp.active = false;
    comp.invoked = false;
    ++comp.serial;
    comp.filtered = false;
    comp.highlighted = false;
    comp.askedAll = true;
    comp.triggered.clear();
    for (const auto& e : services) stale(e->completion);
    const bool shown = !comp.shown.empty();
    comp.shown.clear();
    comp.entries.clear();
    if (shown && comp.model) comp.model->changed();  // before the answers they point into go
    comp.choice = false;
    comp.choiceItems.clear();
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

// At the primary caret the item's text replaces the typed prefix, or the item's range when the
// answer is for the current revision (P11) and the range holds the prefix (from the word start to
// the caret, on its line); only then do its additional edits apply (those clashing with a
// replacement are dropped). At each other caret: its selection is replaced by the text; else,
// when the bytes before it are the primary's typed prefix, they are replaced; otherwise the text
// after that prefix is inserted. One applyEdits with EditMerge::Typing: one undo step with the
// typing it completes.
void CodeEditor::Impl::acceptCompletion(std::size_t row) {
    if (!te || !comp.active || row >= comp.shown.size()) return;
    const auto a = alive;
    const CompletionEntry entry = comp.entries[comp.shown[row].entry];
    const CompletionItem item = *entry.item;  // the session's end frees the answers
    const bool choice = comp.choice;            // a snippet choice: its own undo step
    const TextPosition start = comp.start;
    const TextDocument& doc = te->document();
    const bool current = entry.revision == doc.revision();
    endCompletion();

    struct Edit {
        TextRange r;
        std::string text;
        std::size_t selection;  // the caret it places, or npos for an additional edit
        std::vector<SnippetStop> stops{};  // a snippet's, in `text`
    };
    constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    const std::vector<TextSelection> sels = te->selections();
    const std::size_t primary = te->primary();
    const TextPosition caret = sels[primary].caret;
    // A snippet item inserts its expansion (each line after the first indented as the caret's
    // line), and a session walks its stops; a new snippet ends the session running.
    std::vector<std::size_t> parents;
    std::vector<std::pair<std::size_t, std::vector<std::string>>> choices;
    const Snippet expanded = item.snippet ? detail::parseSnippet(insertTextOf(item), &parents, &choices)
                                          : Snippet{insertTextOf(item), {}};
    if (item.snippet) endSnippet();
    const std::string& text = expanded.text;
    // The primary's typed prefix.
    readBeforeCaret(caret);
    const std::string prefix =
        start.line == caret.line && start.column >= comp.textFrom && start.column <= caret.column
            ? comp.text.substr(start.column - comp.textFrom)
            : std::string();
    const TextRange word{{caret.line, caret.column - prefix.size()}, caret};
    const Snippet rest = text.starts_with(prefix) ? detail::dropSnippetPrefix(expanded, prefix.size()) : expanded;
    const bool multiline = item.snippet && text.find('\n') != std::string::npos;
    // A caret's edit of `piece` at `r`: a multi-line snippet indented as r's line is, its later
    // lines' leading tabs in the editor's indent unit.
    const std::string unit = te->indentUsingSpaces() ? std::string(static_cast<std::size_t>(te->indentWidth()), ' ')
                                                     : std::string("\t");
    const auto caretEdit = [&](TextRange r, const Snippet& piece, std::size_t i) {
        if (!multiline) return Edit{r, piece.text, i, piece.stops};
        Snippet indented = detail::indentSnippet(piece, indentBefore(r.start), unit);
        return Edit{r, std::move(indented.text), i, std::move(indented.stops)};
    };
    std::vector<Edit> edits;
    edits.reserve(sels.size() + item.additionalEdits.size());
    for (std::size_t i = 0; i < sels.size(); ++i) {
        const TextSelection& s = sels[i];
        if (i == primary) {
            TextRange r = word;
            if (current && item.range) {
                const TextRange given = clamped(*item.range, doc);
                if (given.start.line == caret.line && given.end.line == caret.line && given.start <= word.start &&
                    word.end <= given.end)
                    r = given;
            }
            edits.push_back(caretEdit(r, expanded, i));
        } else if (!s.range().empty()) {
            edits.push_back(caretEdit(s.range(), expanded, i));
        } else {
            readBeforeCaret(s.caret);
            if (comp.text.size() >= prefix.size() && comp.text.ends_with(prefix))
                edits.push_back(caretEdit({{s.caret.line, s.caret.column - prefix.size()}, s.caret}, expanded, i));
            else
                edits.push_back(caretEdit({s.caret, s.caret}, rest, i));
        }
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
    // column change), and a snippet's stops there, per caret in document order (each insertion's
    // end is its $0 when it has none).
    std::vector<TextSelection> after(sels.size());
    std::vector<TextReplace> replaces;
    std::vector<TextRange> expected;
    std::vector<SnippetRange> stops;
    replaces.reserve(edits.size());
    expected.reserve(edits.size());
    long lineDelta = 0, colDelta = 0;
    std::size_t lastLine = kNone;
    std::vector<std::size_t> breaks;
    for (Edit& e : edits) {
        TextPosition at{static_cast<std::size_t>(static_cast<long>(e.r.start.line) + lineDelta), e.r.start.column};
        if (e.r.start.line == lastLine) at.column = static_cast<std::size_t>(static_cast<long>(at.column) + colDelta);
        breaks.clear();
        for (std::size_t i = 0; i < e.text.size(); ++i)
            if (e.text[i] == '\n') breaks.push_back(i);
        const TextPosition end = positionIn(at, breaks, e.text.size());
        if (e.selection != kNone) {
            after[e.selection] = {end, end};
            if (item.snippet) {
                const std::size_t base = stops.size();
                bool final = false;
                for (std::size_t j = 0; j < e.stops.size(); ++j) {
                    const SnippetStop& st = e.stops[j];
                    final = final || st.number == 0;
                    SnippetRange r;
                    r.number = st.number;
                    r.range = {positionIn(at, breaks, st.begin), positionIn(at, breaks, st.end)};
                    r.copy = e.selection;
                    if (j < parents.size() && parents[j] != kNone) r.parent = base + parents[j];
                    stops.push_back(r);
                }
                if (!final) {
                    SnippetRange r;
                    r.range = {end, end};
                    r.copy = e.selection;
                    stops.push_back(r);
                }
            }
        }
        lineDelta += static_cast<long>(breaks.size()) - static_cast<long>(e.r.end.line - e.r.start.line);
        lastLine = e.r.end.line;
        colDelta = static_cast<long>(end.column) - static_cast<long>(e.r.end.column);
        expected.push_back({at, end});
        replaces.push_back({e.r, std::move(e.text)});
    }
    std::vector<TextRange> got;
    if (choice) te->document().breakUndoMerge();
    try {
        got = te->applyEdits(std::move(replaces), std::move(after), EditMerge::Typing);
    } catch (...) {
        std::exception_ptr ignored;  // the edit's exception wins
        if (*a) flushStale(ignored);
        throw;
    }
    // The session starts only on the text as inserted (host code in a change handler may have
    // edited or replaced the document meanwhile).
    if (*a && te && item.snippet && got == expected && Impl::current()) startSnippet(std::move(stops), primary, std::move(choices));
    if (*a) flushOrThrow();
}

std::string CodeEditor::Impl::indentBefore(TextPosition at) {
    const TextDocument& doc = te->document();
    std::string ws;
    std::size_t col = 0;
    while (col < at.column) {
        const std::size_t to = std::min(at.column, col + kWordWindow);
        const std::string chunk = doc.text({{at.line, col}, {at.line, to}});
        stats.completionBytesRead += chunk.size();
        std::size_t n = 0;
        while (n < chunk.size() && (chunk[n] == ' ' || chunk[n] == '\t')) ++n;
        ws.append(chunk, 0, n);
        if (n < chunk.size() || chunk.empty()) break;
        col = to;
    }
    return ws;
}

// A snippet choice stop entered: its options, shown in order (no request, no filtering).
void CodeEditor::Impl::openChoiceList(const std::vector<std::string>& options) {
    if (options.empty() || te->readOnly()) return;
    endCompletion();
    const TextSelection& p = te->selections()[te->primary()];
    const TextRange r = p.range();
    if (r.start.line != r.end.line) return;  // the list replaces a stop on one line
    comp.active = comp.invoked = comp.choice = true;
    comp.start = r.start;
    comp.choiceSel = p;
    comp.choiceRevision = te->document().revision();
    const std::size_t n = std::min(options.size(), kMaxCompletionItems);
    comp.choiceItems.clear();
    comp.choiceItems.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        CompletionItem item;
        item.label = options[i];
        item.insertText = options[i];
        item.range = r;
        comp.choiceItems.push_back(std::move(item));
    }
    const std::uint64_t gen = ++comp.gens;
    for (std::size_t i = 0; i < n; ++i) {
        comp.entries.push_back({&comp.choiceItems[i], comp.choiceRevision, gen, i});
        comp.shown.push_back({0, static_cast<std::uint32_t>(i)});
    }
    comp.filtered = true;
    comp.filteredCaret = p.caret;
    comp.filteredRevision = comp.choiceRevision;
    if (comp.model) comp.model->changed();
    showCompletionList();
    if (comp.active && comp.list) selectCompletionRow(0);
}

}  // namespace wb::code
