// CodeEditor's cards and service actions: the hover card (hover answers, and nextDiagnostic's
// messages), signature help, go-to-definition and whole-document formatting. Each request round
// asks the services offering the feature (read at the request, never cached: P10); a newer round,
// the end of what it was for, a removed service, a document replacement and the editor's end make
// its replies stale (their on-stale callbacks queued, then flushed once the editor is consistent).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "code_detail.hpp"
#include "lex_scan.hpp"
#include "widgetbox/code/code_editor.hpp"
#include "widgetbox/menu.hpp"

namespace wb::code {

namespace {

bool emptyHover(const std::optional<HoverInfo>& h) { return !h || h->text.empty(); }

bool emptySignature(const std::optional<SignatureHelpInfo>& s) { return !s || s->signatures.empty(); }

bool noMods(const Modifiers& m) { return !m.shift && !m.ctrl && !m.alt && !m.super; }

}  // namespace

// ---- connections and hooks ----------------------------------------------------------------------

void CodeEditor::Impl::connectCards() {
    TextEdit& t = *te;
    restedConn = t.hoverRested.connect([this](TextPosition at, Rect) { onHoverRested(at); });
    hoverEndedConn = t.hoverEnded.connect([this] { onHoverEnded(); });
    menuConn = t.contextMenuOpening.connect([this](Menu& menu, TextPosition at) {
        if (!te) return;
        Guard g(te);
        const auto a = alive;
        sync();
        if (!*a || !te || !anyService(FeatureDefinition) || !*a || !te) return;
        // The item may run after the editor went (a menu kept open): it checks first.
        menu.addAction("Go to Definition", [this, a, at] {
            if (*a && te) self.goToDefinition(at);
        });
    });
}

void CodeEditor::Impl::disconnectCards() {
    restedConn.disconnect();
    hoverEndedConn.disconnect();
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

bool CodeEditor::Impl::cardsKey(const KeyEvent& k) {
    sig.typed = 0;  // a key starts a new event; its text input (if any) comes after
    const bool primary = (k.mods.ctrl || k.mods.super) && !k.mods.alt;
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
        if (p.caret.line != sig.line) {
            endSignature();
            return flushOrThrow();
        }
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
    if (hov.mode == CardMode::Diagnostic && te->selections()[te->primary()] != hov.diagSel) closeHoverCard();
    if (sig.active && te->caret().line != sig.line) endSignature();
    if (def.pending && te->selections() != def.sels) endDefinition();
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
        if (card) card->remove();
        if (hint) hint->remove();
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

void CodeEditor::Impl::onHoverRested(TextPosition at) {
    if (!te) return;
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te) return;
    if (self.completionOpen()) return;  // the list has the floor
    closeHoverCard();  // a previous round's replies stale
    hov.mode = CardMode::Hover;
    hov.resting = true;
    hov.at = at;
    hov.reposition = true;
    const std::uint64_t serial = hov.serial;
    // Above the word when the caret is on a later line, so the card does not cover it.
    hov.placement = te->caret().line > at.line ? Placement::Above : Placement::Below;
    for (const Diagnostic& d : self.diagnosticsAt(at)) hov.diagnostics.push_back(detail::diagnosticText(d));
    // The services offering hover now, in priority order.
    const std::shared_ptr<const DocumentInfo> doc = info;
    std::vector<std::shared_ptr<Service>> asked;
    const std::vector<std::shared_ptr<Service>> snapshot = services;
    for (const auto& e : snapshot) {
        if (e->removed || !e->open || !doc) continue;
        const std::shared_ptr<LanguageService> svc = e->service;
        const bool offers = (svc->features() & FeatureHover) != 0;
        if (!*a || !te || info != doc || hov.serial != serial || hov.mode != CardMode::Hover) return;
        if (offers) asked.push_back(e);
    }
    for (const auto& e : asked) hov.answers.push_back({e.get(), false, {}});
    showHoverCard();  // the diagnostics at once
    if (!*a || !te) return;
    std::exception_ptr error;
    const Request req = request(at);
    for (const auto& e : asked) {
        if (e->removed || !e->open) continue;
        const Service* raw = e.get();
        Reply<std::optional<HoverInfo>> reply = makeReply<std::optional<HoverInfo>>(
            e->hover, [this, raw, serial](std::optional<HoverInfo>&& h) { onHoverAnswer(*raw, serial, std::move(h)); });
        if (!flushStale(error)) break;
        if (!te || info != req.doc || hov.serial != serial || hov.mode != CardMode::Hover) break;
        try {
            e->service->hover(req, std::move(reply));
        } catch (...) {
            if (*a && te && hov.serial == serial) {
                closeHoverCard();
                std::exception_ptr ignored;
                flushStale(ignored);
            }
            throw;
        }
        if (!*a || !te || info != req.doc || hov.serial != serial) break;
    }
    if (*a) flushStale(error);  // the previous round's, when nobody was asked
    if (error) std::rethrow_exception(error);
}

void CodeEditor::Impl::onHoverEnded() {
    if (!te || hov.mode != CardMode::Hover) return;  // nextDiagnostic's card is not the hover's
    Guard g(te);
    hov.resting = false;
    ++hov.serial;
    for (const auto& e : services) stale(e->hover);
    if (!self.hoverOpen()) closeHoverCard();
    else if (!hov.card->pointerOver()) scheduleHoverClose();
    flushOrThrow();
}

void CodeEditor::Impl::onHoverAnswer(const Service& s, std::uint64_t serial, std::optional<HoverInfo>&& h) {
    if (!te) return;
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te || hov.mode != CardMode::Hover || hov.serial != serial || !hov.resting) return;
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

void CodeEditor::Impl::showHoverCard() {
    // What the card shows: the diagnostics' messages, then (hover) the answers in priority order.
    struct Line {
        const std::string* text;
        const char* tag;
    };
    std::vector<Line> lines;
    for (const std::string& d : hov.diagnostics) lines.push_back({&d, "code-hover-diagnostic"});
    if (hov.mode == CardMode::Hover)
        for (const auto& x : hov.answers)
            if (x.answered && !emptyHover(x.value))
                lines.push_back({&x.value->text, x.value->language.empty() ? "" : "code-hover-code"});
    hov.wantOpen = false;
    if (lines.empty()) {  // an empty card does not open
        if (hov.card && hov.card->isOpen()) hov.card->close();
        hov.reposition = true;
        return;
    }
    if (!ensureHoverCard()) return;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i == hov.labels.size()) {
            Label& l = hov.column->add<Label>(std::string());
            l.setWrap(true);
            hov.labels.push_back(&l);
        }
        Label& l = *hov.labels[i];
        if (l.text() != *lines[i].text) l.setText(*lines[i].text);
        if (l.tag() != lines[i].tag) l.setTag(lines[i].tag);
        if (!l.visible()) l.setVisible(true);
    }
    for (std::size_t i = lines.size(); i < hov.labels.size(); ++i)
        if (hov.labels[i]->visible()) hov.labels[i]->setVisible(false);
    if (hov.card->isOpen() && !hov.reposition) return;
    if (!te->openPopupAt(*hov.card, hov.at, hov.placement)) {
        hov.wantOpen = true;  // the row is not laid out yet: retried on viewChanged
        return;
    }
    hov.reposition = false;
}

bool CodeEditor::Impl::ensureHoverCard() {
    Window* w = te->window();
    if (!w) return false;
    if (hov.card && hov.card->window() != w) {  // the TextEdit moved to another window
        detail::HoverCard* old = hov.card;
        forgetHoverCard();
        old->remove();
    }
    if (hov.card) return true;
    auto& card = w->overlay().add<detail::HoverCard>();
    card.setTag("code-hover");
    card.setDismissible(false);
    card.layout().maxSize.w = kCardMaxWidth;
    auto& column = card.add<Column>();
    column.setSpacing(4);
    card.onPointer = [this](bool inside) {
        // Over the card: it stays; leaving it after the hover ended: it closes a little later.
        if (inside) cancelHoverTimer();
        else if (hov.mode == CardMode::Hover && !hov.resting) scheduleHoverClose();
    };
    hov.cardGone = card.destroyed.connect([this] { forgetHoverCard(); });
    hov.card = &card;
    hov.column = &column;
    hov.labels.clear();
    hov.reposition = true;
    return true;
}

void CodeEditor::Impl::forgetHoverCard() {
    hov.cardGone.disconnect();
    if (hov.card) hov.card->onPointer = nullptr;
    hov.card = nullptr;
    hov.column = nullptr;
    hov.labels.clear();
}

void CodeEditor::Impl::closeHoverCard() {
    cancelHoverTimer();
    hov.mode = CardMode::Off;
    hov.resting = false;
    hov.wantOpen = false;
    hov.reposition = true;
    ++hov.serial;
    hov.diagnostics.clear();
    hov.answers.clear();
    for (const auto& e : services) stale(e->hover);
    if (hov.card && hov.card->isOpen()) hov.card->close();
}

void CodeEditor::Impl::scheduleHoverClose() {
    cancelHoverTimer();
    Context* c = te ? te->context() : nullptr;
    if (!c) return closeHoverCard();
    hov.timerCtx = c;
    hov.timer = c->addTimer(kHoverCloseSeconds, [this] {
        hov.timer = TimerId::Invalid;
        if (!te || hov.mode != CardMode::Hover || hov.resting) return;
        if (hov.card && hov.card->pointerOver()) return;  // it closes when the pointer leaves
        Guard g(te);
        closeHoverCard();
        std::exception_ptr dropped;  // nothing is pending once the hover ended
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
    const bool asked = askSignature(trigger);
    if (!asked && *a && te) endSignature();
    if (*a && te) flushOrThrow();
    return asked;
}

bool CodeEditor::Impl::askSignature(char trigger) {
    const auto a = alive;
    std::exception_ptr error;
    // The services offering signature help now (and holding the trigger character).
    const std::shared_ptr<const DocumentInfo> doc = info;
    const std::uint64_t mine = sig.serial;
    std::vector<std::shared_ptr<Service>> asked;
    const std::vector<std::shared_ptr<Service>> snapshot = services;
    for (const auto& e : snapshot) {
        if (e->removed || !e->open || !doc) continue;
        const std::shared_ptr<LanguageService> svc = e->service;
        const bool offers = (svc->features() & FeatureSignatureHelp) != 0;
        if (!*a || !te || info != doc || !sig.active || sig.serial != mine) return false;
        if (!offers) continue;
        if (trigger != 0) {
            const std::string triggers = svc->signatureTriggers(*doc);
            if (!*a || !te || info != doc || !sig.active || sig.serial != mine) return false;
            if (triggers.find(trigger) == std::string::npos) continue;
        }
        asked.push_back(e);
    }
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
    const Request req = request(te->caret());
    bool any = false;
    for (const auto& e : asked) {
        if (e->removed || !e->open) continue;
        const Service* raw = e.get();
        Reply<std::optional<SignatureHelpInfo>> reply = makeReply<std::optional<SignatureHelpInfo>>(
            e->signature,
            [this, raw, serial](std::optional<SignatureHelpInfo>&& s) { onSignatureAnswer(*raw, serial, std::move(s)); });
        any = true;
        if (!flushStale(error)) break;  // the superseded replies' callbacks, before the request
        if (!te || info != req.doc || sig.serial != serial || !sig.active) break;
        try {
            e->service->signatureHelp(req, std::move(reply));
        } catch (...) {
            if (*a && te && sig.serial == serial) {
                endSignature();
                std::exception_ptr ignored;
                flushStale(ignored);
            }
            throw;
        }
        if (!*a || !te || info != req.doc || sig.serial != serial || !sig.active) break;
    }
    if (error) std::rethrow_exception(error);
    return any;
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
    const auto set = [](Label* l, std::string text) {
        if (l->text() != text) l->setText(std::move(text));
        const bool shown = !l->text().empty();
        if (l->visible() != shown) l->setVisible(shown);
    };
    set(sig.before, s.label.substr(0, begin));
    set(sig.param, s.label.substr(begin, end - begin));
    set(sig.after, s.label.substr(end));
    set(sig.doc, s.documentation);
    set(sig.paramDoc, param ? param->documentation : std::string());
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

bool CodeEditor::Impl::ensureSignaturePopup() {
    Window* w = te->window();
    if (!w) return false;
    if (sig.popup && sig.popup->window() != w) {  // the TextEdit moved to another window
        Popup* old = sig.popup;
        forgetSignaturePopup();
        old->remove();
    }
    if (sig.popup) return true;
    Popup& popup = w->overlay().add<Popup>();
    popup.setTag("code-signature");
    popup.setDismissible(false);
    popup.layout().maxSize.w = kCardMaxWidth;
    auto& row = popup.add<Row>();
    sig.before = &row.add<Label>(std::string());
    sig.param = &row.add<Label>(std::string());
    sig.param->setTag("active-parameter");
    sig.after = &row.add<Label>(std::string());
    sig.doc = &popup.add<Label>(std::string());
    sig.paramDoc = &popup.add<Label>(std::string());
    for (Label* l : {sig.doc, sig.paramDoc}) {
        l->setTag("code-signature-doc");
        l->setWrap(true);
        l->setVisible(false);
    }
    sig.popupGone = popup.destroyed.connect([this] { forgetSignaturePopup(); });
    sig.popup = &popup;
    return true;
}

void CodeEditor::Impl::forgetSignaturePopup() {
    sig.popupGone.disconnect();
    sig.popup = nullptr;
    sig.before = sig.param = sig.after = sig.doc = sig.paramDoc = nullptr;
    sig.wantOpen = false;
}

// ---- go-to-definition -----------------------------------------------------------------------------

bool CodeEditor::Impl::identifierAt(TextPosition at) const {
    const TextDocument& d = te->document();
    at = d.clamp(at);
    const auto identAt = [&d](TextPosition from, TextPosition to) {
        const std::string s = d.text({from, to});
        return !s.empty() && detail::isIdentByte(static_cast<unsigned char>(s[0]));
    };
    if (identAt(at, d.clamp({at.line, at.column + 4}))) return true;  // a code point is at most 4 bytes
    return at.column > 0 && identAt(d.clamp({at.line, at.column - 1}), at);
}

bool CodeEditor::Impl::askDefinition(TextPosition at) {
    const auto a = alive;
    endDefinition();
    const std::shared_ptr<const DocumentInfo> doc = info;
    const std::uint64_t mine = def.serial;
    std::vector<std::shared_ptr<Service>> asked;
    const std::vector<std::shared_ptr<Service>> snapshot = services;
    for (const auto& e : snapshot) {
        if (e->removed || !e->open || !doc) continue;
        const std::shared_ptr<LanguageService> svc = e->service;
        const bool offers = (svc->features() & FeatureDefinition) != 0;
        if (!*a || !te || info != doc || def.serial != mine) return false;
        if (offers) asked.push_back(e);
    }
    if (asked.empty()) {
        flushOrThrow();
        return false;
    }
    const std::uint64_t serial = ++def.serial;
    def.pending = true;
    def.sels = te->selections();
    def.revision = te->document().revision();
    for (const auto& e : asked) def.answers.push_back({e.get(), false, {}});
    const Request req = request(at);
    std::exception_ptr error;
    for (const auto& e : asked) {
        if (e->removed || !e->open) continue;
        const Service* raw = e.get();
        Reply<std::vector<Location>> reply = makeReply<std::vector<Location>>(
            e->definition,
            [this, raw, serial](std::vector<Location>&& l) { onDefinitionAnswer(*raw, serial, std::move(l)); });
        if (!flushStale(error)) break;
        if (!te || info != req.doc || def.serial != serial || !def.pending) break;
        try {
            e->service->definition(req, std::move(reply));
        } catch (...) {
            if (*a && te && def.serial == serial) {
                endDefinition();
                std::exception_ptr ignored;
                flushStale(ignored);
            }
            throw;
        }
        if (!*a || !te || info != req.doc || def.serial != serial || !def.pending) break;
    }
    if (error) std::rethrow_exception(error);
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
            const std::vector<Location> locations = std::move(x.value);
            endDefinition();
            return goTo(locations);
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

// The first location in this document is selected and revealed (as input, so the plug-ins and
// the selectionChanged signal see it); else the host is told of the first one.
void CodeEditor::Impl::goTo(const std::vector<Location>& locations) {
    const auto a = alive;
    const std::string uri = info ? info->uri : std::string();
    for (const Location& l : locations) {
        if (l.uri != uri) continue;
        const TextDocument& d = te->document();
        TextRange r{d.clamp(l.range.start), d.clamp(l.range.end)};
        if (r.end < r.start) std::swap(r.start, r.end);
        TextEdit* t = te;
        t->runAsInputEvent([t, r] { t->setSelection({r.start, r.end}); });
        if (*a && te) te->revealPosition(r.start);
        return;
    }
    const Location first = locations.front();  // a handler may destroy the editor
    self.definitionRequested.emit(first);
}

// ---- formatting ---------------------------------------------------------------------------------

bool CodeEditor::Impl::askFormat() {
    const auto a = alive;
    if (te->readOnly()) return false;
    const std::shared_ptr<const DocumentInfo> doc = info;
    std::shared_ptr<Service> chosen;
    const std::vector<std::shared_ptr<Service>> snapshot = services;
    for (const auto& e : snapshot) {  // by priority: the first offering formatting
        if (e->removed || !e->open || !doc) continue;
        const std::shared_ptr<LanguageService> svc = e->service;
        const bool offers = (svc->features() & FeatureFormatting) != 0;
        if (!*a || !te || info != doc) return false;
        if (offers) {
            chosen = e;
            break;
        }
    }
    if (!chosen) return false;
    for (const auto& e : services) stale(e->format);  // a newer request supersedes a pending one
    formatPending = true;
    const Request req = request(te->caret());
    const std::uint64_t revision = req.revision;
    Reply<std::vector<TextReplace>> reply = makeReply<std::vector<TextReplace>>(
        chosen->format, [this, revision](std::vector<TextReplace>&& edits) { onFormatAnswer(revision, std::move(edits)); });
    std::exception_ptr error;
    if (!flushStale(error) || !te || info != req.doc || chosen->removed || !chosen->open || !formatPending) {
        if (error) std::rethrow_exception(error);
        return *a && te;
    }
    try {
        chosen->service->format(req, std::move(reply));
    } catch (...) {
        if (*a && te) {
            formatPending = false;
            stale(chosen->format);
            std::exception_ptr ignored;
            flushStale(ignored);
        }
        throw;
    }
    if (error) std::rethrow_exception(error);
    return true;
}

// Applied, as input, in one applyEdits (EditMerge::Never: one undo step; the selections mapped
// through the edits) when the document is still at the request's revision and no two edits
// overlap; otherwise dropped whole (counted).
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
    TextEdit* t = te;
    t->runAsInputEvent([t, &edits] { t->applyEdits(std::move(edits), {}, EditMerge::Never); });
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
