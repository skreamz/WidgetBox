// CodeEditor's cards and service actions: the hover card (hover answers, and nextDiagnostic's
// messages), signature help, go-to-definition and whole-document formatting. Each request round
// asks the services offering the feature (read at the request, never cached: P10); a newer round,
// the end of what it was for, a removed service, a document replacement and the editor's end make
// its replies stale (their on-stale callbacks queued, then flushed once the editor is consistent,
// and never inside the document's change signal: see postFlush).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "code_detail.hpp"
#include "lex_scan.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/code/code_editor.hpp"
#include "widgetbox/detail/own_menu_item.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/strings.hpp"

namespace wb::code {

namespace {

constexpr std::size_t kNpos = std::string::npos;

bool emptyHover(const std::optional<HoverInfo>& h) { return !h || h->text.empty(); }

bool emptySignature(const std::optional<SignatureHelpInfo>& s) { return !s || s->signatures.empty(); }

bool noMods(const Modifiers& m) { return !m.shift && !m.ctrl && !m.alt && !m.super; }

// The signature hint's parts laid out as running text: each child at its natural width, on the
// current line while it fits, else on the next; a child wider than the line takes the whole line
// and wraps (a Label with wrap on). So no part is ever squeezed. Runs no user code.
class FlowRow final : public Widget {
public:
    FlowRow() { setHitTestVisible(false); }
    Size measure(Size available) override { return flow(available.w, nullptr); }
    void arrange(Rect r) override {
        Widget::arrange(r);
        flow(r.w, &r);
    }
    std::string_view typeName() const override { return "FlowRow"; }

private:
    Size flow(float width, const Rect* place) {
        constexpr float kInf = std::numeric_limits<float>::infinity();
        // Laid out right to left the pieces keep their order, as the text they make up does, and each line of
        // them ends at the right edge: it is moved there once it is complete.
        const bool toEnd = place && layoutDirection() == LayoutDirection::RightToLeft;
        std::vector<std::pair<Widget*, Rect>> line;
        const auto endLine = [&](float lineW) {
            for (const auto& [w, at] : line) w->arrangeCached({at.x + std::max(0.f, width - lineW), at.y, at.w, at.h});
            line.clear();
        };
        float x = 0, y = 0, lineH = 0, widest = 0;
        for (const auto& c : children()) {
            if (!c->visible()) continue;
            Size s = c->measureCached({kInf, kInf});
            if (s.w > width) s = c->measureCached({width, kInf});
            if (x > 0 && x + s.w > width) {
                endLine(x);
                y += lineH;
                x = 0;
                lineH = 0;
            }
            const Rect at = place ? Rect{place->x + x, place->y + y, s.w, s.h} : Rect{};
            if (toEnd) line.emplace_back(c.get(), at);
            else if (place) c->arrangeCached(at);
            x += s.w;
            lineH = std::max(lineH, s.h);
            widest = std::max(widest, x);
        }
        endLine(x);
        return {widest, y + lineH};
    }
};

// `code` within `size` bytes, in order and without overlaps.
std::vector<CodePart> tidy(std::span<const CodePart> code, std::size_t size) {
    std::vector<CodePart> in(code.begin(), code.end()), out;
    std::ranges::sort(in, {}, &CodePart::begin);
    for (const CodePart& c : in) {
        const std::size_t end = std::min(c.end, size);
        if (c.begin >= end) continue;
        if (!out.empty() && c.begin <= out.back().end) out.back().end = std::max(out.back().end, end);
        else out.push_back({c.begin, end});
    }
    return out;
}

// Where byte `offset` of `text` (which starts at `from`) is.
TextPosition positionIn(TextPosition from, std::string_view text, std::size_t offset) {
    std::size_t line = from.line, lineStart = 0;
    bool first = true;
    for (std::size_t i = text.find('\n'); i != kNpos && i < offset; i = text.find('\n', i + 1)) {
        ++line;
        lineStart = i + 1;
        first = false;
    }
    return first ? TextPosition{from.line, from.column + offset} : TextPosition{line, offset - lineStart};
}

// An edit of `old` (the text of e.range) cut down to the lines it changes: the whole lines both
// texts start with, and the line ends they finish with, are left out. False when nothing changes.
bool minimise(TextReplace& e, const std::string& old) {
    const std::string& now = e.text;
    std::size_t p = 0;
    for (;;) {
        const std::size_t io = old.find('\n', p), in = now.find('\n', p);
        if (io == kNpos || in != io || old.compare(p, io + 1 - p, now, p, io + 1 - p) != 0) break;
        p = io + 1;
    }
    std::size_t qo = old.size(), qn = now.size();
    while (qo > p && qn > p) {
        const std::size_t so = old.rfind('\n', qo - 1), sn = now.rfind('\n', qn - 1);
        if (so == kNpos || sn == kNpos || so < p || sn < p || qo - so != qn - sn ||
            old.compare(so, qo - so, now, sn, qn - sn) != 0)
            break;
        qo = so;
        qn = sn;
    }
    if (std::string_view(old).substr(p, qo - p) == std::string_view(now).substr(p, qn - p)) return false;
    const TextPosition start = e.range.start;
    e.range = {positionIn(start, old, p), positionIn(start, old, qo)};
    e.text = now.substr(p, qn - p);
    return true;
}

}  // namespace

void detail::NamedPopup::describeAccessibility(AccessInfo& out) const {
    // Popup's own description would ask the anchor for its name.
    Widget::describeAccessibility(out);
    if (isOpen() && dismissible()) out.actions.add(AccessAction::Dismiss);
    if (!out.name.empty()) return;  // the app's label
    if (const Context* ctx = context()) out.name.assign(ctx->strings().get(name_));
    else out.name.assign(Strings::english(name_));
}

// ---- connections and hooks ----------------------------------------------------------------------

void CodeEditor::Impl::connectCards() {
    TextEdit& t = *te;
    restedConn = t.hoverRested.connect([this](TextPosition at, Rect) { onHoverRested(at); });
    hoverEndedConn = t.hoverEnded.connect([this] { onHoverEnded(); });
    pointerConn = t.pointerMoved.connect([this](std::optional<TextPosition> at) { onPointerMoved(at); });
    scrollConn = t.scrolled.connect([this](Vec2) {
        // A scroll moves the text from under the pointer: the hover card closes at once.
        if (!te || hov.mode != CardMode::Hover) return;
        Guard g(te);
        closeHoverCard();
        flushOrThrow();
    });
    menuConn = t.contextMenuOpening.connect([this](Menu& menu, TextPosition at) {
        if (!te) return;
        Guard g(te);
        const auto a = alive;
        sync();
        if (!*a || !te || !anyService(FeatureDefinition)) return;  // false when the editor went
        // The item may run after the editor went (a menu kept open): it checks first.
        wb::detail::OwnMenuItem::add(menu, StringId::CodeMenuGoToDefinition, [this, a, at] {
            if (*a && te) self.goToDefinition(at);
        });
    });
}

void CodeEditor::Impl::disconnectCards() {
    restedConn.disconnect();
    hoverEndedConn.disconnect();
    pointerConn.disconnect();
    scrollConn.disconnect();
    menuConn.disconnect();
}

bool CodeEditor::Impl::anyService(unsigned feature) const {
    const auto a = alive;
    const std::vector<std::shared_ptr<Service>> snapshot = services;
    for (const auto& e : snapshot) {
        if (e->removed || !e->open) continue;
        const std::shared_ptr<LanguageService> svc = e->service;
        const bool offers = (svc->features() & feature) != 0;
        if (!*a || !te) return false;
        if (offers) return true;
    }
    return false;
}

bool CodeEditor::Impl::offering(unsigned feature,
                                const std::function<bool(LanguageService&, const DocumentInfo&)>& accept,
                                const std::function<bool()>& still, std::vector<std::shared_ptr<Service>>& out) {
    const auto a = alive;
    out.clear();
    const std::shared_ptr<const DocumentInfo> doc = info;
    if (!doc) return true;
    const std::vector<std::shared_ptr<Service>> snapshot = services;
    for (const auto& e : snapshot) {
        if (e->removed || !e->open) continue;
        const std::shared_ptr<LanguageService> svc = e->service;
        const bool offers = (svc->features() & feature) != 0;
        if (!*a || !te || info != doc || !still()) return false;
        if (!offers) continue;
        if (accept) {
            const bool ok = accept(*svc, *doc);
            if (!*a || !te || info != doc || !still()) return false;
            if (!ok) continue;
        }
        out.push_back(e);
    }
    return true;
}

template <class T>
bool CodeEditor::Impl::askEach(const std::vector<std::shared_ptr<Service>>& asked,
                               std::shared_ptr<detail::ReplySlot<T>> Service::*slot,
                               void (LanguageService::*call)(const Request&, Reply<T>), const Request& request0,
                               const std::function<void(const Service&, T&&)>& deliver,
                               const std::function<bool()>& still, const std::function<void()>& abort,
                               const std::function<void(Request&)>& rebuild) {
    const auto a = alive;
    std::exception_ptr error;
    bool any = false;
    Request req = request0;
    for (const auto& e : asked) {
        if (e->removed || !e->open) continue;
        const Service* raw = e.get();
        Reply<T> reply = makeReply<T>((*e).*slot, [deliver, raw](T&& v) { deliver(*raw, std::move(v)); });
        any = true;
        if (!flushStale(error)) break;  // the superseded reply's callback, before the request
        if (!te || info != req.doc || !still() || e->removed || !e->open) break;
        if (te->document().revision() != req.revision) {
            // An on-stale callback (or an earlier service's request) edited the document: no
            // service gets a request older than it. Signature help asks again where the caret is
            // now; the other rounds end (their answers would be stale anyway).
            if (!rebuild) {
                abort();
                flushStale(error);
                break;
            }
            rebuild(req);
        }
        const std::shared_ptr<LanguageService> svc = e->service;
        try {
            ((*svc).*call)(req, std::move(reply));
        } catch (...) {
            // The round ends (its replies stale), so the next request asks again; the service's
            // exception wins over an on-stale one.
            if (*a && te && still()) {
                abort();
                std::exception_ptr ignored;
                flushStale(ignored);
            }
            throw;
        }
        if (!*a || !te || info != req.doc || !still()) break;
    }
    if (*a) flushStale(error);  // the previous round's, when nobody was asked
    if (error) std::rethrow_exception(error);
    return any;
}

bool CodeEditor::Impl::cardsKey(const KeyEvent& k) {
    sig.typed = 0;  // a key starts a new event; its text input (if any) comes after
    const bool primary = k.mods.primary && !k.mods.alt;
    if (k.key == Key::Escape && noMods(k.mods)) {
        // After the completion list (a dismissible popup takes Escape first): the hover card,
        // then the signature hint; the snippet session (priority 90) comes after them.
        Guard g(te);
        if (self.hoverOpen()) {
            closeHoverCard();
            flushOrThrow();
            return true;
        }
        if (hov.mode != CardMode::Off) closeHoverCard();  // waiting for answers: nothing shown
        if (sig.active) {
            const bool shown = self.signatureOpen();
            endSignature();
            flushOrThrow();
            return shown;
        }
        flushOrThrow();
        return false;
    }
    // Any other key closes the hover card at once (a modifier alone does not).
    if (!wb::detail::doesNothingAlone(k.key) && hov.mode == CardMode::Hover) {
        Guard g(te);
        const auto a = alive;
        closeHoverCard();
        flushOrThrow();
        if (!*a || !te) return false;
    }
    if (k.key == Key::Space && primary && k.mods.shift) return self.triggerSignatureHelp();
    if (k.key == Key::F12 && noMods(k.mods)) return self.goToDefinition();
    if (k.key == Key::F && k.mods.shift && k.mods.alt && !k.mods.ctrl && !k.mods.super) return self.formatDocument();
    return false;
}

void CodeEditor::Impl::cardsEdited(bool typed, char ch) {
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te) return;
    // Typing closes the hover card at once; any edit closes nextDiagnostic's.
    if (hov.mode == CardMode::Diagnostic || (typed && hov.mode == CardMode::Hover)) closeHoverCard();
    const TextSelection& p = te->selections()[te->primary()];
    if (sig.active) {
        // Every edit asks again; an edit that moved the caret to another line (Enter inside a
        // multi-line call) keeps the session there, and the services say whether it goes on.
        sig.line = p.caret.line;
        sig.caret = p.caret;
        if (typed && ch == ')') hideSignature();  // until an answer shows it again (an outer call)
        askSignature(0);
        return;
    }
    if (!typed || ch == 0 || p.caret.column == 0 || !p.range().empty() ||
        inStringOrComment({p.caret.line, p.caret.column - 1}))
        return flushOrThrow();
    startSignature(ch);
}

void CodeEditor::Impl::cardsSelectionChanged() {
    Guard g(te);
    const auto a = alive;
    if (hov.mode == CardMode::Diagnostic && te->selections()[te->primary()] != hov.diagSel) closeHoverCard();
    if (def.pending && te->selections() != def.sels) endDefinition();
    if (sig.active) {
        // The caret left the line: the session ends. Across ',' '(' or ')' on it: asked again
        // (the active parameter, or the call, changed). Reads at most kWordWindow bytes.
        const TextPosition caret = te->caret();
        if (caret.line != sig.line) {
            endSignature();
        } else if (caret != sig.caret) {
            const TextPosition from = std::min(caret, sig.caret), to = std::max(caret, sig.caret);
            sig.caret = caret;
            bool crossed = to.column - from.column > kWordWindow;
            if (!crossed) {
                const std::string between = te->document().text({from, to});
                crossed = between.find_first_of(",()") != kNpos;
            }
            if (crossed) {
                askSignature(0);
                if (!*a || !te) return;
            }
        }
    }
    flushOrThrow();
}

void CodeEditor::Impl::cardsViewChanged() {
    const auto a = alive;
    // Carets moved and text changed by code (no hook saw them).
    if (hov.mode == CardMode::Diagnostic &&
        (te->selections()[te->primary()] != hov.diagSel || te->document().revision() != hov.diagRevision))
        closeHoverCard();
    if (sig.active && te->caret().line != sig.line) endSignature();
    if (def.pending && (te->selections() != def.sels || te->document().revision() != def.revision)) endDefinition();
    // Opens refused before the row was laid out.
    if (hov.wantOpen && hov.mode != CardMode::Off) showHoverCard();
    if (sig.wantOpen && sig.active && sig.shown) openSignaturePopup();
    if (*a && te) flushOrThrow();
}

void CodeEditor::Impl::cardsDocumentChanged() {
    if (formatPending) {
        formatPending = false;
        for (const auto& e : services) {
            if (e->format && !e->format->done && e->format->deliver) ++stats.formatDropped;
            stale(e->format);
        }
    }
    if (def.pending) endDefinition();
}

void CodeEditor::Impl::endCards() {
    closeHoverCard();
    endSignature();
    endDefinition();
    if (formatPending) {
        formatPending = false;
        for (const auto& e : services) stale(e->format);
    }
}

void CodeEditor::Impl::cardsTearDown() {
    disconnectCards();
    endCards();
    cancelHoverTimer();
    detail::HoverCard* card = hov.card;
    Popup* hint = sig.popup;
    forgetHoverCard();
    forgetSignaturePopup();
    if (te) {  // an open popup removed closes without emitting closed
        if (card) card->remove(Transition::Immediate);
        if (hint) hint->remove(Transition::Immediate);
    }
}

void CodeEditor::Impl::cardsServiceGone(const Service& s) {
    const auto a = alive;
    const auto drop = [&s](auto& answers) {
        std::erase_if(answers, [&s](const auto& x) { return x.service == &s; });
    };
    drop(hov.answers);
    drop(sig.answers);
    drop(def.answers);
    if (!te) return;
    if (hov.mode == CardMode::Hover) showHoverCard();
    if (sig.active) evaluateSignature();
    if (*a && te && def.pending) evaluateDefinition();
}

// ---- the hover card -------------------------------------------------------------------------------

std::optional<TextRange> CodeEditor::Impl::identifierAround(TextPosition at) const {
    const TextDocument& d = te->document();
    at = d.clamp(at);
    const TextPosition from = d.clamp({at.line, at.column > kWordWindow ? at.column - kWordWindow : 0});
    const TextPosition to = d.clamp({at.line, at.column + kWordWindow});
    const std::string s = d.text({from, to});
    const std::size_t i = at.column - from.column;
    const auto ident = [&s](std::size_t k) { return detail::isIdentByte(static_cast<unsigned char>(s[k])); };
    if (i >= s.size() || !ident(i)) return std::nullopt;
    std::size_t b = i, e = i;
    while (b > 0 && ident(b - 1)) --b;
    while (e < s.size() && ident(e)) ++e;
    return TextRange{{at.line, from.column + b}, {at.line, from.column + e}};
}

bool CodeEditor::Impl::inHoverRange(TextPosition p) const {
    std::optional<TextRange> r;
    for (const auto& x : hov.answers)
        if (x.answered && !emptyHover(x.value) && x.value->range) {
            r = x.value->range;
            break;
        }
    if (!r) r = hov.word;
    if (!r) return p == hov.at;
    const TextRange n = r->start <= r->end ? *r : TextRange{r->end, r->start};
    return (n.start <= p && p < n.end) || p == hov.at;
}

void CodeEditor::Impl::onHoverRested(TextPosition at) {
    if (!te) return;
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te) return;
    if (self.completionOpen()) return;  // the list has the floor
    // A rest inside the shown card's range after the pointer moved within it: the card stays,
    // nothing is asked again.
    if (hov.mode == CardMode::Hover && !hov.resting && self.hoverOpen() && inHoverRange(at)) {
        cancelHoverTimer();
        hov.resting = true;
        return;
    }
    closeHoverCard();  // a previous round's replies stale
    hov.mode = CardMode::Hover;
    hov.left = false;
    hov.resting = true;
    hov.at = at;
    hov.word = identifierAround(at);
    hov.reposition = true;
    const std::uint64_t serial = hov.serial;
    // Above the word when the caret is on a later line, so the card does not cover it.
    hov.placement = te->caret().line > at.line ? Placement::Above : Placement::Below;
    for (const Diagnostic& d : self.diagnosticsAt(at)) hov.diagnostics.push_back(detail::diagnosticText(d));
    const std::function<bool()> still = [this, serial] { return hov.serial == serial && hov.mode == CardMode::Hover; };
    std::vector<std::shared_ptr<Service>> asked;
    if (!offering(FeatureHover, nullptr, still, asked)) return;
    for (const auto& e : asked) hov.answers.push_back({e.get(), false, {}});
    showHoverCard();  // the diagnostics at once
    if (!*a || !te) return;
    askEach<std::optional<HoverInfo>>(
        asked, &Service::hover, &LanguageService::hover, request(at),
        [this, serial](const Service& s, std::optional<HoverInfo>&& h) { onHoverAnswer(s, serial, std::move(h)); },
        still, [this] { closeHoverCard(); });
}

// The hover ended. With the card shown and the pointer still over the text, the round goes on:
// the pointer's moves (onPointerMoved) decide, a rest inside the card's range keeps it, a rest
// elsewhere replaces it, and without a rest or a move (the view moved under a still pointer) it
// closes once a rest would have come. Otherwise the pending replies go stale and the card closes
// kHoverCloseSeconds later unless the pointer is over it (then kHoverCloseSeconds after it
// leaves).
void CodeEditor::Impl::onHoverEnded() {
    if (!te || hov.mode != CardMode::Hover) return;  // nextDiagnostic's card is not the hover's
    Guard g(te);
    hov.resting = false;
    const bool overCard = hov.card && hov.card->pointerOver();
    if (self.hoverOpen() && !overCard && te->state().has(WidgetState::Hovered)) {
        scheduleHoverClose(TextEdit::kHoverSeconds + kHoverCloseSeconds);
        return;
    }
    ++hov.serial;
    for (const auto& e : services) stale(e->hover);
    if (!self.hoverOpen()) closeHoverCard();
    else if (!overCard) scheduleHoverClose(kHoverCloseSeconds);
    flushOrThrow();
}

// The pointer moved to another cluster (TextEdit::pointerMoved, after hoverEnded) while the card
// of an ended hover is shown: inside the card's range the card waits for a rest (closing
// kHoverSeconds + kHoverCloseSeconds after the last such move without one); off it (or off the
// text) the round ends, its pending replies stale, and the card closes kHoverCloseSeconds later
// unless the pointer reaches the card first. Runs no host code but the on-stale callbacks.
void CodeEditor::Impl::onPointerMoved(std::optional<TextPosition> at) {
    if (!te || hov.mode != CardMode::Hover || hov.resting || hov.left || !self.hoverOpen()) return;
    Guard g(te);
    if (at && inHoverRange(*at)) {
        scheduleHoverClose(TextEdit::kHoverSeconds + kHoverCloseSeconds);
        return;
    }
    hov.left = true;
    ++hov.serial;
    for (const auto& e : services) stale(e->hover);
    if (!(hov.card && hov.card->pointerOver())) scheduleHoverClose(kHoverCloseSeconds);
    flushOrThrow();
}

void CodeEditor::Impl::onHoverAnswer(const Service& s, std::uint64_t serial, std::optional<HoverInfo>&& h) {
    if (!te) return;
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te || hov.mode != CardMode::Hover || hov.serial != serial) return;
    for (auto& x : hov.answers)
        if (x.service == &s && !x.answered) {
            x.answered = true;
            x.value = std::move(h);
            break;
        }
    showHoverCard();
}

void CodeEditor::Impl::showDiagnosticCard(TextPosition at) {
    closeHoverCard();
    hov.mode = CardMode::Diagnostic;
    hov.at = at;
    hov.placement = Placement::Below;
    hov.reposition = true;
    hov.diagSel = te->selections()[te->primary()];
    hov.diagRevision = te->document().revision();
    for (const Diagnostic& d : self.diagnosticsAt(at)) hov.diagnostics.push_back(detail::diagnosticText(d));
    showHoverCard();
}

void detail::MixedLabel::show(std::string_view text, std::span<const CodePart> code, bool allCode) {
    std::string shown;
    std::vector<Lines> lines;
    if (allCode || code.empty()) {
        shown = writeMarks(text);
    } else {
        const std::vector<CodePart> parts = tidy(code, text.size());
        std::size_t part = 0;
        std::optional<bool> kind;  // of the lines before; blank ones go with them
        for (std::size_t at = 0; at <= text.size();) {
            const std::size_t end = std::min(text.find('\n', at), text.size());
            const std::string_view line = text.substr(at, end - at);
            while (part < parts.size() && parts[part].end <= at) ++part;
            if (line.find_first_not_of(" \t\r") != kNpos) {
                const bool isCode = part < parts.size() && parts[part].begin < end;
                if (kind && *kind != isCode) lines.push_back({shown.size(), *kind});
                kind = isCode;
            }
            if (at > 0) shown += '\n';
            shown += writeMarks(line);
            at = end + 1;
        }
        allCode = lines.empty() && kind.value_or(false);
        if (!lines.empty()) lines.push_back({shown.size(), *kind});
    }
    setText(std::move(shown));
    setTextDirection(allCode ? TextDirection::LeftToRight : TextDirection::Auto);
    if (lines == lines_) return;
    lines_ = std::move(lines);
    invalidateLayout();  // a line's width depends on the direction it reads in
    invalidatePaint();
}

// Lines [at, l.end) of text(), as they are both measured and painted within `width`.
std::pair<std::string_view, TextSpec> detail::MixedLabel::partOf(std::size_t at, const Lines& l, float width) const {
    std::string_view part = std::string_view(text()).substr(at, l.end - at);
    if (l.end < text().size() && part.ends_with('\r')) part.remove_suffix(1);  // of the break
    TextSpec spec;
    spec.verticalAlign = Align::Start;
    spec.options.maxWidth = std::max(0.f, width);
    spec.options.wrap = wrap();
    spec.options.direction = l.code ? TextDirection::LeftToRight : TextDirection::Auto;
    return {part, spec};
}

Size detail::MixedLabel::measure(Size available) {
    if (lines_.empty()) return Label::measure(available);
    const Insets pad = style().padding;
    Size all{0, 0};
    std::size_t at = 0;
    for (const Lines& l : lines_) {
        const auto [part, spec] = partOf(at, l, available.w - pad.left - pad.right);
        const Size s = measureText(part, spec);
        all.w = std::max(all.w, s.w);
        all.h += s.h;
        at = l.end + 1;
    }
    return {all.w + pad.left + pad.right, all.h + pad.top + pad.bottom};
}

void detail::MixedLabel::paintContent(Painter& p) {
    if (lines_.empty()) return Label::paintContent(p);
    const Rect content = mirrored(bounds().inset(style().padding));
    float y = content.y;
    std::size_t at = 0;
    for (const Lines& l : lines_) {
        const auto [part, spec] = partOf(at, l, content.w);
        const Rect drawn = drawText(p, part, {content.x, y, content.w, content.y + content.h - y}, spec);
        y = drawn.y + drawn.h;
        at = l.end + 1;
    }
}

void CodeEditor::Impl::showHoverCard() {
    // What the card shows: the diagnostics' messages, then (hover) the answers in priority order.
    struct Line {
        std::string_view text;
        const char* tag;
        std::span<const CodePart> parts{};
        bool code = false;  // all of it
    };
    std::vector<Line> lines;
    for (const std::string& d : hov.diagnostics) lines.push_back({d, "code-hover-diagnostic"});
    if (hov.mode == CardMode::Hover)
        for (const auto& x : hov.answers)
            if (x.answered && !emptyHover(x.value)) {
                const bool code = !x.value->language.empty();
                lines.push_back({x.value->text, code ? "code-hover-code" : "", x.value->codeParts, code});
            }
    hov.wantOpen = false;
    if (lines.empty()) {  // an empty card does not open
        if (hov.card && hov.card->isOpen()) hov.card->close();
        hov.reposition = true;
        return;
    }
    if (!ensureHoverCard()) return;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i == hov.labels.size()) {
            auto& l = hov.column->add<detail::MixedLabel>();
            l.setWrap(true);
            hov.labels.push_back(&l);
        }
        detail::MixedLabel& l = *hov.labels[i];
        l.show(lines[i].text, lines[i].parts, lines[i].code);
        if (l.tag() != lines[i].tag) l.setTag(lines[i].tag);
        if (!l.visible()) l.setVisible(true, Transition::Immediate);
    }
    for (std::size_t i = lines.size(); i < hov.labels.size(); ++i)
        if (hov.labels[i]->visible()) hov.labels[i]->setVisible(false, Transition::Immediate);
    if (hov.card->isOpen() && !hov.reposition) return;
    if (!te->openPopupAt(*hov.card, hov.at, hov.placement)) {
        hov.wantOpen = true;  // the row is not laid out yet: retried on viewChanged
        return;
    }
    hov.reposition = false;
    hov.area->setScrollOffset({0, 0});
}

bool CodeEditor::Impl::ensureHoverCard() {
    Window* w = te->window();
    if (!w) return false;
    if (hov.card && hov.card->window() != w) {  // the TextEdit moved to another window
        detail::HoverCard* old = hov.card;
        forgetHoverCard();
        old->remove(Transition::Immediate);
    }
    if (hov.card) return true;
    auto& card = w->overlay().add<detail::HoverCard>();
    card.setTag("code-hover");
    card.setDismissible(false);
    card.setAccessibleRole(AccessRole::Tooltip);  // read with its Labels; not a dialog
    card.layout().maxSize = Size{kCardMaxWidth, kCardMaxHeight};
    // Taller content scrolls inside the capped card (the wheel over it, or its scrollbar).
    auto& area = card.add<ScrollArea>();
    area.setKeyboardScroll(KeyboardScroll::Never);
    auto& column = area.add<Column>();
    column.setSpacing(4);
    card.onPointer = [this](bool inside) {
        // Over the card: it stays; leaving it after the hover ended: it closes a little later.
        if (inside) cancelHoverTimer();
        else if (hov.mode == CardMode::Hover && !hov.resting) scheduleHoverClose(kHoverCloseSeconds);
    };
    hov.cardGone = card.destroyed.connect([this] { forgetHoverCard(); });
    hov.card = &card;
    hov.area = &area;
    hov.column = &column;
    hov.labels.clear();
    hov.reposition = true;
    return true;
}

void CodeEditor::Impl::forgetHoverCard() {
    hov.cardGone.disconnect();
    if (hov.card) hov.card->onPointer = nullptr;
    hov.card = nullptr;
    hov.area = nullptr;
    hov.column = nullptr;
    hov.labels.clear();
}

void CodeEditor::Impl::closeHoverCard() {
    cancelHoverTimer();
    hov.mode = CardMode::Off;
    hov.resting = false;
    hov.wantOpen = false;
    hov.left = false;
    hov.reposition = true;
    hov.word.reset();
    ++hov.serial;
    hov.diagnostics.clear();
    hov.answers.clear();
    for (const auto& e : services) stale(e->hover);
    if (hov.card && hov.card->isOpen()) hov.card->close();
}

void CodeEditor::Impl::scheduleHoverClose(double seconds) {
    cancelHoverTimer();
    Context* c = te ? te->context() : nullptr;
    if (!c) return closeHoverCard();
    hov.timerCtx = c;
    hov.timer = c->addTimer(seconds, [this] {
        hov.timer = TimerId::Invalid;
        if (!te || hov.mode != CardMode::Hover || hov.resting) return;
        if (hov.card && hov.card->pointerOver()) return;  // it closes when the pointer leaves
        Guard g(te);
        closeHoverCard();
        std::exception_ptr dropped;  // a timer cannot propagate to the round's service
        flushStale(dropped);
    });
}

void CodeEditor::Impl::cancelHoverTimer() {
    if (hov.timer != TimerId::Invalid && hov.timerCtx) hov.timerCtx->cancelTimer(hov.timer);
    hov.timer = TimerId::Invalid;
}

// ---- signature help -------------------------------------------------------------------------------

bool CodeEditor::Impl::startSignature(char trigger) {
    const auto a = alive;
    endSignature();
    sig.active = true;
    sig.line = te->caret().line;
    sig.caret = te->caret();
    const bool asked = askSignature(trigger);
    if (!asked && *a && te) endSignature();
    if (*a && te) flushOrThrow();
    return asked;
}

bool CodeEditor::Impl::askSignature(char trigger) {
    const std::uint64_t mine = sig.serial;
    const auto same = [this, mine] { return sig.active && sig.serial == mine; };
    // The services offering signature help now (and holding the trigger character).
    std::vector<std::shared_ptr<Service>> asked;
    const bool ok = offering(
        FeatureSignatureHelp,
        trigger == 0 ? std::function<bool(LanguageService&, const DocumentInfo&)>()
                     : [trigger](LanguageService& svc, const DocumentInfo& doc) {
                           return svc.signatureTriggers(doc).find(trigger) != kNpos;
                       },
        same, asked);
    if (!ok) return false;
    // A new round: the older replies are stale (also those of services not asked again).
    const std::uint64_t serial = ++sig.serial;
    sig.answers.clear();
    for (const auto& e : services) stale(e->signature);
    if (asked.empty()) {
        if (trigger == 0) endSignature();  // nobody offers it any more
        flushOrThrow();
        return false;
    }
    for (const auto& e : asked) sig.answers.push_back({e.get(), false, {}});
    return askEach<std::optional<SignatureHelpInfo>>(
        asked, &Service::signature, &LanguageService::signatureHelp, request(te->caret()),
        [this, serial](const Service& s, std::optional<SignatureHelpInfo>&& v) {
            onSignatureAnswer(s, serial, std::move(v));
        },
        [this, serial] { return sig.active && sig.serial == serial; }, [this] { endSignature(); },
        [this](Request& r) { r = request(te->caret()); });
}

void CodeEditor::Impl::onSignatureAnswer(const Service& s, std::uint64_t serial, std::optional<SignatureHelpInfo>&& v) {
    if (!te) return;
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te || !sig.active || sig.serial != serial) return;
    if (te->caret().line != sig.line) {  // the caret left the line by code (no hook saw it)
        ++stats.staleReplies;
        endSignature();
        return flushOrThrow();
    }
    for (auto& x : sig.answers)
        if (x.service == &s && !x.answered) {
            x.answered = true;
            x.value = std::move(v);
            break;
        }
    evaluateSignature();
    if (*a && te) flushOrThrow();
}

// The highest-priority non-empty answer; a lower one only once every higher one answered empty.
void CodeEditor::Impl::evaluateSignature() {
    for (const auto& x : sig.answers) {
        if (!x.answered) return;  // keeps what it shows until then
        if (!emptySignature(x.value)) return showSignature(*x.value);
    }
    endSignature();
}

void CodeEditor::Impl::showSignature(const SignatureHelpInfo& help) {
    const std::size_t si = help.activeSignature < help.signatures.size() ? help.activeSignature : 0;
    const SignatureInfo& s = help.signatures[si];
    const ParameterInfo* param = help.activeParameter < s.parameters.size() ? &s.parameters[help.activeParameter] : nullptr;
    std::size_t begin = s.label.size(), end = s.label.size();
    if (param) {
        end = std::min(param->end, s.label.size());
        begin = std::min(param->begin, end);
    }
    if (!ensureSignaturePopup()) return;
    const auto showIfAny = [](Label* l) {
        const bool shown = !l->text().empty();
        if (l->visible() != shown) l->setVisible(shown, Transition::Immediate);
    };
    sig.before->setText(detail::writeMarks(std::string_view(s.label).substr(0, begin)));
    sig.param->setText(detail::writeMarks(std::string_view(s.label).substr(begin, end - begin)));
    sig.after->setText(detail::writeMarks(std::string_view(s.label).substr(end)));
    sig.doc->show(s.documentation, s.documentationCode);
    if (param) sig.paramDoc->show(param->documentation, param->documentationCode);
    else sig.paramDoc->show({}, {});
    for (Label* l : std::initializer_list<Label*>{sig.before, sig.param, sig.after, sig.doc, sig.paramDoc}) showIfAny(l);
    sig.shown = true;
    openSignaturePopup();
}

void CodeEditor::Impl::openSignaturePopup() {
    sig.wantOpen = false;
    if (!sig.popup) return;
    if (!te->openPopupAt(*sig.popup, te->caret(), Placement::Above)) {
        sig.wantOpen = true;  // the caret's row is not laid out yet: retried on viewChanged
        return;
    }
    // The completion list stays above the hint (opening raised the hint).
    if (comp.popup && comp.popup->isOpen()) te->openPopupAt(*comp.popup, comp.start);
}

void CodeEditor::Impl::hideSignature() {
    sig.shown = false;
    sig.wantOpen = false;
    if (sig.popup && sig.popup->isOpen()) sig.popup->close();
}

void CodeEditor::Impl::endSignature() {
    sig.active = false;
    ++sig.serial;
    sig.answers.clear();
    for (const auto& e : services) stale(e->signature);
    hideSignature();
}

// The hint sizes to its text, up to the window's width (Popup clamps it there), where the parts
// wrap as running text.
bool CodeEditor::Impl::ensureSignaturePopup() {
    Window* w = te->window();
    if (!w) return false;
    if (sig.popup && sig.popup->window() != w) {  // the TextEdit moved to another window
        Popup* old = sig.popup;
        forgetSignaturePopup();
        old->remove(Transition::Immediate);
    }
    if (sig.popup) return true;
    Popup& popup = w->overlay().add<detail::NamedPopup>(StringId::CodeSignatureName);
    popup.setTag("code-signature");
    popup.setDismissible(false);
    popup.setAccessibleRole(AccessRole::Tooltip);
    auto& row = popup.add<FlowRow>();
    sig.before = &row.add<Label>(std::string());
    sig.param = &row.add<Label>(std::string());
    sig.param->setTag("active-parameter");
    sig.after = &row.add<Label>(std::string());
    sig.doc = &popup.add<detail::MixedLabel>();
    sig.paramDoc = &popup.add<detail::MixedLabel>();
    for (Label* l : {sig.before, sig.param, sig.after}) {
        l->setWrap(true);
        l->setTextDirection(TextDirection::LeftToRight);
    }
    for (detail::MixedLabel* l : {sig.doc, sig.paramDoc}) {
        l->setTag("code-signature-doc");
        l->setWrap(true);
        l->setVisible(false, Transition::Immediate);
    }
    sig.popupGone = popup.destroyed.connect([this] { forgetSignaturePopup(); });
    sig.popup = &popup;
    return true;
}

void CodeEditor::Impl::forgetSignaturePopup() {
    sig.popupGone.disconnect();
    sig.popup = nullptr;
    sig.before = sig.param = sig.after = nullptr;
    sig.doc = sig.paramDoc = nullptr;
    sig.wantOpen = false;
}

// ---- go-to-definition -----------------------------------------------------------------------------

bool CodeEditor::Impl::identifierUnder(TextPosition at, Vec2 pos) const {
    const TextDocument& d = te->document();
    at = d.clamp(at);
    const auto under = [&](TextPosition p) {
        const std::optional<Rect> r = te->rectAt(p);
        if (!r || !r->contains(pos)) return false;
        const std::string s = d.text({p, d.clamp({p.line, p.column + 4})});  // a code point is at most 4 bytes
        return !s.empty() && detail::isIdentByte(static_cast<unsigned char>(s[0]));
    };
    return under(at) || (at.column > 0 && under(d.clamp({at.line, at.column - 1})));
}

bool CodeEditor::Impl::askDefinition(TextPosition at) {
    endDefinition();
    const std::uint64_t mine = def.serial;
    std::vector<std::shared_ptr<Service>> asked;
    if (!offering(FeatureDefinition, nullptr, [this, mine] { return def.serial == mine; }, asked)) return false;
    if (asked.empty()) {
        flushOrThrow();
        return false;
    }
    const std::uint64_t serial = ++def.serial;
    def.pending = true;
    def.sels = te->selections();
    def.revision = te->document().revision();
    for (const auto& e : asked) def.answers.push_back({e.get(), false, {}});
    askEach<std::vector<Location>>(
        asked, &Service::definition, &LanguageService::definition, request(at),
        [this, serial](const Service& s, std::vector<Location>&& l) { onDefinitionAnswer(s, serial, std::move(l)); },
        [this, serial] { return def.pending && def.serial == serial; }, [this] { endDefinition(); });
    return true;
}

void CodeEditor::Impl::onDefinitionAnswer(const Service& s, std::uint64_t serial, std::vector<Location>&& l) {
    if (!te) return;
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te || !def.pending || def.serial != serial) return;
    // The selections or the text moved on by code since the request (no hook saw it).
    if (te->selections() != def.sels || te->document().revision() != def.revision) {
        ++stats.staleReplies;
        endDefinition();
        return flushOrThrow();
    }
    for (auto& x : def.answers)
        if (x.service == &s && !x.answered) {
            x.answered = true;
            x.value = std::move(l);
            break;
        }
    evaluateDefinition();
    if (*a && te) flushOrThrow();
}

void CodeEditor::Impl::evaluateDefinition() {
    for (auto& x : def.answers) {
        if (!x.answered) return;
        if (!x.value.empty()) {
            std::vector<Location> locations = std::move(x.value);
            endDefinition();
            return goTo(std::move(locations));
        }
    }
    endDefinition();  // every answer empty: nothing happens
}

void CodeEditor::Impl::endDefinition() {
    def.pending = false;
    ++def.serial;
    def.sels.clear();
    def.answers.clear();
    for (const auto& e : services) stale(e->definition);
}

// Every location goes to the host (definitionsFound, this document's first); then the first in
// this document is selected and revealed (as input, so the plug-ins and the selectionChanged
// signal see it), or else the host is asked to open the first one.
void CodeEditor::Impl::goTo(std::vector<Location> locations) {
    const auto a = alive;
    const std::string uri = info ? info->uri : std::string();
    std::stable_partition(locations.begin(), locations.end(), [&uri](const Location& l) { return l.uri == uri; });
    // This document's UTF-16 ranges in bytes (the others are the host's to convert).
    const TextDocument& doc = te->document();
    for (Location& l : locations)
        if (l.uri == uri && l.columns == ColumnUnits::Utf16) {
            l.range = {doc.fromUtf16(l.range.start.line, l.range.start.column),
                       doc.fromUtf16(l.range.end.line, l.range.end.column)};
            l.columns = ColumnUnits::Utf8Bytes;
        }
    self.definitionsFound.emit(locations);
    if (!*a || !te) return;
    const Location& first = locations.front();
    if (first.uri != uri) {
        const Location copy = first;  // a handler may destroy the editor
        self.definitionRequested.emit(copy);
        return;
    }
    const TextDocument& d = te->document();
    TextRange r{d.clamp(first.range.start), d.clamp(first.range.end)};
    if (r.end < r.start) std::swap(r.start, r.end);
    TextEdit* t = te;
    t->runAsInputEvent([t, r] { t->setSelection({r.start, r.end}); });
    if (*a && te) te->revealPosition(r.start);
}

// ---- formatting ---------------------------------------------------------------------------------

bool CodeEditor::Impl::askFormat() {
    const auto a = alive;
    if (te->readOnly()) return false;
    std::vector<std::shared_ptr<Service>> asked;
    if (!offering(FeatureFormatting, nullptr, [] { return true; }, asked)) return false;
    if (asked.empty()) return false;
    asked.resize(1);  // the highest-priority one
    for (const auto& e : services) stale(e->format);  // a newer request supersedes a pending one
    formatPending = true;
    const Request req = request(te->caret());
    const std::uint64_t revision = req.revision;
    askEach<std::vector<TextReplace>>(
        asked, &Service::format, &LanguageService::format, req,
        [this, revision](const Service&, std::vector<TextReplace>&& edits) { onFormatAnswer(revision, std::move(edits)); },
        [this] { return formatPending; },
        [this] {
            formatPending = false;
            for (const auto& e : services) stale(e->format);
        });
    return *a && te;
}

// When the document is still at the request's revision and no two edits overlap, the edits, cut
// down to the lines they change (more than kMaxFormatEdits first joined into one replacement of
// the range they span), are applied as input in one applyEdits (EditMerge::Never: one undo step;
// the selections mapped through them, so a caret on a line the formatter left alone stays put).
// Otherwise the reply is dropped whole (counted).
void CodeEditor::Impl::onFormatAnswer(std::uint64_t revision, std::vector<TextReplace>&& edits) {
    if (!te) return;
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te) return;
    formatPending = false;
    const TextDocument& d = te->document();
    if (d.revision() != revision || te->readOnly()) {
        ++stats.formatDropped;
        return;
    }
    for (TextReplace& e : edits) {
        e.range.start = d.clamp(e.range.start);
        e.range.end = d.clamp(e.range.end);
        if (e.range.end < e.range.start) std::swap(e.range.start, e.range.end);
    }
    // In document order (insertions at one place keep their order, before a replacement there).
    std::stable_sort(edits.begin(), edits.end(), [](const TextReplace& x, const TextReplace& y) {
        return x.range.start < y.range.start || (x.range.start == y.range.start && x.range.end < y.range.end);
    });
    for (std::size_t k = 1; k < edits.size(); ++k)
        if (edits[k].range.start < edits[k - 1].range.end) {
            ++stats.formatDropped;
            return;
        }
    if (edits.empty()) return;
    if (edits.size() > kMaxFormatEdits) {
        // One replacement of the span: its text with every edit applied, in one pass.
        TextRange span{edits.front().range.start, edits.front().range.end};
        for (const TextReplace& e : edits) span.end = std::max(span.end, e.range.end);
        const std::string old = d.text(span);
        std::vector<std::size_t> lineStart{0};  // offsets in `old` of the span's lines
        for (std::size_t i = old.find('\n'); i != kNpos; i = old.find('\n', i + 1)) lineStart.push_back(i + 1);
        const auto offsetOf = [&](TextPosition p) {
            const std::size_t k = p.line - span.start.line;
            return k == 0 ? p.column - span.start.column : lineStart[k] + p.column;
        };
        std::string now;
        std::size_t at = 0;
        for (const TextReplace& e : edits) {
            const std::size_t b = offsetOf(e.range.start), x = offsetOf(e.range.end);
            now.append(old, at, b - at);
            now += e.text;
            at = x;
        }
        now.append(old, at, kNpos);
        edits.assign(1, TextReplace{span, std::move(now)});
    }
    std::vector<TextReplace> minimal;
    minimal.reserve(edits.size());
    for (TextReplace& e : edits)
        if (minimise(e, d.text(e.range))) minimal.push_back(std::move(e));
    if (minimal.empty()) return;
    TextEdit* t = te;
    t->runAsInputEvent([t, &minimal] { t->applyEdits(std::move(minimal), {}, EditMerge::Never); });
}

// ---- CodeEditor -------------------------------------------------------------------------------------

bool CodeEditor::triggerSignatureHelp() {
    Impl& d = *impl_;
    if (!d.te) return false;
    Impl::Guard g(d.te);
    const auto a = d.alive;
    d.sync();
    if (!*a || !d.te) return false;
    return d.startSignature(0);
}

bool CodeEditor::goToDefinition() { return impl_->te ? goToDefinition(impl_->te->caret()) : false; }

bool CodeEditor::goToDefinition(TextPosition at) {
    Impl& d = *impl_;
    if (!d.te) return false;
    Impl::Guard g(d.te);
    const auto a = d.alive;
    d.sync();
    if (!*a || !d.te) return false;
    return d.askDefinition(at);
}

bool CodeEditor::formatDocument() {
    Impl& d = *impl_;
    if (!d.te) return false;
    Impl::Guard g(d.te);
    const auto a = d.alive;
    d.sync();
    if (!*a || !d.te) return false;
    return d.askFormat();
}

bool CodeEditor::hoverOpen() const {
    const Impl& d = *impl_;
    return d.te && d.hov.card && d.hov.card->isOpen();
}

bool CodeEditor::signatureOpen() const {
    const Impl& d = *impl_;
    return d.te && d.sig.popup && d.sig.popup->isOpen();
}

}  // namespace wb::code
