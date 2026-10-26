// TextEdit's find and replace: the bar (TextFindBar, its toggles and fields), the sliced search
// that keeps the matches, Next and Previous, Replace and Replace All.
#include <algorithm>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <utility>

#include "text_edit_detail.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace detail {

// A find bar toggle ("Aa", "W", ".*"): a Button that flips its Checked state when activated.
class FindToggle : public Button {
public:
    explicit FindToggle(std::string text) : Button(std::move(text)) {}
    bool on() const { return (state() & Checked) != 0; }
    void setOn(bool v) { setCheckedState(v); }
    std::string_view typeName() const override { return "FindToggle"; }

protected:
    void activate() override {
        setOn(!on());
        Button::activate();
    }
};

// The bar's find and replace fields: a TextField (same typeName and theming) that first offers
// the keys TextField would take for itself (Enter with modifiers submits there) to `keys`.
class FindField : public TextField {
public:
    std::function<bool(const KeyEvent&)> keys;

    bool handleEvent(const Event& e) override {
        if (auto* k = std::get_if<KeyEvent>(&e); k && k->down && !composing() && keys && keys(*k)) return true;
        return TextField::handleEvent(e);
    }
};

}  // namespace detail

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kGap = 4;                  // between the bar's rows and their items
constexpr float kStatusMinWidth = 96;      // so the bar's width barely moves as the count changes
constexpr std::size_t kSeedMaxBytes = 1000;  // the longest selection openFind takes as find text

// Sets a flag for a scope (exceptions included).
struct FlagScope {
    bool& flag;
    bool old;
    FlagScope(bool& f, bool v) : flag(f), old(f) { flag = v; }
    ~FlagScope() { flag = old; }
    FlagScope(const FlagScope&) = delete;
    FlagScope& operator=(const FlagScope&) = delete;
};

bool startBefore(const TextRange& m, TextPosition p) { return m.start < p; }

// `text` as a regular expression that matches it literally.
std::string escapeRegex(std::string_view text) {
    std::string out;
    for (char c : text) {
        if (std::string_view("\\.[](){}*+?^$|").find(c) != std::string_view::npos) out += '\\';
        out += c;
    }
    return out;
}

bool focusWithin(const Widget& w) {
    if (w.hasFocus()) return true;
    for (const auto& c : w.children())
        if (focusWithin(*c)) return true;
    return false;
}

}  // namespace

// Runs a bar action as input of the editor: selectionChanged when the selections changed, then
// edited.
template <class F>
void TextEdit::Impl::barAction(F&& f) {
    std::optional<Context::DispatchGuard> guard;  // a handler may remove this editor
    if (Context* c = self.context()) guard.emplace(*c);
    const std::vector<TextSelection> before = sels;
    f();
    if (sels != before) self.selectionChanged.emit();
    flushEdited();
}

// ---- the bar ----------------------------------------------------------------------------------

TextFindBar::TextFindBar(Passkey, TextEdit& owner) : owner_(owner) {
    TextEdit::Impl& d = *owner_.impl_;
    // Every action runs as input of the editor: selectionChanged and edited follow it.
    auto act = [&d](auto f) { return [&d, f] { d.barAction([&d, f] { f(d); }); }; };

    findRow_ = &add<Row>();
    findRow_->setSpacing(kGap);
    auto& find = findRow_->add<detail::FindField>();
    find_ = &find;
    find.setPlaceholder("Find");
    find.layout().stretch = 1;
    const char* const toggleText[3] = {"Aa", "W", ".*"};
    const char* const toggleTip[3] = {"Match case (Alt+C)", "Whole word (Alt+W)", "Regular expression (Alt+R)"};
    for (int i = 0; i < 3; ++i) {
        auto& t = findRow_->add<detail::FindToggle>(toggleText[i]);
        t.setTooltip(toggleTip[i]);
        t.onClick([&d] { d.applyBarPattern(); });
        toggles_[i] = &t;
    }
    findRow_->add<Button>("×").setTooltip("Close (Escape)").onClick([this] { owner_.closeFind(); });

    navRow_ = &add<Row>();
    navRow_->setSpacing(kGap);
    status_ = &navRow_->add<Label>("");
    status_->layout().stretch = 1;
    status_->layout().minSize.w = kStatusMinWidth;
    status_->layout().crossAlign = Align::Center;
    navRow_->add<Button>("↑")
        .setTooltip("Previous match (Shift+Enter)")
        .onClick(act([](TextEdit::Impl& e) { e.findStep(false); }));
    navRow_->add<Button>("↓")
        .setTooltip("Next match (Enter)")
        .onClick(act([](TextEdit::Impl& e) { e.findStep(true); }));

    replaceRow_ = &add<Row>();
    replaceRow_->setSpacing(kGap);
    auto& replace = replaceRow_->add<detail::FindField>();
    replace_ = &replace;
    replace.setPlaceholder("Replace");
    replace.layout().stretch = 1;
    replaceRow_->add<Button>("Replace")
        .setTooltip("Replace (Enter)")
        .onClick(act([this](TextEdit::Impl& e) { e.replaceCurrent(replace_->text()); }));
    replaceRow_->add<Button>("Replace All")
        .setTooltip("Replace all (Ctrl+Alt+Enter)")
        .onClick(act([this](TextEdit::Impl& e) { e.replaceAll(replace_->text()); }));
    replaceRow_->setVisible(false);

    find.onChange([&d](const std::string&) {
        d.find.note.clear();
        Context* c = d.self.context();
        if (!c) return;
        // Debounced: the pattern is applied once the edits pause.
        c->cancelTimer(std::exchange(d.find.debounceTimer, TimerId::Invalid));
        d.find.debounceTimer = c->addTimer(TextEdit::kFindDebounceSeconds, [&d] {
            d.find.debounceTimer = TimerId::Invalid;
            d.applyBarPattern();
            d.searchSlice(TextEdit::kFindFrameSteps);  // the visible lines show at once
            d.armSearch();
        });
    });
    find.onSubmit([act](const std::string&) { act([](TextEdit::Impl& e) { e.findStep(true); })(); });
    replace.onSubmit(
        [this, act](const std::string&) { act([this](TextEdit::Impl& e) { e.replaceCurrent(replace_->text()); })(); });
    // P16: what TextField would take for itself (Enter with modifiers submits there).
    find.keys = [this, act](const KeyEvent& k) {
        const bool primaryAlt = (k.mods.ctrl || k.mods.super) && k.mods.alt;
        if (k.key == Key::Enter && primaryAlt) {
            act([this](TextEdit::Impl& e) { e.replaceAll(replace_->text()); })();
            return true;
        }
        if ((k.key == Key::Enter && k.mods.shift && !k.mods.ctrl && !k.mods.super && !k.mods.alt) ||
            (k.key == Key::F3 && !k.mods.ctrl && !k.mods.super && !k.mods.alt)) {
            const bool forward = k.key == Key::F3 && !k.mods.shift;
            act([forward](TextEdit::Impl& e) { e.findStep(forward); })();
            return true;
        }
        return false;
    };
    replace.keys = [this, act](const KeyEvent& k) {
        if (k.key == Key::Enter && (k.mods.ctrl || k.mods.super) && k.mods.alt) {
            act([this](TextEdit::Impl& e) { e.replaceAll(replace_->text()); })();
            return true;
        }
        if (k.key == Key::F3 && !k.mods.ctrl && !k.mods.super && !k.mods.alt) {
            const bool forward = !k.mods.shift;
            act([forward](TextEdit::Impl& e) { e.findStep(forward); })();
            return true;
        }
        return false;
    };
}

TextFindBar::~TextFindBar() = default;

void TextFindBar::showReplace(bool on) {
    if (on == replaceShown_) return;
    // Hiding the row that holds the focus would leave nothing focused.
    if (!on && focusWithin(*replaceRow_)) find_->focus();
    replaceShown_ = on;
    replaceRow_->setVisible(on);
    invalidateLayout();
}

void TextFindBar::showOptions(SearchOptions o) {
    static_cast<detail::FindToggle*>(toggles_[0])->setOn(o.caseSensitive);
    static_cast<detail::FindToggle*>(toggles_[1])->setOn(o.wholeWord);
    static_cast<detail::FindToggle*>(toggles_[2])->setOn(o.regex);
}

SearchOptions TextFindBar::options() const {
    auto on = [&](int i) { return static_cast<const detail::FindToggle*>(toggles_[i])->on(); };
    return {.caseSensitive = on(0), .wholeWord = on(1), .regex = on(2)};
}

bool TextFindBar::navInline(float contentWidth) {
    const Size a = findRow_->measureCached({kInf, kInf});
    const Size n = navRow_->measureCached({kInf, kInf});
    return a.w + kGap + n.w <= contentWidth;
}

Size TextFindBar::measure(Size available) {
    const Insets pad = style().padding;
    const Size a = findRow_->measureCached({kInf, kInf});
    const Size n = navRow_->measureCached({kInf, kInf});
    const bool inl = navInline(available.w - pad.left - pad.right);
    float w = inl ? a.w + kGap + n.w : std::max(a.w, n.w);
    float h = inl ? std::max(a.h, n.h) : a.h + kGap + n.h;
    if (replaceShown_) {
        const Size r = replaceRow_->measureCached({kInf, kInf});
        w = std::max(w, r.w);
        h += kGap + r.h;
    }
    return {w + pad.left + pad.right, h + pad.top + pad.bottom};
}

void TextFindBar::arrange(Rect r) {
    Widget::arrange(r);
    const Rect box = r.inset(style().padding);
    const Size a = findRow_->measureCached({kInf, kInf});
    const Size n = navRow_->measureCached({kInf, kInf});
    const bool inl = navInline(box.w);
    const float row1 = inl ? std::max(a.h, n.h) : a.h;
    if (inl) {
        findRow_->arrangeCached({box.x, box.y, std::max(0.f, box.w - kGap - n.w), row1});
        navRow_->arrangeCached({box.x + box.w - n.w, box.y, n.w, row1});
    } else {
        findRow_->arrangeCached({box.x, box.y, box.w, row1});
    }
    float y = box.y + row1 + kGap;
    if (replaceShown_) {
        const Size rs = replaceRow_->measureCached({kInf, kInf});
        replaceRow_->arrangeCached({box.x, y, box.w, rs.h});
        y += rs.h + kGap;
    }
    if (!inl) navRow_->arrangeCached({box.x, y, box.w, n.h});
}

bool TextFindBar::handleEvent(const Event& e) {
    // A press on the bar's background never reaches the text below it.
    if (auto* p = std::get_if<PointerEvent>(&e)) return p->action != PointerAction::Leave;
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down) return false;
    TextEdit::Impl& d = *owner_.impl_;
    const bool primary = (k->mods.ctrl || k->mods.super) && !k->mods.alt;
    const bool altOnly = k->mods.alt && !k->mods.ctrl && !k->mods.super && !k->mods.shift;
    switch (k->key) {
    case Key::Escape:
        owner_.closeFind();
        return true;
    case Key::F:
        if (!primary) return false;
        find_->selectAll();
        find_->focus();
        return true;
    case Key::H:
        if (!primary) return false;
        if (d.readOnly) {
            find_->selectAll();
            find_->focus();
            return true;
        }
        showReplace(true);
        replace_->selectAll();
        replace_->focus();
        return true;
    case Key::C:
    case Key::W:
    case Key::R: {
        if (!altOnly) return false;
        const int i = k->key == Key::C ? 0 : k->key == Key::W ? 1 : 2;
        auto* t = static_cast<detail::FindToggle*>(toggles_[i]);
        t->setOn(!t->on());
        d.applyBarPattern();
        return true;
    }
    case Key::F3:
        if (k->mods.ctrl || k->mods.super || k->mods.alt) return false;
        d.barAction([&d, fwd = !k->mods.shift] { d.findStep(fwd); });
        return true;
    case Key::Enter:
        if (!((k->mods.ctrl || k->mods.super) && k->mods.alt)) return false;
        d.barAction([this, &d] { d.replaceAll(replace_->text()); });
        return true;
    default: return false;
    }
}

// ---- the search -------------------------------------------------------------------------------

void TextEdit::Impl::cancelFindTimers() {
    if (Context* c = self.context()) {
        c->cancelTimer(std::exchange(find.searchTimer, TimerId::Invalid));
        c->cancelTimer(std::exchange(find.debounceTimer, TimerId::Invalid));
    }
    find.searchTimer = find.debounceTimer = TimerId::Invalid;
}

bool TextEdit::Impl::searchDone() const { return find.pending.empty() && !find.skipped; }

void TextEdit::Impl::armSearch() {
    if (find.searchTimer != TimerId::Invalid || find.pending.empty() || find.matches.size() >= kMaxMatches) return;
    Context* c = self.context();
    if (!c) return;
    // Cancelled with the find state and in the destructor, so the editor is alive when it fires.
    find.searchTimer = c->addTimer(0, [this] {
        find.searchTimer = TimerId::Invalid;
        searchSlice(kFindFrameSteps);
        armSearch();
    });
}

void TextEdit::Impl::findRestart() {
    find.matches.clear();
    find.pending.clear();
    find.skipped = false;
    if (find.active && find.pattern.valid() && !find.pattern.empty()) {
        find.pending.push_back({0, doc->lineCount()});
        armSearch();
    }
    refreshStatus();
    self.invalidatePaint();
}

void TextEdit::Impl::setPattern(std::string text, SearchOptions options) {
    find.pattern = SearchPattern(text, options);
    find.note.clear();
    findRestart();
}

void TextEdit::Impl::applyBarPattern() {
    if (Context* c = self.context()) c->cancelTimer(std::exchange(find.debounceTimer, TimerId::Invalid));
    find.debounceTimer = TimerId::Invalid;
    if (find.bar) setPattern(find.bar->find_->text(), find.bar->options());
}

bool TextEdit::Impl::linePending(std::size_t line) const {
    const auto it = std::upper_bound(find.pending.begin(), find.pending.end(), line,
                                     [](std::size_t l, const auto& iv) { return l < iv.second; });
    return it != find.pending.end() && it->first <= line;
}

void TextEdit::Impl::markSearched(std::size_t a, std::size_t b) {
    if (a >= b) return;
    std::vector<std::pair<std::size_t, std::size_t>> next;
    next.reserve(find.pending.size() + 1);
    for (const auto& [x, y] : find.pending) {
        if (y <= a || x >= b) {
            next.push_back({x, y});
            continue;
        }
        if (x < a) next.push_back({x, a});
        if (y > b) next.push_back({b, y});
    }
    find.pending = std::move(next);
}

SearchResult TextEdit::Impl::searchLines(std::size_t a, std::size_t b, std::uint64_t budget) {
    const std::size_t cap = kMaxMatches > find.matches.size() ? kMaxMatches - find.matches.size() : 0;
    if (cap == 0) {  // at the limit: nothing more is kept
        SearchResult none;
        none.complete = false;
        none.nextLine = a;
        return none;
    }
    SearchResult r = findAll(*doc, find.pattern, a, b - 1, cap, budget);
    const bool limit = !r.complete && r.matches.size() >= cap;
    // Lines [a, done) were searched to their end; at the limit the partial line's matches count
    // too (it stays pending, its matches replaced when it is searched again).
    const std::size_t done = r.complete ? b : r.nextLine;
    const std::size_t keepTo = limit ? done + 1 : done;
    const auto keepEnd = std::partition_point(r.matches.begin(), r.matches.end(),
                                              [&](const TextRange& m) { return m.start.line < keepTo; });
    auto lo = std::lower_bound(find.matches.begin(), find.matches.end(), TextPosition{a, 0}, startBefore);
    auto hi = std::lower_bound(lo, find.matches.end(), TextPosition{keepTo, 0}, startBefore);
    lo = find.matches.erase(lo, hi);
    find.matches.insert(lo, r.matches.begin(), keepEnd);
    markSearched(a, done);
    stats.linesSearched += done - a;
    return r;
}

void TextEdit::Impl::searchRange(std::size_t lo, std::size_t hi, std::uint64_t& left, std::uint64_t full) {
    while (left > 0 && find.matches.size() < kMaxMatches) {
        // The first pending lines in [lo, hi).
        const auto it = std::upper_bound(find.pending.begin(), find.pending.end(), lo,
                                         [](std::size_t l, const auto& iv) { return l < iv.second; });
        if (it == find.pending.end() || it->first >= hi) return;
        const std::size_t a = std::max(it->first, lo), b = std::min(it->second, hi);
        const bool fresh = left >= full;
        const SearchResult r = searchLines(a, b, left);
        left -= std::min(left, r.steps);
        if (r.complete || r.nextLine > a || find.matches.size() >= kMaxMatches) continue;
        // Line a did not finish. With part of the slice spent, it gets a whole slice next time;
        // one that takes more than a whole slice gets kStepBudget once, else is given up.
        if (fresh) {
            const SearchResult big = searchLines(a, a + 1, kStepBudget);
            if (!big.complete && find.matches.size() < kMaxMatches) {
                markSearched(a, a + 1);
                find.skipped = true;
            }
        }
        left = 0;
    }
}

std::pair<std::size_t, std::size_t> TextEdit::Impl::visibleLines() const {
    if (rows.lineCount() != doc->lineCount()) return {0, 0};
    const auto [first, last] = visibleRows();
    if (first >= last) return {0, 0};
    return {rows.lineAtRow(first).first, rows.lineAtRow(last - 1).first + 1};
}

void TextEdit::Impl::searchSlice(std::uint64_t budget) {
    if (!find.active || find.pending.empty()) return;
    std::uint64_t left = budget;
    // The lines in view first, so their highlights show at once; then the rest in order.
    const auto [v0, v1] = visibleLines();
    if (v0 < v1) searchRange(v0, v1, left, budget);
    searchRange(0, std::numeric_limits<std::size_t>::max(), left, budget);
    refreshStatus();
    self.invalidatePaint();
}

void TextEdit::Impl::findAdjust(const TextChange& c) {
    if (!find.active || find.bulk || !find.pattern.valid() || find.pattern.empty()) return;
    const std::size_t bs = c.before.start.line, be = c.before.end.line, ae = c.after.end.line;
    // The changed lines' matches go (they are searched again); the later ones move with the
    // line delta.
    auto lo = std::lower_bound(find.matches.begin(), find.matches.end(), TextPosition{bs, 0}, startBefore);
    auto hi = std::lower_bound(lo, find.matches.end(), TextPosition{be + 1, 0}, startBefore);
    auto it = find.matches.erase(lo, hi);
    if (ae != be) {
        for (; it != find.matches.end(); ++it) {
            it->start.line = it->start.line - be + ae;
            it->end.line = it->end.line - be + ae;
        }
    }
    std::vector<std::pair<std::size_t, std::size_t>> next;
    next.reserve(find.pending.size() + 1);
    for (const auto& [x, y] : find.pending) {
        if (y <= bs) {
            next.push_back({x, y});
        } else if (x > be) {
            next.push_back({x - be + ae, y - be + ae});
        } else {
            if (x < bs) next.push_back({x, bs});
            if (y > be + 1) next.push_back({ae + 1, y - be + ae});
        }
    }
    next.push_back({bs, ae + 1});
    std::sort(next.begin(), next.end());
    find.pending.clear();
    for (const auto& iv : next) {
        if (!find.pending.empty() && iv.first <= find.pending.back().second)
            find.pending.back().second = std::max(find.pending.back().second, iv.second);
        else
            find.pending.push_back(iv);
    }
    armSearch();
    self.invalidatePaint();
}

std::optional<std::size_t> TextEdit::Impl::currentMatch() const {
    const TextRange r = sels[primary].range();
    if (r.empty() || find.matches.empty()) return std::nullopt;
    const auto it = std::lower_bound(find.matches.begin(), find.matches.end(), r.start, startBefore);
    if (it == find.matches.end() || *it != r) return std::nullopt;
    return static_cast<std::size_t>(it - find.matches.begin());
}

bool TextEdit::Impl::findStep(bool forward) {
    if (find.debounceTimer != TimerId::Invalid) applyBarPattern();
    const SearchPattern& p = find.pattern;
    if (!p.valid() || p.empty()) return false;
    find.note.clear();
    const TextRange sel = sels[primary].range();
    auto select = [&](TextRange m) {
        setAll({{m.start, m.end}}, 0);
        revealCaret();
        refreshStatus();
        return true;
    };
    if (!find.active) {
        // Without the highlights (the bar closed): a plain search of the document.
        const auto r = wb::findNext(*doc, p, forward ? sel.end : sel.start, forward, true, kStepBudget);
        return r ? select(*r) : false;
    }
    std::vector<TextRange>& ms = find.matches;
    // The selection's line is searched first, so the list is right around it.
    if (linePending(sel.start.line)) searchLines(sel.start.line, sel.start.line + 1, kStepBudget);
    // Where to search from, consistent with the list: past the current match, and from inside a
    // match (a caret in a word under \w+) to its end (forward) or start (backward).
    TextPosition from = sel.start;
    if (const auto cur = currentMatch()) {
        from = forward ? ms[*cur].end : ms[*cur].start;
    } else {
        const auto up = std::upper_bound(ms.begin(), ms.end(), from,
                                         [](TextPosition q, const TextRange& m) { return q < m.start; });
        if (up != ms.begin()) {
            const TextRange& m = *std::prev(up);
            if (m.start < from && from < m.end) from = forward ? m.end : m.start;
        }
    }
    // The list's candidate, wrapping.
    auto candidate = [&]() -> std::optional<std::size_t> {
        if (ms.empty()) return std::nullopt;
        const auto at = static_cast<std::size_t>(std::lower_bound(ms.begin(), ms.end(), from, startBefore) - ms.begin());
        if (forward) return at < ms.size() ? at : 0;
        return at > 0 ? at - 1 : ms.size() - 1;
    };
    // Lines not searched yet may hold the next match: the document search finds it, and its line
    // joins the list (the lines between hold none).
    std::optional<TextRange> r;
    if (!find.pending.empty()) r = wb::findNext(*doc, p, from, forward, true, kStepBudget);
    if (!r) {
        const auto i = candidate();
        return i ? select(ms[*i]) : false;
    }
    if (linePending(r->start.line)) searchLines(r->start.line, r->start.line + 1, kStepBudget);
    const auto at = std::lower_bound(ms.begin(), ms.end(), r->start, startBefore);
    if (at != ms.end() && at->start == r->start) return select(*at);
    return select(*r);
}

bool TextEdit::Impl::replaceCurrent(std::string_view replacement) {
    if (readOnly) return false;
    if (find.debounceTimer != TimerId::Invalid) applyBarPattern();
    const SearchPattern& p = find.pattern;
    if (!p.valid() || p.empty()) return false;
    find.note.clear();
    const TextRange r = sels[primary].range();
    bool current = !r.empty() && r.start.line == r.end.line;
    if (current && find.active) {
        // An edit elsewhere on its line left the line to be searched again.
        if (linePending(r.start.line)) searchLines(r.start.line, r.start.line + 1, kStepBudget);
        current = currentMatch().has_value();
    }
    std::optional<LineMatch> m;
    std::string line;
    if (current) {
        line = doc->lineText(r.start.line);
        stats.textBytesRead += line.size();
        m = p.find(line, r.start.column);
        current = m && m->begin == r.start.column && m->end == r.end.column;
    }
    if (!current) {
        findStep(true);
        return false;
    }
    edit({{r, p.expand(replacement, line, *m)}}, EditMerge::Never, true);
    findStep(true);
    return true;
}

std::size_t TextEdit::Impl::replaceAll(std::string_view replacement) {
    if (readOnly) return 0;
    if (find.debounceTimer != TimerId::Invalid) applyBarPattern();
    const SearchPattern& p = find.pattern;
    if (!p.valid() || p.empty()) return 0;
    // No match limit; the step budget still applies.
    const SearchResult all = findAll(*doc, p, 0, std::numeric_limits<std::size_t>::max(),
                                     std::numeric_limits<std::size_t>::max(), kStepBudget);
    stats.linesSearched += all.nextLine;
    std::vector<TextReplace> edits;
    edits.reserve(all.matches.size());
    if (p.options().regex && replacement.find('$') != std::string_view::npos) {
        // Expanding groups needs each match's captures: found again from its start.
        std::string text;
        std::size_t lineOf = std::numeric_limits<std::size_t>::max();
        for (const TextRange& r : all.matches) {
            if (r.start.line != lineOf) {
                lineOf = r.start.line;
                doc->lineText(lineOf, text);
                stats.textBytesRead += text.size();
            }
            const auto m = p.find(text, r.start.column);
            edits.push_back({r, m && m->begin == r.start.column && m->end == r.end.column
                                    ? p.expand(replacement, text, *m)
                                    : std::string(replacement)});
        }
    } else {
        for (const TextRange& r : all.matches) edits.push_back({r, std::string(replacement)});
    }
    const std::size_t count = edits.size();
    if (count > 0) {
        // One applyEdits: one undo step. The matches are searched again after it, not per change.
        FlagScope bulk(find.bulk, true);
        edit(std::move(edits), EditMerge::Never, false);
    }
    find.note = "Replaced " + std::to_string(count) + (all.complete ? "" : " (search stopped early)");
    findRestart();
    return count;
}

void TextEdit::Impl::refreshStatus() {
    if (!find.bar) return;
    const SearchPattern& p = find.pattern;
    std::string text;
    bool error = false;
    if (!find.note.empty()) {
        text = find.note;
    } else if (!p.valid()) {
        text = p.error();
        error = true;
    } else if (find.active && !p.empty()) {
        const std::size_t n = find.matches.size();
        const bool done = searchDone();
        const std::string count = std::to_string(n) + (done ? "" : "+");
        if (const auto cur = currentMatch()) text = std::to_string(*cur + 1) + " of " + count;
        else if (n == 0 && done) text = "No results";
        else text = count + (n == 1 && done ? " result" : " results");
    }
    Label& status = *find.bar->status_;
    if (status.text() != text) status.setText(std::move(text));
    const std::string tag = error ? "find-error" : "";
    if (status.tag() != tag) status.setTag(tag);
}

// ---- TextEdit's find API ----------------------------------------------------------------------

TextEdit& TextEdit::openFind(bool withReplace) {
    std::optional<Context::DispatchGuard> guard;  // focus handlers may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    Impl& d = *impl_;
    if (!d.find.bar) {
        d.find.bar = &add<TextFindBar>(TextFindBar::Passkey{}, *this);
        // A host may remove it: the next openFind builds another.
        d.find.bar->destroyed.connect([&d] {
            d.find.bar = nullptr;
            d.find.active = false;
            d.cancelFindTimers();
            d.find.matches.clear();
            d.find.pending.clear();
        });
    }
    TextFindBar& bar = *d.find.bar;
    bar.setVisible(true);
    bar.showReplace(withReplace && !d.readOnly);
    // A selection on one line is the text to find.
    const TextRange r = d.sels[d.primary].range();
    if (!r.empty() && r.start.line == r.end.line && r.end.column - r.start.column <= kSeedMaxBytes) {
        std::string seed = d.doc->text(r);
        if (bar.options().regex) seed = escapeRegex(seed);
        bar.find_->setText(std::move(seed));
    }
    d.find.active = true;
    d.applyBarPattern();
    bar.find_->selectAll();
    bar.find_->focus();
    invalidateLayout();
    return *this;
}

TextEdit& TextEdit::closeFind() {
    std::optional<Context::DispatchGuard> guard;  // focus handlers may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    Impl& d = *impl_;
    if (TextFindBar* bar = d.find.bar; bar && bar->visible()) {
        // The pattern as typed is kept (for F3 and the next openFind).
        if (d.find.debounceTimer != TimerId::Invalid) d.applyBarPattern();
        if (focusWithin(*bar)) focus();
        bar->setVisible(false);
    }
    d.find.active = false;
    d.cancelFindTimers();
    d.find.note.clear();
    d.findRestart();
    invalidateLayout();
    return *this;
}

bool TextEdit::findOpen() const { return impl_->find.bar && impl_->find.bar->visible(); }

TextFindBar* TextEdit::findBar() const { return impl_->find.bar; }

TextEdit& TextEdit::setSearch(std::string pattern, SearchOptions options) {
    Impl& d = *impl_;
    d.find.active = true;
    if (TextFindBar* bar = d.find.bar) {
        if (Context* c = context()) c->cancelTimer(std::exchange(d.find.debounceTimer, TimerId::Invalid));
        d.find.debounceTimer = TimerId::Invalid;
        bar->find_->setText(pattern);
        bar->showOptions(options);
    }
    d.setPattern(std::move(pattern), options);
    return *this;
}

const std::string& TextEdit::searchPattern() const { return impl_->find.pattern.pattern(); }

SearchOptions TextEdit::searchOptions() const { return impl_->find.pattern.options(); }

const std::vector<TextRange>& TextEdit::searchMatches() const { return impl_->find.matches; }

bool TextEdit::searchComplete() const { return impl_->searchDone(); }

std::optional<std::size_t> TextEdit::currentMatch() const { return impl_->currentMatch(); }

bool TextEdit::findNext() { return impl_->findStep(true); }

bool TextEdit::findPrevious() { return impl_->findStep(false); }

bool TextEdit::replaceCurrent(std::string_view replacement) {
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    const bool replaced = impl_->replaceCurrent(replacement);
    impl_->flushEdited();
    return replaced;
}

std::size_t TextEdit::replaceAll(std::string_view replacement) {
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    const std::size_t n = impl_->replaceAll(replacement);
    impl_->flushEdited();
    return n;
}

}  // namespace wb
