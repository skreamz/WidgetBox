// TextEdit's find and replace: the bar (TextFindBar, its toggles and fields), the sliced search
// that keeps the matches, Next and Previous, Replace and Replace All.
#include <algorithm>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <utility>

#include "mirror.hpp"
#include "own_text.hpp"
#include "text_edit_detail.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace detail {

// A find bar toggle ("Aa", "W", ".*"): a checkable Button of its own type (theme rules for
// Button do not reach it).
class FindToggle : public Button {
public:
    explicit FindToggle(std::string text) : Button(std::move(text)) { setCheckable(true); }
    bool on() const { return checked(); }
    void setOn(bool v) { setChecked(v); }
    std::string_view typeName() const override { return "FindToggle"; }
};

// The bar's find and replace fields: a TextField (same typeName and theming) that first offers
// the keys TextField would take for itself (Enter with modifiers submits there) to `keys`.
class FindField : public TextField {
public:
    std::function<bool(const KeyEvent&)> keys;

    bool handleEvent(const Event& e) override {
        if (auto* k = std::get_if<KeyEvent>(&e); k && k->down && !composing() && keys) {
            if (dismissTouchSelection(*k)) return true;  // also for a key handled here
            if (keys(*k)) return true;
        }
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

// Runs a bar action as an input event of the editor: the plug-ins' edited hooks, selectionChanged
// (hooks, then the signal) when the selections changed, then edited.
template <class F>
void TextEdit::Impl::barAction(F&& f) {
    std::optional<Context::DispatchGuard> guard;  // a handler may remove this editor
    if (Context* c = self.context()) guard.emplace(*c);
    runEvent(true, std::forward<F>(f));
}

// ---- the bar ----------------------------------------------------------------------------------

TextFindBar::TextFindBar(Passkey, TextEdit& owner) : owner_(owner) {
    TextEdit::Impl& d = *owner_.impl_;
    // Every action runs as input of the editor: selectionChanged and edited follow it.
    auto act = [&d](auto f) { return [&d, f] { d.barAction([&d, f] { f(d); }); }; };

    // Keeps a part in its member until the app takes it out.
    auto keep = [this, parts = std::size_t{0}](auto*& member, auto& part) mutable {
        member = &part;
        ScopedConnection& gone = partGone_[parts++];
        gone = part.destroyed.connect([&member, &gone] {
            member = nullptr;
            gone.disconnect();
        });
    };
    // Without a field for it, nothing says what to put in place of a match.
    const auto replaceMatch = [this](TextEdit::Impl& e) {
        if (replace_) e.replaceCurrent(replace_->text());
    };
    const auto replaceEvery = [this](TextEdit::Impl& e) {
        if (replace_) e.replaceAll(replace_->text());
    };

    keep(findRow_, add<Row>());
    findRow_->setSpacing(kGap);
    auto& find = findRow_->add<detail::FindField>();
    keep(find_, find);
    find.setInputKind(TextInputKind::Search);  // a phone shows its search keyboard; Replace stays Text
    find.layout().stretch = 1;
    for (int i = 0; i < 3; ++i) {
        auto& t = findRow_->add<detail::FindToggle>(i == 2 ? ".*" : "");
        t.onClick([&d] { d.applyBarPattern(); });
        keep(toggles_[i], t);
    }
    // The other buttons. refreshTexts() words them all.
    const auto button = [this, &keep](Row& row, ButtonIndex i, std::string text) -> Button& {
        Button& b = row.add<Button>(std::move(text));
        keep(buttons_[i], b);
        if (i <= Next) b.layout().minContent = true;  // a mark that is cut says nothing
        return b;
    };
    button(*findRow_, Close, "\u00D7").onClick([this] { owner_.closeFind(); });

    keep(navRow_, add<Row>());
    navRow_->setSpacing(kGap);
    keep(status_, navRow_->add<Label>(""));
    status_->layout().stretch = 1;
    status_->layout().minSize.w = kStatusMinWidth;
    status_->layout().crossAlign = Align::Center;
    button(*navRow_, Previous, "\u2191").onClick(act([](TextEdit::Impl& e) { e.findStep(false); }));
    button(*navRow_, Next, "\u2193").onClick(act([](TextEdit::Impl& e) { e.findStep(true); }));

    keep(replaceRow_, add<Row>());
    replaceRow_->setSpacing(kGap);
    auto& replace = replaceRow_->add<detail::FindField>();
    keep(replace_, replace);
    replace.layout().stretch = 1;
    button(*replaceRow_, Replace, {}).onClick(act(replaceMatch));
    button(*replaceRow_, ReplaceAll, {}).onClick(act(replaceEvery));
    replaceRow_->setVisible(false, Transition::Immediate);
    refreshTexts();

    find.onChange([&d](const std::string&) {
        d.find.replaced.reset();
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
    replace.onSubmit([act, replaceMatch](const std::string&) { act(replaceMatch)(); });
    // P16: what TextField would take for itself (Enter with modifiers submits there).
    find.keys = [act, replaceEvery](const KeyEvent& k) {
        const bool primaryAlt = k.mods.primary && k.mods.alt;
        if (k.key == Key::Enter && primaryAlt) {
            act(replaceEvery)();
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
    replace.keys = [act, replaceEvery](const KeyEvent& k) {
        if (k.key == Key::Enter && k.mods.primary && k.mods.alt) {
            act(replaceEvery)();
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

namespace {
bool appleOf(const Widget& w) {
    const Context* c = w.context();
    return c && c->appleModifiers();
}
}  // namespace

// The editor's Context is used: this bar is in none yet while it is built.
void TextFindBar::refreshTexts() {
    using Own = detail::OwnText;
    detail::noteTable(textsFrom_, owner_);
    // Held: a tooltip that shows is built again in here, and its content may set another table.
    const std::shared_ptr<const Strings> held = textsFrom_;
    const Strings& strings = held ? *held : detail::englishStrings();
    textsApple_ = appleOf(owner_);
    const auto tip = [&](Widget* w, StringId id, const Shortcut& key) {
        if (w) Own::tooltip(*w, strings.format(id, {{"shortcut", key.text(textsApple_, strings)}}));
    };
    if (find_) Own::placeholder(*find_, strings.get(StringId::FindPlaceholder));
    if (replace_) Own::placeholder(*replace_, strings.get(StringId::FindReplacePlaceholder));
    if (Button* b = toggles_[0]) Own::text(*b, strings.get(StringId::FindMatchCase));
    if (Button* b = toggles_[1]) Own::text(*b, strings.get(StringId::FindWholeWord));
    if (Button* b = buttons_[Replace]) Own::text(*b, strings.get(StringId::FindReplace));
    if (Button* b = buttons_[ReplaceAll]) Own::text(*b, strings.get(StringId::FindReplaceAll));
    tip(toggles_[0], StringId::FindMatchCaseTip, {.key = Key::C, .alt = true});
    tip(toggles_[1], StringId::FindWholeWordTip, {.key = Key::W, .alt = true});
    tip(toggles_[2], StringId::FindRegexTip, {.key = Key::R, .alt = true});
    tip(buttons_[Close], StringId::FindCloseTip, {.key = Key::Escape});
    tip(buttons_[Previous], StringId::FindPreviousTip, {.key = Key::Enter, .shift = true});
    tip(buttons_[Next], StringId::FindNextTip, {.key = Key::Enter});
    tip(buttons_[Replace], StringId::FindReplaceTip, {.key = Key::Enter});
    tip(buttons_[ReplaceAll], StringId::FindReplaceAllTip, {.key = Key::Enter, .primary = true, .alt = true});
}

bool TextFindBar::textsOutdated() const {
    return detail::textOutdated(textsFrom_, owner_) || appleOf(owner_) != textsApple_;
}

void TextFindBar::stringsChanged() {
    refreshTexts();
    if (status_ && !detail::OwnText::isAppSet(*status_, detail::OwnText::Text)) owner_.impl_->refreshStatus();
}

// A layout found the texts outdated: the bar was built before its editor was in a window, or
// appleModifiers() (which has no signal) changed.
void TextFindBar::afterLayout() {
    if (textsOutdated()) stringsChanged();
}

void TextFindBar::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.role = AccessRole::Toolbar;
    if (out.name.empty()) out.name = detail::stringsOf(*this).get(StringId::FindName);
}

void TextFindBar::showReplace(bool on) {
    on = on && replaceRow_;
    if (on == replaceShown_) return;
    // Hiding the row that holds the focus would leave nothing focused.
    if (!on && replaceRow_ && focusWithin(*replaceRow_)) {
        if (find_) find_->focus();
        else owner_.focus();
    }
    replaceShown_ = on;
    if (replaceRow_) replaceRow_->setVisible(on, Transition::Immediate);
    invalidateLayout();
}

void TextFindBar::showOptions(SearchOptions o) {
    const auto show = [&](int i, bool on) {
        if (Button* t = toggles_[i]) static_cast<detail::FindToggle*>(t)->setOn(on);
    };
    show(0, o.caseSensitive);
    show(1, o.wholeWord);
    show(2, o.regex);
}

SearchOptions TextFindBar::options() const {
    // An option whose toggle was removed stays as the search has it.
    const SearchOptions now = owner_.searchOptions();
    const auto on = [&](int i, bool other) {
        const Button* t = toggles_[i];
        return t ? static_cast<const detail::FindToggle*>(t)->on() : other;
    };
    return {.caseSensitive = on(0, now.caseSensitive), .wholeWord = on(1, now.wholeWord), .regex = on(2, now.regex)};
}

namespace {
// The size of a row that the app may have removed.
Size sizeOf(Row* row) { return row ? row->measureCached({kInf, kInf}) : Size{}; }
}  // namespace

bool TextFindBar::navInline(float contentWidth) {
    if (!findRow_ || !navRow_) return true;  // one line holds what is left
    return sizeOf(findRow_).w + kGap + sizeOf(navRow_).w <= contentWidth;
}

Size TextFindBar::measure(Size available) {
    const Insets pad = style().padding;
    const Size a = sizeOf(findRow_), n = sizeOf(navRow_);
    const float gap = findRow_ && navRow_ ? kGap : 0.f;
    const bool inl = navInline(available.w - pad.left - pad.right);
    float w = inl ? a.w + gap + n.w : std::max(a.w, n.w);
    float h = inl ? std::max(a.h, n.h) : a.h + kGap + n.h;
    if (replaceShown()) {
        const Size r = sizeOf(replaceRow_);
        w = std::max(w, r.w);
        h += kGap + r.h;
    }
    return {w + pad.left + pad.right, h + pad.top + pad.bottom};
}

void TextFindBar::arrange(Rect r) {
    Widget::arrange(r);
    if (textsOutdated()) requestAfterLayout();  // no texts change during a layout
    const Rect box = detail::paddedBox(*this, style().padding);
    const auto place = [&](Widget& w, Rect at) { w.arrangeCached(detail::mirrorIf(detail::rtl(*this), box, at)); };
    const Size a = sizeOf(findRow_), n = sizeOf(navRow_);
    const float gap = findRow_ && navRow_ ? kGap : 0.f;
    const bool inl = navInline(box.w);
    const float row1 = inl ? std::max(a.h, n.h) : a.h;
    if (inl) {
        const float navW = std::min(n.w, box.w);  // less only where it is alone
        if (findRow_) place(*findRow_, {box.x, box.y, std::max(0.f, box.w - gap - navW), row1});
        if (navRow_) place(*navRow_, {box.x + box.w - navW, box.y, navW, row1});
    } else {
        place(*findRow_, {box.x, box.y, box.w, row1});
    }
    float y = box.y + row1 + kGap;
    if (replaceShown()) {
        const Size rs = sizeOf(replaceRow_);
        place(*replaceRow_, {box.x, y, box.w, rs.h});
        y += rs.h + kGap;
    }
    if (!inl) place(*navRow_, {box.x, y, box.w, n.h});
}

bool TextFindBar::handleEvent(const Event& e) {
    // A press on the bar's background never reaches the text below it.
    if (auto* p = std::get_if<PointerEvent>(&e)) return p->action != PointerAction::Leave;
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down) return false;
    TextEdit::Impl& d = *owner_.impl_;
    const bool primary = k->mods.primary && !k->mods.alt;
    const bool altOnly = k->mods.alt && !k->mods.ctrl && !k->mods.super && !k->mods.shift;
    const auto toField = [](TextField* f) {
        if (!f) return;
        f->selectAll();
        f->focus();
    };
    switch (k->key) {
    case Key::Escape:
        owner_.closeFind();
        return true;
    case Key::F:
        if (!primary) return false;
        toField(find_);
        return true;
    case Key::H:
        if (!primary) return false;
        if (d.readOnly) {
            toField(find_);
            return true;
        }
        showReplace(true);
        toField(replace_);
        return true;
    case Key::C:
    case Key::W:
    case Key::R: {
        if (!altOnly) return false;
        const int i = k->key == Key::C ? 0 : k->key == Key::W ? 1 : 2;
        auto* t = static_cast<detail::FindToggle*>(toggles_[i]);
        if (!t) return false;
        t->setOn(!t->on());
        d.applyBarPattern();
        return true;
    }
    case Key::F3:
        if (k->mods.ctrl || k->mods.super || k->mods.alt) return false;
        d.barAction([&d, fwd = !k->mods.shift] { d.findStep(fwd); });
        return true;
    case Key::Enter:
        if (!(k->mods.primary && k->mods.alt)) return false;
        if (replace_) d.barAction([this, &d] { d.replaceAll(replace_->text()); });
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

bool TextEdit::Impl::searchDone() {
    flushFind();
    return find.pending.empty();
}

void TextEdit::Impl::armSearch() {
    if (find.searchTimer != TimerId::Invalid) return;
    // Queued changes may free room under SearchPattern::kMaxMatches and add lines to search: the slice applies
    // them and decides.
    if (find.changes.empty() && (find.pending.empty() || find.matches.size() >= SearchPattern::kMaxMatches)) return;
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
    find.changes.clear();
    find.resumeState.reset();
    find.offList.reset();
    if (find.active && find.pattern.valid() && !find.pattern.empty()) {
        find.pending.push_back({{0, 0}, doc->lineCount()});
        armSearch();
    }
    refreshStatus();
    self.invalidatePaint();
}

void TextEdit::Impl::setPattern(std::string text, SearchOptions options) {
    find.pattern = SearchPattern(text, options);
    find.replaced.reset();
    findRestart();
}

void TextEdit::Impl::applyBarPattern() {
    if (Context* c = self.context()) c->cancelTimer(std::exchange(find.debounceTimer, TimerId::Invalid));
    find.debounceTimer = TimerId::Invalid;
    if (!find.bar) return;
    const TextField* field = find.bar->find_;  // null when the app removed it: the pattern stays
    setPattern(field ? field->text() : find.pattern.pattern(), find.bar->options());
}

namespace {
// The first pending piece that reaches past the start of `line`.
template <class V>
auto pendingAt(V& pending, std::size_t line) {
    return std::upper_bound(pending.begin(), pending.end(), line,
                            [](std::size_t l, const auto& piece) { return l < piece.last; });
}
}  // namespace

bool TextEdit::Impl::linePending(std::size_t line) const {
    const auto it = pendingAt(find.pending, line);
    return it != find.pending.end() && it->start.line <= line;
}

TextPosition TextEdit::Impl::pendingFrom(std::size_t line) const {
    const auto it = pendingAt(find.pending, line);
    return it != find.pending.end() && it->start.line == line ? it->start : TextPosition{line, 0};
}

void TextEdit::Impl::markSearched(TextPosition a, TextPosition b) {
    if (!(a < b)) return;
    std::vector<Find::Pending> next;
    next.reserve(find.pending.size() + 1);
    for (const Find::Pending& piece : find.pending) {
        const TextPosition end{piece.last, 0};
        if (!(a < end) || !(piece.start < b)) {
            next.push_back(piece);
            continue;
        }
        // a is a piece's start or a line's start, so what is left before it is whole lines.
        if (piece.start < a) next.push_back({piece.start, a.line});
        if (b < end) next.push_back({b, piece.last});
    }
    find.pending = std::move(next);
}

SearchResult TextEdit::Impl::searchLines(TextPosition from, std::size_t end, std::uint64_t budget) {
    const std::size_t cap = SearchPattern::kMaxMatches > find.matches.size() ? SearchPattern::kMaxMatches - find.matches.size() : 0;
    if (cap == 0 || from.line >= end) {  // at the limit: nothing more is kept
        SearchResult none;
        none.complete = false;
        none.nextLine = from.line;
        none.nextColumn = from.column;
        return none;
    }
    // Where the last slice stopped: findAll continues its own state there.
    const SearchState* state = find.resumeState && find.resumeAt == from ? find.resumeState.get() : nullptr;
    SearchResult r = findAll(*doc, find.pattern,
                             {.firstLine = from.line, .lastLine = end - 1, .firstColumn = from.column, .limit = cap,
                              .budget = budget, .resume = state});
    stats.searchSteps += r.steps;
    const TextPosition to = r.complete ? TextPosition{end, 0} : TextPosition{r.nextLine, r.nextColumn};
    // Every match found starts before `to`: none was cut short.
    auto lo = std::lower_bound(find.matches.begin(), find.matches.end(), from, startBefore);
    auto hi = std::lower_bound(lo, find.matches.end(), to, startBefore);
    lo = find.matches.erase(lo, hi);
    find.matches.insert(lo, r.matches.begin(), r.matches.end());
    markSearched(from, to);
    stats.linesSearched += to.line - from.line;
    // Kept until another search stops inside a line: a search elsewhere (the visible lines, Next)
    // leaves a long line's state alone.
    if (r.state) {
        find.resumeState = r.state;
        find.resumeAt = to;
    }
    return r;
}

void TextEdit::Impl::searchRange(std::size_t lo, std::size_t hi, std::uint64_t& left) {
    while (left > 0 && find.matches.size() < SearchPattern::kMaxMatches) {
        // The first pending part of [lo, hi).
        const auto it = pendingAt(find.pending, lo);
        if (it == find.pending.end() || it->start.line >= hi) return;
        const TextPosition from = std::max(it->start, TextPosition{lo, 0});
        const SearchResult r = searchLines(from, std::min(it->last, hi), left);
        left -= std::min(left, r.steps);
    }
}

std::pair<std::size_t, std::size_t> TextEdit::Impl::visibleLines() const {
    if (rows.lineCount() != doc->lineCount()) return {0, 0};
    const auto [first, last] = visibleRows();
    if (first >= last) return {0, 0};
    return {rows.lineAtRow(first).first, rows.lineAtRow(last - 1).first + 1};
}

void TextEdit::Impl::searchSlice(std::uint64_t budget) {
    flushFind();
    if (!find.active || find.pending.empty()) return;
    std::uint64_t left = budget;
    // The lines in view first, so their highlights show at once; then the rest in order. A slice
    // spends at most `budget` steps (plus one step's work), a long line continuing next time.
    const auto [v0, v1] = visibleLines();
    if (v0 < v1) searchRange(v0, v1, left);
    searchRange(0, std::numeric_limits<std::size_t>::max(), left);
    refreshStatus();
    self.invalidatePaint();
}

void TextEdit::Impl::findAdjust(const TextChange& c) {
    if (!find.active || find.bulk || !find.pattern.valid() || find.pattern.empty()) return;
    // One applyEdits emits its changes from the last to the first: each lies before the ones
    // queued, which are then all in the coordinates the matches are in. Anything else is applied
    // first.
    if (!find.changes.empty() && !(c.before.end <= find.changes.back().start)) flushFind();
    find.changes.push_back({c.before.start, c.before.end, c.after.end.line});
    find.offList.reset();
    armSearch();
    self.invalidatePaint();
}

void TextEdit::Impl::flushFind() {
    if (find.changes.empty()) return;
    // The changed line ranges in document order, those sharing a line joined: [bs, be] became
    // be - bs + 1 + delta lines.
    struct Group {
        std::size_t bs, be;
        long long delta;
        std::size_t to = 0, toEnd = 0;  // the lines [to, toEnd) it is after the changes
    };
    std::vector<Group> groups;
    groups.reserve(find.changes.size());
    for (auto it = find.changes.rbegin(); it != find.changes.rend(); ++it) {
        const long long delta = static_cast<long long>(it->afterEnd) - static_cast<long long>(it->end.line);
        if (!groups.empty() && it->start.line <= groups.back().be) {
            groups.back().be = std::max(groups.back().be, it->end.line);
            groups.back().delta += delta;
        } else {
            groups.push_back({it->start.line, it->end.line, delta});
        }
    }
    find.changes.clear();
    long long shift = 0;
    for (Group& g : groups) {
        g.to = static_cast<std::size_t>(static_cast<long long>(g.bs) + shift);
        g.toEnd = static_cast<std::size_t>(static_cast<long long>(g.to + (g.be - g.bs)) + g.delta) + 1;
        shift += g.delta;
    }
    // A line's place after the changes, walking the groups forward with lines that only grow:
    // nullopt for a changed line.
    struct Mapper {
        const std::vector<Group>& gs;
        std::size_t i = 0;
        long long shift = 0;
        std::optional<std::size_t> operator()(std::size_t line) {
            while (i < gs.size() && gs[i].be < line) shift += gs[i++].delta;
            if (i < gs.size() && gs[i].bs <= line) return std::nullopt;
            return static_cast<std::size_t>(static_cast<long long>(line) + shift);
        }
    };
    // The matches: on changed lines dropped, the others moved.
    Mapper mapMatch{groups};
    std::size_t kept = 0;
    for (std::size_t k = 0; k < find.matches.size(); ++k) {
        TextRange m = find.matches[k];
        const auto line = mapMatch(m.start.line);
        if (!line) continue;
        m.start.line = m.end.line = *line;
        find.matches[kept++] = m;
    }
    stats.findItemsMapped += find.matches.size();
    find.matches.resize(kept);
    // The pending pieces moved (a piece starting on a changed line from its new start), then the
    // changed lines added, merged in order.
    Mapper mapStart{groups}, mapLast{groups};
    std::vector<Find::Pending> moved;
    moved.reserve(find.pending.size());
    for (const Find::Pending& piece : find.pending) {
        TextPosition start = piece.start;
        if (const auto l = mapStart(start.line)) {
            start.line = *l;
        } else {
            const Group& g = groups[mapStart.i];
            start = {g.to, 0};
        }
        // The piece's last line, piece.last - 1, and where it ends now.
        std::size_t last;
        if (const auto l = mapLast(piece.last - 1)) {
            last = *l + 1;
        } else {
            last = groups[mapLast.i].toEnd;
        }
        moved.push_back({start, last});
    }
    stats.findItemsMapped += find.pending.size() + groups.size();
    std::vector<Find::Pending> added;
    added.reserve(groups.size());
    for (const Group& g : groups)
        added.push_back({{g.to, 0}, g.toEnd});
    std::vector<Find::Pending> all;
    all.reserve(moved.size() + added.size());
    std::merge(moved.begin(), moved.end(), added.begin(), added.end(), std::back_inserter(all),
               [](const Find::Pending& a, const Find::Pending& b) { return a.start < b.start; });
    // The search's state stays good while its line is untouched: it follows the line.
    if (find.resumeState) {
        Mapper mapResume{groups};
        if (const auto l = mapResume(find.resumeAt.line)) find.resumeAt.line = *l;
        else find.resumeState.reset();
    }
    // Merged in order, except into the piece the state continues (a search reaches a state only
    // at its first line).
    find.pending.clear();
    for (const Find::Pending& piece : all) {
        const bool resumes = find.resumeState && piece.start == find.resumeAt;
        if (!resumes && !find.pending.empty() && piece.start <= TextPosition{find.pending.back().last, 0})
            find.pending.back().last = std::max(find.pending.back().last, piece.last);
        else
            find.pending.push_back(piece);
    }
}

std::optional<std::size_t> TextEdit::Impl::currentMatch() {
    flushFind();
    const TextRange r = sels[primary].range();
    if (r.empty() || find.matches.empty()) return std::nullopt;
    const auto it = std::lower_bound(find.matches.begin(), find.matches.end(), r.start, startBefore);
    if (it == find.matches.end() || *it != r) return std::nullopt;
    return static_cast<std::size_t>(it - find.matches.begin());
}

bool TextEdit::Impl::findStep(bool forward) {
    if (find.debounceTimer != TimerId::Invalid) applyBarPattern();
    flushFind();
    const SearchPattern& p = find.pattern;
    if (!p.valid() || p.empty()) return false;
    find.replaced.reset();
    find.offList.reset();
    const TextRange sel = sels[primary].range();
    std::vector<TextRange>& ms = find.matches;
    auto select = [&](TextRange m) {
        // One past the list's limit has no index there: the status says so.
        const auto at = std::lower_bound(ms.begin(), ms.end(), m.start, startBefore);
        if (find.active && (at == ms.end() || *at != m)) find.offList = m;
        setAll({{m.start, m.end}}, 0);
        revealCaret();
        refreshStatus();
        return true;
    };
    if (!find.active) {
        // Without the highlights (the bar closed): a plain search of the document.
        const auto r = wb::findNext(*doc, p, forward ? sel.end : sel.start, forward, true, SearchPattern::kStepBudget);
        return r ? select(*r) : false;
    }
    // The selection's line is searched first, so the list is right around it. When the list
    // cannot take it (at SearchPattern::kMaxMatches), its matches are found here for the same purpose.
    const std::size_t line = sel.start.line;
    if (linePending(line)) searchLines(pendingFrom(line), line + 1, SearchPattern::kStepBudget);
    std::vector<TextRange> local;
    const bool listed = !linePending(line);
    if (!listed) {
        local = findAll(*doc, p,
                        {.firstLine = line, .lastLine = line, .limit = std::numeric_limits<std::size_t>::max()})
                    .matches;
    }
    const std::vector<TextRange>& around = listed ? ms : local;
    // Where to search from, consistent with findAll: past the selected match, and from inside a
    // match (a caret in a word under \w+) to its end (forward) or start (backward).
    TextPosition from = sel.start;
    const auto up = std::upper_bound(around.begin(), around.end(), from,
                                     [](TextPosition q, const TextRange& m) { return q < m.start; });
    if (up != around.begin()) {
        const TextRange& m = *std::prev(up);
        if (m == sel) from = forward ? m.end : m.start;
        else if (m.start < from && from < m.end) from = forward ? m.end : m.start;
    }
    // The list's candidate, wrapping.
    auto candidate = [&]() -> std::optional<std::size_t> {
        if (ms.empty()) return std::nullopt;
        const auto at =
            static_cast<std::size_t>(std::lower_bound(ms.begin(), ms.end(), from, startBefore) - ms.begin());
        if (forward) return at < ms.size() ? at : 0;
        return at > 0 ? at - 1 : ms.size() - 1;
    };
    // Lines not searched yet may hold the next match: the document search finds it, and its line
    // joins the list (the lines between hold none).
    std::optional<TextRange> r;
    if (!find.pending.empty()) r = wb::findNext(*doc, p, from, forward, true, SearchPattern::kStepBudget);
    if (!r) {
        const auto i = candidate();
        return i ? select(ms[*i]) : false;
    }
    if (linePending(r->start.line)) searchLines(pendingFrom(r->start.line), r->start.line + 1, SearchPattern::kStepBudget);
    const auto at = std::lower_bound(ms.begin(), ms.end(), r->start, startBefore);
    if (at != ms.end() && at->start == r->start) return select(*at);
    return select(*r);
}

bool TextEdit::Impl::replaceCurrent(std::string_view replacement) {
    if (readOnly) return false;
    if (find.debounceTimer != TimerId::Invalid) applyBarPattern();
    const SearchPattern& p = find.pattern;
    if (!p.valid() || p.empty()) return false;
    find.replaced.reset();
    const TextRange r = sels[primary].range();
    bool current = !r.empty() && r.start.line == r.end.line;
    if (current && find.active) {
        // An edit elsewhere on its line left the line to be searched again.
        if (linePending(r.start.line)) searchLines(pendingFrom(r.start.line), r.start.line + 1, SearchPattern::kStepBudget);
        // Past the list's limit, Next selected a whole match the list cannot hold.
        current = currentMatch().has_value() || find.offList == r;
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
    const bool owed = std::exchange(rejectedPending, false);
    const bool changed = edit({{r, p.expand(replacement, line, *m)}}, EditMerge::Never, true);
    const bool refused = !changed && rejectedPending;  // the edit gate refused it
    rejectedPending = rejectedPending || owed;
    if (refused) return false;  // the selection stays on the match
    findStep(true);
    return true;
}

std::size_t TextEdit::Impl::replaceAll(std::string_view replacement) {
    if (readOnly) return 0;
    if (find.debounceTimer != TimerId::Invalid) applyBarPattern();
    const SearchPattern& p = find.pattern;
    if (!p.valid() || p.empty()) return 0;
    // No match limit; the step budget still applies.
    const SearchResult all = findAll(*doc, p, {.limit = std::numeric_limits<std::size_t>::max()});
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
    std::size_t count = edits.size();
    if (count > 0) {
        // One applyEdits: one undo step. The matches are searched again after it, not per change.
        FlagScope bulk(find.bulk, true);
        const bool owed = std::exchange(rejectedPending, false);
        if (!edit(std::move(edits), EditMerge::Never, false) && rejectedPending) count = 0;  // refused
        rejectedPending = rejectedPending || owed;
    }
    find.replaced = Find::Replaced{count, all.complete};
    findRestart();
    return count;
}

void TextEdit::Impl::refreshStatus() {
    if (!find.bar || !find.bar->status_) return;
    const SearchPattern& p = find.pattern;
    std::string text;
    bool error = false;
    const Strings& strings = detail::stringsOf(self);
    if (find.replaced) {
        text = strings.plural(find.replaced->complete ? StringId::FindReplaced : StringId::FindReplacedStopped,
                              find.replaced->count, {});
    } else if (!p.valid()) {
        text = detail::searchErrorText(p, strings);
        error = true;
    } else if (find.active && !p.empty()) {
        const std::size_t n = find.matches.size();
        const bool done = searchDone();
        const std::string count = std::to_string(n) + (done ? "" : "+");
        if (const auto cur = currentMatch())
            text = strings.format(StringId::FindPosition, {{"current", std::to_string(*cur + 1)}, {"count", count}});
        else if (find.offList && *find.offList == sels[primary].range())
            text = strings.format(StringId::FindPositionUnknown, {{"count", count}});
        else if (n == 0 && done) text = strings.get(StringId::FindNoResults);
        else text = strings.plural(done ? StringId::FindResults : StringId::FindResultsSoFar, n, {{"count", count}});
    }
    Label& status = *find.bar->status_;
    detail::OwnText::reclaim(status, detail::OwnText::Text);  // the bar writes it, over what an app set
    detail::OwnText::text(status, std::move(text));
    const std::string tag = error ? "find-error" : "";
    if (status.tag() != tag) status.setTag(tag);
}

// ---- TextEdit's find API ----------------------------------------------------------------------

TextEdit& TextEdit::openFind(bool withReplace) {
    impl_->flushSels();
    std::optional<Context::DispatchGuard> guard;  // focus handlers may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    Impl& d = *impl_;
    const bool fresh = !d.find.bar;
    if (fresh) {
        d.find.bar = &add<TextFindBar>(TextFindBar::Passkey{}, *this);
        // A host may remove it: the next openFind builds another, showing the kept pattern.
        d.find.bar->destroyed.connect([&d] {
            d.find.bar = nullptr;
            d.find.active = false;
            d.cancelFindTimers();
            d.find.matches.clear();
            d.find.pending.clear();
            d.find.changes.clear();
            d.find.resumeState.reset();
        });
    }
    TextFindBar& bar = *d.find.bar;
    if (fresh) {
        if (bar.find_) bar.find_->setText(d.find.pattern.pattern());
        bar.showOptions(d.find.pattern.options());
    }
    bar.setVisible(true);
    bar.showReplace(withReplace && !d.readOnly);
    // A selection on one line is the text to find.
    const TextRange r = d.sels[d.primary].range();
    if (bar.find_ && !r.empty() && r.start.line == r.end.line && r.end.column - r.start.column <= kSeedMaxBytes) {
        std::string seed = d.doc->text(r);
        if (bar.options().regex) seed = escapeRegex(seed);
        bar.find_->setText(std::move(seed));
    }
    d.find.active = true;
    d.applyBarPattern();
    if (bar.find_) {
        bar.find_->selectAll();
        bar.find_->focus();
    }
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
        bar->setVisible(false, Transition::Immediate);
    }
    d.find.active = false;
    d.cancelFindTimers();
    d.find.replaced.reset();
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
        if (bar->find_) bar->find_->setText(pattern);
        bar->showOptions(options);
    }
    d.setPattern(std::move(pattern), options);
    return *this;
}

const std::string& TextEdit::searchPattern() const { return impl_->find.pattern.pattern(); }

SearchOptions TextEdit::searchOptions() const { return impl_->find.pattern.options(); }

const std::vector<TextRange>& TextEdit::searchMatches() const {
    impl_->flushFind();
    return impl_->find.matches;
}

bool TextEdit::searchComplete() const { return impl_->searchDone(); }

std::optional<std::size_t> TextEdit::currentMatch() const {
    impl_->flushSels();
    return impl_->currentMatch();
}

bool TextEdit::findNext() {
    impl_->flushSels();
    return impl_->findStep(true);
}

bool TextEdit::findPrevious() {
    impl_->flushSels();
    return impl_->findStep(false);
}

bool TextEdit::replaceCurrent(std::string_view replacement) {
    impl_->flushSels();
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    bool replaced = false;
    impl_->runEvent(false, [&] { replaced = impl_->replaceCurrent(replacement); });
    return replaced;
}

std::size_t TextEdit::replaceAll(std::string_view replacement) {
    impl_->flushSels();
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    std::size_t n = 0;
    impl_->runEvent(false, [&] { n = impl_->replaceAll(replacement); });
    return n;
}

}  // namespace wb
