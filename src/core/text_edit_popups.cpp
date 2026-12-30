// TextEdit: pop-ups anchored at a text position, hover rest, viewChanged and the context menu.
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "hold_hook.hpp"
#include "menu_detail.hpp"
#include "text_edit_detail.hpp"
#include "touch_selection.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/shortcut.hpp"

namespace wb {

using detail::LineLayout;

// ---- anchored pop-ups ---------------------------------------------------------------------------

std::optional<Rect> TextEdit::caretRect() const {
    Impl& d = *impl_;
    d.flushSels();
    return d.rectAt(d.sels[d.primary].caret, d.trailing[d.primary]);
}

Popup* TextEdit::openPopupAt(Popup& popup, TextPosition at, Placement placement) {
    Impl& d = *impl_;
    Context* c = context();
    if (!c) return nullptr;
    Context::DispatchGuard guard(*c);  // the popup's handlers may remove this TextEdit
    d.flushSels();
    at = d.doc->clamp(at);
    // At the primary caret, its affinity: the popup sits under the drawn caret.
    const std::uint8_t trailing = at == d.sels[d.primary].caret ? d.trailing[d.primary] : detail::kBefore;
    const std::optional<Rect> r = d.rectAt(at, trailing);
    if (!r) return nullptr;
    const std::weak_ptr<int> token = d.alive;
    popup.openNear(*this, mapRectToWindow(*r), placement);  // the drawn rect
    if (token.expired() || !popup.isOpen()) return nullptr;  // refused (a teardown)
    Impl::TrackedPopup* t = d.findTracked(&popup);
    if (!t) {
        auto owned = std::make_unique<Impl::TrackedPopup>();
        t = owned.get();
        t->popup = &popup;
        Popup* const key = &popup;
        t->closedConn = popup.closed.connect([&d, key] { d.dropTracked(key); });
        t->goneConn = popup.destroyed.connect([&d, key] { d.dropTracked(key); });
        d.popups.push_back(std::move(owned));
    }
    t->pos = at;
    t->trailing = trailing;
    t->lost = false;
    t->placed = r;
    return &popup;
}

void TextEdit::closePopups() {
    Impl& d = *impl_;
    if (d.popups.empty()) return;
    std::optional<Context::DispatchGuard> guard;  // closed handlers may remove this TextEdit
    if (Context* c = context()) guard.emplace(*c);
    std::vector<Popup*> list;
    for (const auto& t : d.popups) list.push_back(t->popup);
    const std::weak_ptr<int> token = d.alive;
    for (Popup* p : list) {
        if (!d.findTracked(p)) continue;  // a closed handler dropped or destroyed it
        // Opened again against another anchor (another TextEdit's now): not this one's to close.
        if (p->anchor() != this) {
            d.dropTracked(p);
            continue;
        }
        p->close();
        if (token.expired()) return;
        // Closed without `closed` (it was hidden): dropped. One a handler re-opened stays.
        if (!p->isOpen()) d.dropTracked(p);
    }
}

TextEdit::Impl::TrackedPopup* TextEdit::Impl::findTracked(const Popup* p) {
    for (const auto& t : popups)
        if (t->popup == p) return t.get();
    return nullptr;
}

void TextEdit::Impl::dropTracked(const Popup* p) {
    // The entry's connections may be the ones running: they are only disconnected here, and the
    // signal keeps the running slot alive until it returns.
    std::erase_if(popups, [p](const std::unique_ptr<TrackedPopup>& t) { return t->popup == p; });
}

void TextEdit::Impl::placePopups(const std::weak_ptr<int>& token) {
    if (popups.empty()) return;
    Context::DispatchGuard guard(*self.context());  // closed handlers: removals wait
    std::vector<Popup*> list;
    for (const auto& t : popups) list.push_back(t->popup);
    for (Popup* p : list) {
        TrackedPopup* t = findTracked(p);
        if (!t) continue;
        // A popup closed by the host (or hidden), or opened again against another anchor, is
        // dropped, never re-opened or closed by this TextEdit.
        if (!p->isOpen() || p->anchor() != &self) {
            dropTracked(p);
            continue;
        }
        const std::optional<Rect> r = t->lost ? std::nullopt : rectAt(t->pos, t->trailing);
        if (!r) {
            p->close();
            if (token.expired()) return;
            if (findTracked(p) && !p->isOpen()) dropTracked(p);
            continue;
        }
        if (t->placed != r) {
            t->placed = r;
            p->moveNear(self.mapRectToWindow(*r));  // no raise: a menu opened later stays on top
        }
    }
}

// ---- viewChanged --------------------------------------------------------------------------------

void TextEdit::Impl::checkView() {
    const ViewKey k{origin(), textBox(), lineHeight(), wrapWidth(), rows.totalRows(), viewGen};
    if (viewKey == k) return;
    viewKey = k;
    viewOwed = true;
}

// ---- hover --------------------------------------------------------------------------------------

std::optional<TextPosition> TextEdit::Impl::clusterAt(Vec2 w) {
    syncKey();
    if (rows.totalRows() == 0 || layouts.empty() || layouts.size() != doc->lineCount()) return std::nullopt;
    if (!textBox().contains(w)) return std::nullopt;
    const Vec2 o = origin();
    const float lh = lineHeight();
    if (!(lh > 0)) return std::nullopt;
    const double rowF = std::floor((static_cast<double>(w.y) - o.y) / lh);
    if (rowF < 0 || rowF >= static_cast<double>(rows.totalRows())) return std::nullopt;
    const auto [line, sub] = rows.lineAtRow(static_cast<std::size_t>(rowF));
    if (composeOn(line)) return std::nullopt;
    const LineLayout& L = layout(line);
    if (sub >= L.rows) return std::nullopt;
    const auto row = static_cast<std::uint32_t>(sub);
    const float x = w.x - rowX(L, row);
    if (L.mixed()) {
        const std::optional<std::size_t> over = clusterAtX(L, row, x);
        return over ? std::optional<TextPosition>({line, *over}) : std::nullopt;
    }
    // The nearest stop, moved back to the stop starting the cluster under x.
    std::size_t col = stopAtX(L, row, x);
    const std::size_t rowStart = rowStartCol(L, row), rowEnd = rowEndCol(L, row);
    const std::uint8_t side = col == rowEnd ? detail::kRowEnd : detail::kBefore;
    if (col > rowStart && xOf(L, col, side) > x) col = prevStop(L, col).value_or(rowStart);
    if (col >= rowEnd) return std::nullopt;  // past the row's text
    const std::optional<std::size_t> next = nextStop(L, col);
    if (!next) return std::nullopt;
    const float x0 = xOf(L, col), x1 = xOf(L, *next, detail::kRowEnd);
    if (x < std::min(x0, x1) || x >= std::max(x0, x1)) return std::nullopt;
    return TextPosition{line, col};
}

void TextEdit::Impl::cancelHoverTimer() {
    if (hoverTimer == TimerId::Invalid) return;
    if (Context* c = self.context()) c->cancelTimer(hoverTimer);
    hoverTimer = TimerId::Invalid;
}

void TextEdit::Impl::endHover(bool fromHandler) {
    cancelHoverTimer();
    hoverDue = false;
    hover.reset();
    if (!std::exchange(hoverRestedNow, false)) return;
    if (fromHandler) {
        hoverEndNow = true;
    } else {
        hoverEndOwed = true;
        self.requestAfterLayout();
    }
}

void TextEdit::Impl::hoverMove(const PointerEvent& p) {
    if (dragging) return;
    // Nothing rests while a composition is shown (its candidates own the pointer's attention).
    if (!preedit.empty()) {
        endHover(true);
        notePointer(std::nullopt);
        return;
    }
    const bool off = self.ScrollArea::claimsPointerAt(p.pos, p.type) || gutterBox().contains(p.pos);
    const std::optional<TextPosition> at = off ? std::nullopt : clusterAt(p.pos);
    notePointer(at);
    // Still over the same cluster: the rest goes on.
    if (hover && at && hover->pos == *at) {
        hover->point = p.pos;
        return;
    }
    endHover(true);
    Context* c = self.context();
    if (!at || !c) return;
    hover = Hover{*at, p.pos, self.scrollOffset(), textGen};
    hoverTimer = c->addTimer(kHoverSeconds, [this, token = std::weak_ptr<int>(alive)] {
        if (token.expired()) return;
        hoverTimer = TimerId::Invalid;
        hoverDue = true;  // hoverRested from afterLayout
        self.requestAfterLayout();
    });
}

void TextEdit::Impl::restHover(const std::weak_ptr<int>& token) {
    // A rested hover ends when the view scrolled or the text changed under it.
    // So does one where the view moved (a fold, wrapping, a resize, a font change) and put
    // another cluster, or none, under the still pointer.
    if (hover && hoverRestedNow &&
        (self.scrollOffset() != hover->offset || textGen != hover->textGen ||
         (viewOwed && clusterAt(hover->point) != hover->pos)))
        endHover(false);
    if (std::exchange(hoverEndOwed, false)) {
        self.hoverEnded.emit();
        if (token.expired()) return;
    }
    if (!std::exchange(hoverDue, false) || !hover || hoverRestedNow) return;
    // Still resting on the same cluster, with nothing moved since it started.
    std::optional<Rect> r;
    // The pointer is on this TextEdit itself (not on a child such as the find bar).
    const bool over = self.state().has(WidgetState::Hovered);
    if (over && !dragging && preedit.empty() && self.scrollOffset() == hover->offset && textGen == hover->textGen &&
        clusterAt(hover->point) == hover->pos)
        r = rectAt(hover->pos);
    if (!r) {
        hover.reset();
        return;
    }
    hoverRestedNow = true;
    self.hoverRested.emit(hover->pos, *r);
}

// ---- the context menu ---------------------------------------------------------------------------

void TextEdit::Impl::ensureMenu() {
    if (!editMenuOn) return;
    Window* win = self.window();
    // The host cleared its own menu: this one is installed again.
    if (menu && !self.contextMenu() && menu->window() == win) self.setContextMenu(menu);
    if (menu || !win || self.removalPendingFor(self)) return;
    menu = &win->overlay().add<Menu>();
    menuGone = menu->destroyed.connect([this] {
        menu = nullptr;
        menuFill.disconnect();
        menuGone.disconnect();
    });
    menuFill = menu->aboutToOpen.connect([this](Widget& target, Vec2) { menuOpening(target); });
    if (!self.contextMenu()) self.setContextMenu(menu);
}

template <class F>
void TextEdit::Impl::menuAction(F&& f) {
    Context* c = self.context();
    if (!c) return;
    Context::DispatchGuard guard(*c);  // document handlers may remove this TextEdit
    runEvent(true, std::forward<F>(f));
}

void TextEdit::Impl::menuOpening(Widget& target) {
    // A menu the host installed instead of this one is the host's to fill.
    if (!menu || self.contextMenu() != menu) return;
    Context* c = self.context();
    if (!c) return;
    Context::DispatchGuard guard(*c);
    Menu& m = *menu;
    flushSels();
    m.clear();
    // Opened by code for another target: it offers nothing that would act on the document.
    if (&target != &self) return;
    const bool any = doc->lineCount() > 1 || doc->lineLength(0) > 0;
    // An item in the library's words, showing (not binding) Primary and a key; `f` runs as input.
    const auto add = [&](StringId label, Key k, auto f, bool shift = false) -> MenuItem& {
        return detail::OwnMenuItem::add(m, label, [this, f] { menuAction(f); },
                                        Shortcut{.key = k, .primary = true, .shift = shift});
    };
    if (!readOnly) {
        add(StringId::EditMenuUndo, Key::Z, [this] { undoRedo(false); }).setEnabled(doc->canUndo());
        add(StringId::EditMenuRedo, Key::Z, [this] { undoRedo(true); }, true).setEnabled(doc->canRedo());
        m.addSeparator();
        add(StringId::EditMenuCut, Key::X, [this] { cut(); }).setEnabled(any);
    }
    add(StringId::EditMenuCopy, Key::C, [this] { self.copy(); }).setEnabled(any);
    if (!readOnly) {
        bool clip = false;
        if (PlatformBackend* pl = c->platform()) clip = pl->hasClipboardText();  // no iOS paste prompt
        add(StringId::EditMenuPaste, Key::V, [this] { paste(); }).setEnabled(clip);
    }
    m.addSeparator();
    add(StringId::EditMenuSelectAll, Key::A, [this] { self.selectAll(); }).setEnabled(any);
    add(StringId::EditMenuFind, Key::F, [this] { self.openFind(false); });
    self.contextMenuOpening.emit(m, sels[primary].caret);
}

void TextEdit::windowChanged(Window* old) {
    ScrollArea::windowChanged(old);
    Impl& d = *impl_;
    // The touch selection hides, its overlay widgets moved along (built again at the next show).
    if (d.touchSel) d.touchSel->windowChanged();
    // The move closed the tracked popups (anchored here) and the menu; a hover there is over.
    d.endHover(false);
    Window* win = window();
    if (!d.menu || !win || d.menu->window() == win) return;
    if (!d.menu->moveTo(win->overlay())) {  // the menu is being removed: forget it
        d.menuGone.disconnect();
        d.menuFill.disconnect();
        std::exchange(d.menu, nullptr)->remove(Transition::Immediate);
    }
}

TextEdit& TextEdit::setEditMenu(bool on) {
    Impl& d = *impl_;
    if (d.editMenuOn == on) return *this;
    d.editMenuOn = on;
    if (on) {
        d.ensureMenu();  // in a window now; otherwise after the first layout there
        return *this;
    }
    if (!d.menu) return *this;
    d.menuGone.disconnect();
    d.menuFill.disconnect();
    Menu* m = std::exchange(d.menu, nullptr);
    if (contextMenu() == m) setContextMenu(nullptr);
    if (m->isOpen()) m->close();  // closing returns focus; removing an open popup would not
    m->remove(Transition::Immediate);
    return *this;
}

bool TextEdit::editMenu() const { return impl_->editMenuOn; }

std::optional<Menu*> TextEdit::contextMenuFor(Widget& target, std::optional<Vec2> windowPoint) {
    Impl& d = *impl_;
    // The edit bar's More asks for the text's menu: its point is the bar's, not a press.
    const bool press = &target == this && windowPoint && !d.barMenu;
    // A plug-in took this click's secondary press: no menu opens for it.
    if (press && std::exchange(d.pressTookMenu, false)) return nullptr;
    if (d.editMenuOn && d.menu && !contextMenu() && d.menu->window() == window()) setContextMenu(d.menu);
    // A press in the gutter is gutterPressed's: no menu opens over a host's breakpoint menu.
    if (press && !ScrollArea::claimsPointerAt(*windowPoint, PointerType::Mouse) && d.gutterBox().contains(*windowPoint))
        return nullptr;
    if (!d.menu || contextMenu() != d.menu) return ScrollArea::contextMenuFor(target, windowPoint);
    // The find bar's fields are not the document: the question goes to the ancestors. So does a
    // touch hold's on an editor that cannot take focus (it cannot select either): its finger
    // stays a pan unless an ancestor's menu applies (ruling F-I2).
    if (&target != this || (!isFocusable() && detail::HoldHook::touchHoldAsks(*this))) return std::nullopt;
    return d.menu;
}

void TextEdit::hoverWithinChanged(bool inside) {
    ScrollArea::hoverWithinChanged(inside);
    if (inside) return;
    impl_->endHover(false);  // no user code here: hoverEnded from afterLayout
    impl_->pointerAt.reset();  // reported again when the pointer comes back
    impl_->pointerMovedNow = false;
}

// ---- the edit bar's More ------------------------------------------------------------------------

namespace {

// barMenu for a scope (exceptions included).
struct BarMenuScope {
    bool& flag;
    explicit BarMenuScope(bool& f) : flag(f) { flag = true; }
    ~BarMenuScope() { flag = false; }
    BarMenuScope(const BarMenuScope&) = delete;
    BarMenuScope& operator=(const BarMenuScope&) = delete;
};

}  // namespace

bool TextEdit::Impl::TouchHost::openMoreMenu(Vec2 windowPoint) {
    d.ensureMenu();  // built now when no layout has built it yet
    const BarMenuScope scope(d.barMenu);
    // Refilled with contextMenuOpening, as a context click opens it.
    return detail::ContextMenuHook::open(d.self, windowPoint);
}

bool TextEdit::Impl::TouchHost::moreApplies() {
    d.ensureMenu();
    const BarMenuScope scope(d.barMenu);
    const Rect box = d.textBox();
    return detail::ContextMenuHook::applies(d.self, d.self.mapToWindow(box.center()));
}

// ---- afterLayout --------------------------------------------------------------------------------

void TextEdit::Impl::popupsAfterLayout(const std::weak_ptr<int>& token) {
    ensureMenu();
    try {
        // The flag stays set until viewChanged is emitted, so a throwing handler before it
        // leaves it owed (the catch below asks for another afterLayout).
        if (viewOwed) {
            placePopups(token);
            if (token.expired()) return;
        }
        restHover(token);
        if (token.expired()) return;
        if (std::exchange(viewOwed, false)) self.viewChanged.emit();
    } catch (...) {
        if (!token.expired() && (viewOwed || hoverEndOwed)) self.requestAfterLayout();
        throw;
    }
}

}  // namespace wb
