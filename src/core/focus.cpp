// Focus: the per-window focused widget, keyboard/gamepad routing, Tab order and spatial navigation.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "animation_detail.hpp"
#include "focus_nav.hpp"
#include "gesture_arena.hpp"
#include "menu_detail.hpp"
#include "source_walk.hpp"
#include "toast_detail.hpp"
#include "tree_detail.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_field.hpp"
#include "layout_detail.hpp"

namespace wb {

namespace {

// See detail::routedKey. Per thread: Contexts on different threads route keys independently.
thread_local const KeyEvent* gRoutedKey = nullptr;

// Leases one of a window's reused lists (Window::navScratch_ for a navigation, bindingScratch_
// for a binding chain): `list` holds it, cleared, and goes back when the lease ends, so its
// capacity is reused. A use nested in a handler (a navigation from a focus handler, a binding
// routed from a command) finds the member empty (moved out) and grows a list of its own, which
// goes back only if it is the larger.
template <class T>
struct ScratchLease {
    std::vector<T>& home;
    std::vector<T> list;
    explicit ScratchLease(std::vector<T>& h) : home(h), list(std::move(h)) { list.clear(); }
    ScratchLease(const ScratchLease&) = delete;
    ScratchLease& operator=(const ScratchLease&) = delete;
    ~ScratchLease() {
        if (list.capacity() >= home.capacity()) home = std::move(list);
    }
};
using NavScratch = ScratchLease<Widget*>;
using ChainScratch = ScratchLease<const Widget*>;

bool effectivelyVisible(const Widget* w) {
    for (; w; w = w->parent())
        if (!w->visible()) return false;
    return true;
}

}  // namespace

void Widget::focus() {
    if (window_ && window_->takesFocus(*this)) window_->setFocus(this);
}

bool Window::takesFocus(const Widget& w) const {
    if (w.window_ != this || !w.isFocusable() || !w.enabled() || !effectivelyVisible(&w)) return false;
    // Not in a subtree that is being destroyed or waits for a deferred removal.
    for (const Widget* x = &w; x; x = x->parent_)
        if (x->dying_ || x->inputExcluded_) return false;
    if (ctx_->removalPending(w)) return false;
    return inModalRegion(w);  // refused while a modal holds the window
}

void Window::returnFocusTo(Widget& w) {
    struct Returning {
        bool& flag;
        explicit Returning(bool& f) : flag(f) { flag = true; }
        ~Returning() { flag = false; }
    } returning{focusReturns_};
    w.focus();
}

void Window::setFocus(Widget* w) {
    if (focused_ == w) return;
    if (w && kind_ == WindowKind::Preview) return;  // a drag's ghost never takes focus
    // Handlers run under a dispatch scope, so a widget they remove outlives this call.
    Context::DispatchGuard guard(*ctx_);
    // A navigation's move (NavMove): only the first change it makes is the user's; a change
    // made by a handler meanwhile is code focus.
    const bool navigated = std::exchange(navMove_, false);
    Widget* old = std::exchange(focused_, w);
    // blurred is only owed to a widget whose focused signal was emitted.
    const bool owed = std::exchange(focusAnnounced_, false);
    if (old && !playerHolds(old)) old->setStateFlag(WidgetState::Focused, false);  // a player's stays
    if (w) w->setStateFlag(WidgetState::Focused, true);
    // The internal hooks: no user code, so both run before either signal.
    if (old) old->focusChanged(false);
    if (w) w->focusChanged(true);
    focusReturns_ = false;  // a focus that a handler gives from here on is its own
    focusWithinMoved(old, w);
    // Focus groups' memory: no user code, no allocation.
    if (w) rememberFocus(*w);
    focusMovedForTooltip();  // setTooltipOnFocus (no user code)
    ctx_->requestRedraw();
    // Losing focus to a removal runs inside Widget::teardown, which is noexcept: that is the
    // destruction path too, so a throwing platform is swallowed there.
    bool oldDying = false;
    for (const Widget* x = old; x && !oldDying; x = x->parent_) oldDying = x->dying_;
    try {
        // A change owed by a destruction is reported first, then this one, before the widgets'
        // own signals (a handler moving focus again reports its change after this one).
        emitOwedFocusChanged();
        focusChanged.emit(old, w);
        if (old && owed) old->blurred.emit();
        // A blurred handler may have moved focus again; then w's focused signal would be stale.
        if (w && focused_ == w) {
            focusAnnounced_ = true;
            w->focused.emit();
        }
    } catch (...) {
        // Text input still follows the focus the handler left; the handler's error wins over
        // a platform error.
        try {
            syncTextInput(oldDying);
        } catch (...) {
        }
        throw;
    }
    syncTextInput(oldDying);
    // Last: w stays alive under the guard, and nothing is used after the emit.
    if (navigated && w && focused_ == w) ctx_->emitFeedback(UiFeedback::FocusMove, w);
}

void Window::emitOwedFocusChanged() {
    if (!std::exchange(focusChangedOwed_, false) || tearingDown_) return;
    focusChanged.emit(nullptr, nullptr);  // the old widget is gone
}

void Window::clearFocus() { setFocus(nullptr); }

namespace {
// Whether w ends the search for what can do an edit action: the text is its own. Read-only ones take
// no text input, so they are told by their role (a ComboBox has another).
bool isTextWidget(const Widget& w) {
    if (w.acceptsTextInput()) return true;
    const Role r = w.role();
    return r == Role::TextField || r == Role::TextEdit || dynamic_cast<const TextField*>(&w);
}
}  // namespace

Widget* Window::editTarget(EditAction a) const {
    Widget* from = focused_;
    // Each turn leaves one open popup, or the menu bar; popups that return the focus to each other end it.
    for (std::size_t turns = popups_.size() + 2; from && turns > 0; --turns) {
        if (!takesFocus(*from)) return nullptr;
        if (const auto* title = dynamic_cast<const MenuBarItem*>(from)) {
            const MenuBar* bar = title->bar();
            from = bar ? bar->savedFocus_ : nullptr;
            continue;
        }
        Widget* next = nullptr;
        for (Widget* w = from; w; w = w->parent_) {
            if (w->canPerformEditAction(a)) return w;
            if (isTextWidget(*w)) return nullptr;
            if (w->parent_ == overlayPtr_)
                if (const auto* p = dynamic_cast<const Popup*>(w); p && p->isOpen()) next = p->focusReturnTarget();
            // Nothing around a modal is reached from inside it, as for the key bindings.
            if (w == modal()) break;
        }
        from = next;
    }
    return nullptr;
}

bool Window::performEdit(EditAction a) {
    Context::DispatchGuard guard(*ctx_);  // the handlers may remove the widget or destroy this window
    Widget* const w = editTarget(a);
    return w && w->performEditAction(a);
}

bool Window::canPerformEdit(EditAction a) const { return editTarget(a) != nullptr; }

void Window::focusWithinMoved(Widget* old, Widget* now, const Widget* dying) noexcept {
    // The old chain was told before its subtree was detached (Widget::removeNow).
    if (std::exchange(focusWithinGone_, false)) old = nullptr;
    // As Window::setHover: no allocation, the destruction path reaches this.
    auto depth = [](const Widget* x) {
        std::size_t d = 0;
        for (; x; x = x->parent_) ++d;
        return d;
    };
    const Widget* a = old;
    const Widget* b = now;
    std::size_t da = depth(a), db = depth(b);
    for (; da > db; --da) a = a->parent_;
    for (; db > da; --db) b = b->parent_;
    while (a != b) {
        a = a->parent_;
        b = b->parent_;
    }
    const Widget* const common = a;
    bool skip = dying && detail::within(old, *dying);
    for (Widget* x = old; x != common; x = x->parent_) {
        if (skip) {
            skip = x != dying;
            continue;
        }
        x->focusWithinChanged(false);
    }
    for (Widget* x = now; x != common; x = x->parent_) x->focusWithinChanged(true);
}

void Window::syncTextInput(bool silent) {
    const bool want = focused_ && focused_->acceptsTextInput();
    const TextInputOptions options = want ? focused_->textInputOptions() : TextInputOptions{};
    if (want == textInputActive_ && (!want || options == textInputOptions_)) return;
    if (want != textInputActive_) sentArea_.reset();  // a new start sends the area again
    textInputActive_ = want;
    textInputOptions_ = options;
    if (!ctx_->platform_) return;
    const std::optional<TextInputOptions> sent = want ? std::optional(options) : std::nullopt;
    if (!silent) {
        ctx_->platform_->setTextInput(id_, sent);
        return;
    }
    try {
        ctx_->platform_->setTextInput(id_, sent);
    } catch (...) {
        // The destruction path runs no user code and must not throw.
    }
}

void Window::reassertTextInput() {
    if (textInputActive_ && ctx_->platform_) ctx_->platform_->setTextInput(id_, textInputOptions_);
}

void Window::sendTextInputArea() {
    if (!textInputActive_ || !focused_ || !ctx_->platform_) return;
    // Ruling [T12]: only the focused widget is asked (a field answers even when unfocused).
    const std::optional<TextInputArea> a = focused_->textInputArea();
    if (!a) return;
    const float s = ctx_->userScale();
    // The area is in the focused widget's frame: the platform gets its drawn box, with the caret
    // mapped along (its x relative to the box).
    const Rect box = focused_->mapRectToWindow(a->rect);
    const float caretX = focused_->mapToWindow({a->rect.x + a->cursorX, a->rect.y}).x - box.x;
    const TextInputArea scaled{{box.x * s, box.y * s, box.w * s, box.h * s}, caretX * s};
    if (sentArea_) {
        constexpr float kSlop = 0.5f;  // platform logical units
        const TextInputArea& o = *sentArea_;
        const bool moved = std::abs(scaled.rect.x - o.rect.x) > kSlop || std::abs(scaled.rect.y - o.rect.y) > kSlop ||
                           std::abs(scaled.rect.w - o.rect.w) > kSlop || std::abs(scaled.rect.h - o.rect.h) > kSlop ||
                           std::abs(scaled.cursorX - o.cursorX) > kSlop;
        if (!moved) return;
    }
    ctx_->platform_->setTextInputArea(id_, scaled);
    sentArea_ = scaled;
}

void Window::collectFocusable(Widget& w, std::vector<Widget*>& out) const {
    // A hidden, disabled or doomed widget hides its whole subtree, so reaching w means no
    // ancestor is any of those: w's own flags decide (O(1) per node).
    if (!w.visible_ || !w.enabled_ || w.dying_ || w.pendingRemoval_ || w.inputExcluded_) return;
    if (w.isFocusable()) out.push_back(&w);
    for (auto& c : w.children_) collectFocusable(*c, out);
}

std::vector<Widget*> Window::focusOrder() const {
    std::vector<Widget*> list;
    focusOrderInto(list);
    return list;
}

void Window::focusOrderInto(std::vector<Widget*>& list) const {
    list.clear();
    if (kind_ == WindowKind::Preview) return;  // nothing in a drag's ghost is navigable
    if (Widget* m = modal()) {
        // The modal region only: the modal's subtree (when it shows), then the overlay children
        // stacked above it.
        // The modal itself is never a navigation target (a Dialog takes focus only as open()'s
        // fallback, or from a click on it).
        if (overlayPtr_->visible_ && effectivelyVisible(m->parent_) && m->enabled()) {
            collectFocusable(*m, list);
            std::erase(list, m);
        }
        if (!overlayPtr_->visible_) return;
        for (auto& c : overlayPtr_->children_)
            if (!detail::within(m, *c) && inModalRegion(*c)) collectFocusable(*c, list);
        return;
    }
    collectFocusable(*rootPtr_, list);
    collectFocusable(*overlayPtr_, list);
}

// The overlay child that holds w (w itself when it is one), or null outside the overlay.
namespace {
const Widget* overlayChildOf(const Widget* w, const Widget& overlay) {
    for (; w; w = w->parent())
        if (w->parent() == &overlay) return w;
    return nullptr;
}
}  // namespace

bool Window::inModalRegion(const Widget& w, bool pointer) const {
    const Widget* m = modal();
    if (!m || detail::within(&w, *m)) return true;
    const Widget* top = overlayChildOf(&w, *overlayPtr_);
    if (!top) return false;
    // Toasts stay clickable above a modal, but nothing in them is a focus, Tab or key-binding
    // target while it is up.
    if (detail::isToastStack(*top)) return pointer;
    // A popup is in the region only when it is anchored (in turn) inside the modal: one opened
    // from code next to a widget outside it stays blocked.
    if (dynamic_cast<const Popup*>(top)) return themeChainReaches(*top, *m);
    const Widget* mtop = overlayChildOf(m, *overlayPtr_);
    if (!mtop) return true;  // a modal in the root leaves the overlay above it
    return overlayPtr_->indexOf(*top) > overlayPtr_->indexOf(*mtop);
}

bool Window::onModalStack(const Widget& w) const {
    return std::find(modals_.begin(), modals_.end(), &w) != modals_.end();
}

bool Window::focusFirstIn(Widget& w) {
    Context::DispatchGuard guard(*ctx_);  // focus handlers: removals wait, the list stays valid
    NavScratch scratch(navScratch_);
    std::vector<Widget*>& list = scratch.list;
    for (auto& c : w.children_) collectFocusable(*c, list);
    for (Widget* x : list) {
        if (x->skipsTab()) continue;
        x->focus();
        if (focused_ == x) return true;
    }
    return false;
}

void Window::pushModal(Widget& w) {
    if (w.window_ != this) throw std::logic_error("wb::Window::pushModal: the widget must be in this window");
    // Refused (a no-op) for a hidden widget (it would block everything), and for one that is
    // being destroyed or awaits removal, as Popup::open refuses.
    if (!effectivelyVisible(&w) || refusesPopup(w) || ctx_->removalPending(w)) return;
    Context::DispatchGuard guard(*ctx_);  // closed and blurred handlers: removals wait
    std::erase(modals_, &w);
    modals_.push_back(&w);
    hideHoverTooltip();
    closePopupsFor(w, false);
    // A closed handler may have popped, moved or pushed another modal: the region now is
    // whatever modal() is.
    Widget* m = modal();
    if (!m) return;
    // A programmatic tooltip whose anchor is now blocked goes (no user code).
    if (tooltipProgAnchor_ && !inModalRegion(*tooltipProgAnchor_, true)) dropProgrammaticTooltip();
    if (const Widget* h = hover_ ? hover_ : tooltipTarget_; h && !inModalRegion(*h, true)) setHover(nullptr, {});
    hoverDirty_ = true;
    std::vector<std::pair<Widget*, PointerKey>> dropped;
    for (auto& c : captures_) {
        if (!c.widget || inModalRegion(*c.widget, true)) continue;
        Widget* lost = std::exchange(c.widget, nullptr);  // ignored until the pointer's next Down
        refreshPressed(*lost);
        dropped.emplace_back(lost, c.pointer);
        if (c.pointer.type != PointerType::Touch) rehoverOnRelease_ = c.pointer;  // its release re-hovers
    }
    for (auto& [lost, key] : dropped) {
        lost->captureDropped(key.type, key.id);
        detail::GestureArena::forgetPresses(*lost, key.type, key.id);
    }
    // Recognisers and touch holds left outside the modal region stop silently (no user code).
    if (gestureArena_) gestureArena_->dropOutsideModal();
    disarmTouchHoldsOutsideModal();
    dropTouchScrollsOutsideModal();
    if (std::any_of(dropped.begin(), dropped.end(),
                    [](const auto& d) { return d.second.type != PointerType::Touch; }))
        applyCursor();  // the dropped capturer's cursor gives way to the hover's
    for (std::size_t i = playerFocus_.size(); i-- > 0;)
        if (!inModalRegion(*playerFocus_[i].second)) dropPlayerFocusAt(i);
    if (focused_ && !inModalRegion(*focused_)) setFocus(nullptr);
    ctx_->requestRedraw();
}

void Window::popModal(Widget& w) {
    if (!onModalStack(w)) return;
    std::erase(modals_, &w);
    hoverDirty_ = true;
    ctx_->requestRedraw();
}

bool Window::navigateTab(bool backwards) {
    // Tab passes over widgets that skip it (Widget::skipsTab), except the focused one, so Tab
    // moves on from where focus is. Spatial navigation still uses the whole focusOrder().
    const NavMove nav(*this);
    NavScratch scratch(navScratch_);
    std::vector<Widget*>& list = scratch.list;
    focusOrderInto(list);
    std::erase_if(list, [this](const Widget* w) { return w != focused_ && w->skipsTab(); });
    if (list.empty()) return false;
    auto it = std::find(list.begin(), list.end(), focused_);
    std::size_t n = list.size(), i;
    if (it == list.end()) i = backwards ? n - 1 : 0;
    else {
        auto cur = static_cast<std::size_t>(it - list.begin());
        i = backwards ? (cur + n - 1) % n : (cur + 1) % n;
    }
    focusAndReveal(list[i]);
    return true;
}

// Focus handlers may move focus elsewhere: only a widget that kept it is revealed.
void Window::focusAndReveal(Widget* w) {
    setFocus(w);
    if (w && focused_ == w) detail::scrollIntoViewInstant(*w);
}

// direction is a unit axis vector. Candidates must lie in the 90 degree cone around it.
// The order (Decisions "Navigation"): the focused widget's neighbour; then, from its innermost
// focus group outwards, the group's search, its neighbour and its wrap rule for the axis.
bool Window::navigateSpatial(Vec2 dir) {
    Context::DispatchGuard guard(*ctx_);  // focus handlers: removals wait, the list stays valid
    const NavMove nav(*this);
    NavScratch scratch(navScratch_);
    std::vector<Widget*>& list = scratch.list;
    focusOrderInto(list);
    if (list.empty()) return false;
    if (!focused_) {
        focusAndReveal(list.front());
        return true;
    }
    // Where each widget is drawn (render transforms included), so focus moves the way the
    // player sees; a widget whose transform chain draws nothing is not a candidate.
    std::erase_if(list, [](const Widget* c) { return !c->drawn(); });
    Widget& from = *focused_;
    const NavDirection d = detail::navDirectionOf(dir);
    if (followNeighbor(from, d)) return true;
    const bool horizontal = dir.x != 0;
    for (Widget* g = detail::innermostFocusGroup(from.parent());; g = detail::innermostFocusGroup(g->parent())) {
        if (Widget* best = detail::coneWinner(list, from, g, dir)) {
            focusNavWinner(*best, g);
            return true;
        }
        if (!g) return false;  // the window: nothing used the move
        if (followNeighbor(*g, d)) return true;
        const FocusGroup& rules = *g->focusGroup();
        const FocusWrap wrap = horizontal ? rules.horizontal : rules.vertical;
        if (wrap == FocusWrap::Stop) return true;
        if (wrap == FocusWrap::Wrap) {
            if (Widget* w = detail::wrapWinner(list, from, *g, dir)) focusNavWinner(*w, g);
            return true;
        }
        // Escape: the next group out searches next.
    }
}

void Window::setFocusVisible(bool v) {
    if (focusVisible_ == v) return;
    focusVisible_ = v;
    ctx_->requestRedraw();
    // setTooltipOnFocus: the ring turning on counts as a focus move for the widget focused now.
    if (!v) hideFocusTooltip();
    else if (focused_ && focusTipSource_ != focused_) focusMovedForTooltip();
}

namespace {
// Keys and buttons that navigate or activate: pressing one makes focus visible.
bool isNavigationInput(const Event& e) {
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (!k->down) return false;
        switch (k->key) {
        case Key::Tab: case Key::Left: case Key::Right: case Key::Up: case Key::Down:
        case Key::Enter: case Key::Space: return true;
        default: return false;
        }
    }
    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        if (!g->down) return false;
        switch (g->button) {
        case GamepadButton::DPadLeft: case GamepadButton::DPadRight: case GamepadButton::DPadUp:
        case GamepadButton::DPadDown: case GamepadButton::A: return true;
        default: return false;
        }
    }
    return false;
}

// Space, Enter, Tab, Shift+Tab, the arrows and Escape with no other modifier: built-in
// handling sees them before bindings do. (Escape's built-in use, closing a popup, runs earlier.)
bool isPlainBuiltInKey(const KeyEvent& k) {
    const Modifiers& m = k.mods;
    if (m.ctrl || m.alt || m.super) return false;
    switch (k.key) {
    case Key::Tab: return true;
    case Key::Space: case Key::Enter: case Key::Left: case Key::Right: case Key::Up:
    case Key::Down: case Key::Escape: return !m.shift;
    default: return false;
    }
}

// Escape or Back (key-down, not a repeat) and gamepad B (down) close the topmost popup.
bool isPopupDismissInput(const Event& e) {
    if (auto* k = std::get_if<KeyEvent>(&e))
        return k->down && !k->repeat && (k->key == Key::Escape || k->key == Key::Back);
    if (auto* g = std::get_if<GamepadEvent>(&e)) return g->down && !g->repeat && g->button == GamepadButton::B;
    return false;
}
}  // namespace

const KeyEvent* detail::routedKey() { return gRoutedKey; }

bool Window::routeGamepadAxis(const GamepadAxisEvent& a) {
    const Event e{a};
    // A player's pad: its focused widget (else its scope), bubbling up to the scope.
    int player = -1;
    if (Widget* scope = padScope(a.gamepadId, player)) {
        // As routePlayerButton: a focus navigation could no longer give is dropped first.
        Widget* start = playerFocus(player);
        if (start && (start == scope || !detail::within(start, *scope) || !navEligible(*start))) {
            putPlayerFocus(player, nullptr);
            start = nullptr;
        }
        if (!start) start = scope;
        const RoutingPlayer routing(routingPlayer_, player);
        return !ctx_->removalPending(*start) && dispatchUpTo(start, e, scope);
    }
    if (focused_) return dispatch(focused_, e);
    // With nothing focused, a modal still hears it.
    if (Widget* m = modal(); m && !ctx_->removalPending(*m)) return dispatch(m, e);
    return false;
}

void Window::routeKeyboard(const Event& e) {
    struct RoutedKey {
        const KeyEvent* prev;
        explicit RoutedKey(const KeyEvent* k) : prev(std::exchange(gRoutedKey, k)) {}
        ~RoutedKey() { gRoutedKey = prev; }
        RoutedKey(const RoutedKey&) = delete;
        RoutedKey& operator=(const RoutedKey&) = delete;
    } routed{std::get_if<KeyEvent>(&e)};
    // A drag in any window: Escape, Back and gamepad B cancel it, a modifier change asks its
    // target again.
    if ((std::holds_alternative<KeyEvent>(e) || std::holds_alternative<GamepadEvent>(e)) && ctx_->dragActive() &&
        ctx_->dragKey(e))
        return;
    // Escape during a pointer gesture: each widget holding a pointer of this window may cancel
    // its gesture (Widget::cancelPointerGesture), focused or not, before focus routing.
    if (auto* k = std::get_if<KeyEvent>(&e); k && k->down && !k->repeat && k->key == Key::Escape) {
        std::vector<Widget*> holders;
        for (const PointerCapture& c : captures_)
            if (c.widget) holders.push_back(c.widget);
        for (Widget* h : holders) {
            const bool holds = std::any_of(captures_.begin(), captures_.end(),
                                           [h](const PointerCapture& c) { return c.widget == h; });
            if (holds && h->window_ == this && !ctx_->removalPending(*h) && h->cancelPointerGesture()) return;
        }
    }
    if (auto* k = std::get_if<KeyEvent>(&e); k && k->down) hideHoverTooltip();
    // In a text-input widget, Space, Enter and the arrows edit or move the caret: they show the
    // focus ring only when they navigate (nothing consumed them).
    const bool navigation = isNavigationInput(e);
    const bool typing = focused_ && focused_->acceptsTextInput() && std::holds_alternative<KeyEvent>(e);
    if (navigation && !typing) setFocusVisible(true);
    if (isPopupDismissInput(e)) {
        if (Popup* top = topDismissiblePopup()) {
            Context::DispatchGuard guard(*ctx_);  // dismissEditor and dismissByKey may run user code
            // An item view's open editor inside it is dismissed first (its parent is the view).
            if (focused_ && detail::within(focused_, *top))
                if (auto* view = dynamic_cast<ItemView*>(focused_->parent()); view && view->dismissEditor(e)) return;
            // The back input is consumed: Back, then the popup's own Close (top stays alive
            // under the guard; a handler closing it first leaves dismissByKey nothing to do).
            ctx_->emitFeedback(UiFeedback::Back, top);
            top->dismissByKey();
            return;
        }
    }
    // A pad whose player has a scope here routes inside it (playerFocus).
    if (auto* pg = std::get_if<GamepadEvent>(&e)) {
        int player = -1;
        if (Widget* scope = padScope(pg->gamepadId, player)) {
            routePlayerButton(*pg, player, *scope);
            return;
        }
    }
    // Focus left an open menu without going anywhere (its focused item was removed, hidden or
    // disabled, maybe in this same batch): the topmost open Menu takes it back first, so the
    // key navigates inside it and bindings stay suppressed.
    if (!focused_ && (std::holds_alternative<KeyEvent>(e) || std::holds_alternative<GamepadEvent>(e))) {
        for (auto it = popups_.rbegin(); it != popups_.rend(); ++it) {
            if (!(*it)->isOpen()) continue;
            if (auto* m = dynamic_cast<Menu*>(*it)) m->focus();
            break;
        }
    }
    if (focused_ && dispatch(focused_, e)) return;
    // With nothing focused, a modal still hears the keys and buttons (a Dialog's Escape, B).
    if (!focused_ && (std::holds_alternative<KeyEvent>(e) || std::holds_alternative<GamepadEvent>(e)))
        if (Widget* m = modal(); m && !ctx_->removalPending(*m) && dispatch(m, e)) return;
    // A focused WorldScreen with nothing focused in it: its content root still hears them (back).
    if (!focused_ && unfocusedKeyTarget_ && ctx_->inputRedirect() == this &&
        (std::holds_alternative<KeyEvent>(e) || std::holds_alternative<GamepadEvent>(e)) &&
        !ctx_->removalPending(*unfocusedKeyTarget_) && dispatch(unfocusedKeyTarget_, e))
        return;
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (!k->down) return;
        // The context-menu keys, declined by the focused widget, open its nearest context menu
        // before any binding sees them.
        if (focused_ && detail::isContextMenuKey(*k) && openContextMenu(*focused_, std::nullopt, true)) return;
        // Unmodified activation and navigation keys go to the built-in handling first; a
        // binding gets them only when it does not use them (CommandRegistry).
        if (isPlainBuiltInKey(*k)) {
            if (navigation && typing) setFocusVisible(true);
            if (builtInKey(*k)) return;
            routeShortcut(*k);
            return;
        }
        if (routeShortcut(*k)) return;
        if (navigation && typing) setFocusVisible(true);
        builtInKey(*k);
        return;
    }
    // Gamepad: built-in navigation and activation, button-down only.
    auto* g = std::get_if<GamepadEvent>(&e);
    if (!g || !g->down) return;  // text input has no built-in behavior
    std::optional<Vec2> dir;
    bool activate = false;
    switch (g->button) {
    case GamepadButton::DPadLeft: dir = Vec2{-1, 0}; break;
    case GamepadButton::DPadRight: dir = Vec2{1, 0}; break;
    case GamepadButton::DPadUp: dir = Vec2{0, -1}; break;
    case GamepadButton::DPadDown: dir = Vec2{0, 1}; break;
    case GamepadButton::A: activate = true; break;
    default: break;
    }
    if (dir || activate) {
        // Built-in navigation and activation first; a binding gets the button when they did
        // nothing.
        bool used = false;
        if (dir) used = navigateSpatial(*dir);
        else if (!g->repeat && focused_ && focused_->enabled() && !ctx_->removalPending(*focused_)) {
            focused_->runActivate();
            used = true;
        }
        if (!used) routeButton(*g);
        return;
    }
    // Every other button: bindings first, then the built-ins (none today).
    routeButton(*g);
}

bool Window::builtInKey(const KeyEvent& k) {
    switch (k.key) {
    case Key::Tab: return navigateTab(k.mods.shift);
    case Key::Left: return navigateSpatial({-1, 0});
    case Key::Right: return navigateSpatial({1, 0});
    case Key::Up: return navigateSpatial({0, -1});
    case Key::Down: return navigateSpatial({0, 1});
    case Key::Enter:
    case Key::Space:
        // A focused widget that can be activated uses the key; a held key's repeats are used
        // without activating again.
        if (!focused_ || !focused_->enabled() || ctx_->removalPending(*focused_)) return false;
        if (!k.repeat) focused_->runActivate();
        return true;
    case Key::F2: {
        // Here, after the bindings, so an app's Command on F2 wins over the edit.
        const Modifiers& m = k.mods;
        if (k.repeat || m.ctrl || m.alt || m.shift || m.super || !focused_ || !focused_->enabled() ||
            ctx_->removalPending(*focused_))
            return false;
        auto* view = dynamic_cast<ItemView*>(focused_);
        return view && view->editCurrent();
    }
    case Key::Back:
        if (k.repeat) return false;
        backRequested.emit();
        return true;
    default: return false;
    }
}

bool Window::bindingChain(std::vector<const Widget*>& chain) const {
    // No binding fires while focus is inside an open Menu (the menu owns the keyboard).
    for (const Widget* w = focused_; w; w = w->parent())
        if (auto* m = dynamic_cast<const Menu*>(w); m && m->isOpen()) return false;
    // The focused widget and the widgets it is inside, innermost first: parents, continuing
    // through a popup's anchor (as theme() does).
    // A focused widget awaiting a deferred removal (or inside one) feeds no widget scope, as
    // it gets no activation.
    // While a modal is set, the chain stops at the first widget outside the modal region.
    const Widget* start = focused_ && !ctx_->removalPending(*focused_) ? focused_ : nullptr;
    const bool modal = !modals_.empty();
    // With nothing focused, the chain starts at the topmost modal, so its scoped bindings fire.
    if (!focused_ && modal && !ctx_->removalPending(*modals_.back())) start = modals_.back();
    appendBindingChain(start, chain);
    return true;
}

void Window::appendBindingChain(const Widget* start, std::vector<const Widget*>& chain) const {
    const bool modal = !modals_.empty();
    if (!start) return;
    for (detail::SourceWalk w(*start, detail::SourceWalk::By::Theme); w.at(); w.next()) {
        if (modal && !inModalRegion(*w.at())) break;
        chain.push_back(w.at());
    }
}

bool Window::routeShortcut(const KeyEvent& k) {
    ChainScratch scratch(bindingScratch_);
    std::vector<const Widget*>& chain = scratch.list;
    if (!bindingChain(chain)) return false;
    const bool textInput = focused_ && focused_->acceptsTextInput();
    // While a modal is set, window and application bindings are skipped.
    return ctx_->commands().route(*this, chain, textInput, k, ctx_->appleModifiers(), !modals_.empty());
}

bool Window::routeButton(const GamepadEvent& g) {
    ChainScratch scratch(bindingScratch_);
    std::vector<const Widget*>& chain = scratch.list;
    if (!bindingChain(chain)) return false;
    return ctx_->commands().routeButton(*this, chain, g, !modals_.empty());
}

// Per-player focus (Window::playerFocus).

void Window::rebuildScopeCache() const {
    scopesDirty_ = false;
    scopeCache_.clear();
    // The first widget in tree order scoping each player and able to. A widget that cannot be a
    // scope hides its subtree.
    auto walk = [this](auto& self, Widget& w) -> void {
        if (!w.visible_ || !w.enabled_ || w.inputExcluded_ || w.dying_ || w.pendingRemoval_ ||
            (w.visual_ && w.visual_->exitRemoves))
            return;
        if (w.focusNav_ && w.focusNav_->playerScope) {
            const int p = *w.focusNav_->playerScope;
            if (std::none_of(scopeCache_.begin(), scopeCache_.end(), [p](const auto& e) { return e.first == p; }))
                scopeCache_.emplace_back(p, &w);
        }
        for (auto& c : w.children_) self(self, *c);
    };
    walk(walk, *rootPtr_);
    walk(walk, *overlayPtr_);
}

void Window::scopesMayGain(const Widget& sub) {
    scopesDirty_ = true;
    if (playerFocus_.empty() || !detail::anyPlayerScopes()) return;
    auto holds = [](auto& self, const Widget& w) -> bool {
        if (w.focusNav_ && w.focusNav_->playerScope) return true;
        for (const auto& c : w.children_)
            if (self(self, *c)) return true;
        return false;
    };
    // A scope that becomes a player's first takes the player's focus away from the old one.
    if (holds(holds, sub)) prunePlayerFocus();
}

Widget* Window::playerScopeOf(int player) const {
    if (player < 0 || kind_ == WindowKind::Preview || !detail::anyPlayerScopes()) return nullptr;
    for (int pass = 0; pass < 2; ++pass) {
        if (scopesDirty_) rebuildScopeCache();
        Widget* s = nullptr;
        for (const auto& [p, w] : scopeCache_)
            if (p == player) s = w;
        if (!s) return nullptr;
        // An ancestor's removal was requested since (no hook for that): look again.
        if (ctx_->removalPending(*s)) {
            scopesDirty_ = true;
            continue;
        }
        return inModalRegion(*s) ? s : nullptr;
    }
    return nullptr;
}

Widget* Window::padScope(int gamepadId, int& player) const {
    player = -1;
    if (gamepadId == kVirtualGamepadId) return nullptr;
    for (const GamepadInfo& g : ctx_->gamepads())
        if (g.id == gamepadId) player = g.player;
    if (player < 0 || topDismissiblePopup()) return nullptr;
    return playerScopeOf(player);
}

Widget* Window::playerFocus(int player) const {
    for (const auto& [p, w] : playerFocus_)
        if (p == player) return w;
    return nullptr;
}

bool Window::playerHolds(const Widget* w) const {
    return std::any_of(playerFocus_.begin(), playerFocus_.end(), [w](const auto& e) { return e.second == w; });
}

void Window::putPlayerFocus(int player, Widget* w) {
    auto it = std::find_if(playerFocus_.begin(), playerFocus_.end(), [player](const auto& e) { return e.first == player; });
    if (it == playerFocus_.end()) {
        if (!w) return;
        playerFocus_.emplace_back(player, w);
    } else {
        if (it->second == w) return;
        if (!w) {
            dropPlayerFocusAt(static_cast<std::size_t>(it - playerFocus_.begin()));
            return;
        }
        Widget* const old = std::exchange(it->second, w);
        if (old != focused_ && !playerHolds(old)) old->setStateFlag(WidgetState::Focused, false);
    }
    w->setStateFlag(WidgetState::Focused, true);
    ctx_->requestRedraw();
}

void Window::dropPlayerFocusAt(std::size_t i) {
    Widget* const w = playerFocus_[i].second;
    playerFocus_.erase(playerFocus_.begin() + static_cast<std::ptrdiff_t>(i));
    if (w != focused_ && !playerHolds(w)) w->setStateFlag(WidgetState::Focused, false);
    ctx_->requestRedraw();
}

void Window::dropPlayerFocusIn(const Widget& w) {
    for (std::size_t i = playerFocus_.size(); i-- > 0;)
        if (detail::within(playerFocus_[i].second, w)) dropPlayerFocusAt(i);
}

void Window::dropPlayerFocusOf(const Widget& w) {
    for (std::size_t i = playerFocus_.size(); i-- > 0;)
        if (playerFocus_[i].second == &w) dropPlayerFocusAt(i);
}

void Window::prunePlayerFocus() {
    for (std::size_t i = playerFocus_.size(); i-- > 0;) {
        const auto [player, w] = playerFocus_[i];
        const Widget* scope = playerScopeOf(player);
        if (!scope || w == scope || !detail::within(w, *scope)) dropPlayerFocusAt(i);
    }
}

void Window::setPlayerFocus(int player, Widget* w) {
    if (!w) {
        putPlayerFocus(player, nullptr);
        return;
    }
    Widget* scope = playerScopeOf(player);
    if (!scope || w == scope || !detail::within(w, *scope) || !navEligible(*w)) return;
    putPlayerFocus(player, w);
}

bool Window::dispatchUpTo(Widget* target, const Event& e, const Widget* last) {
    Window* const win = target ? target->window_ : nullptr;
    const bool transformed = target && detail::chainTransformed(*target);
    for (Widget* w = target; w; w = w->parent_) {
        // As dispatchConsumer: a handler may move the chain away or disable the rest of it.
        if (w->window_ != win || !w->enabled()) return false;
        if (transformed ? detail::handleInFrame(*w, e) : w->handleEvent(e)) return true;
        if (w == last) return false;
    }
    return false;
}

bool Window::focusFirstForPlayer(int player, Widget& scope) {
    NavScratch scratch(navScratch_);
    std::vector<Widget*>& list = scratch.list;
    focusOrderInto(list);
    for (Widget* x : list) {
        if (x == &scope || !detail::within(x, scope) || x->skipsTab() || !x->drawn()) continue;
        putPlayerFocus(player, x);
        detail::scrollIntoViewInstant(*x);
        return true;
    }
    return false;
}

bool Window::navigatePlayer(int player, Widget& scope, Widget& from, Vec2 dir) {
    NavScratch scratch(navScratch_);
    std::vector<Widget*>& list = scratch.list;
    focusOrderInto(list);
    std::erase_if(list, [&](const Widget* c) { return c == &scope || !detail::within(c, scope) || !c->drawn(); });
    if (list.empty()) return false;
    auto land = [&](Widget& to) {
        putPlayerFocus(player, &to);
        detail::scrollIntoViewInstant(to);
        return true;
    };
    // A neighbour link (or block), as followNeighbor: the target, or its first candidate.
    auto neighbour = [&](const Widget& w, NavDirection d) -> int {  // 1 used, 0 none
        if (!w.focusNav_) return 0;
        const detail::FocusNav::Link& link = w.focusNav_->links[static_cast<std::size_t>(d)];
        if (link.blocked) return 1;
        Widget* t = link.target;
        if (!t || t == &from || t->window_ != this) return 0;
        for (Widget* c : list)
            if (detail::within(c, *t)) return land(*c) ? 1 : 0;
        return 0;
    };
    const NavDirection d = detail::navDirectionOf(dir);
    if (neighbour(from, d)) return true;
    const bool horizontal = dir.x != 0;
    // The focus groups from the innermost out, the scope bounding the search (groups above it
    // count as the window).
    auto groupAt = [&](Widget* w) {
        Widget* g = detail::innermostFocusGroup(w);
        return g && detail::within(g, scope) ? g : nullptr;
    };
    for (Widget* g = groupAt(from.parent());; g = groupAt(g->parent())) {
        if (Widget* best = detail::coneWinner(list, from, g, dir)) return land(*best);
        if (!g) return false;
        if (neighbour(*g, d)) return true;
        const FocusGroup& rules = *g->focusGroup();
        const FocusWrap wrap = horizontal ? rules.horizontal : rules.vertical;
        if (wrap == FocusWrap::Stop) return true;
        if (wrap == FocusWrap::Wrap) {
            if (Widget* w = detail::wrapWinner(list, from, *g, dir)) land(*w);
            return true;
        }
        if (g == &scope) return false;  // nothing beyond the scope
    }
}

void Window::routePlayerButton(const GamepadEvent& g, int player, Widget& scope) {
    // The player's focus, when navigation could still focus it there.
    Widget* pf = playerFocus(player);
    if (pf && (pf == &scope || !detail::within(pf, scope) || !navEligible(*pf))) {
        putPlayerFocus(player, nullptr);
        pf = nullptr;
    }
    Widget* const start = pf ? pf : &scope;
    const Event e{g};
    bool consumed = false;
    {
        const RoutingPlayer routing(routingPlayer_, player);  // hasInputFocus: this player's focus
        consumed = dispatchUpTo(start, e, &scope);
    }
    if (consumed) return;
    if (!g.down) return;
    std::optional<Vec2> dir;
    bool activate = false;
    switch (g.button) {
    case GamepadButton::DPadLeft: dir = Vec2{-1, 0}; break;
    case GamepadButton::DPadRight: dir = Vec2{1, 0}; break;
    case GamepadButton::DPadUp: dir = Vec2{0, -1}; break;
    case GamepadButton::DPadDown: dir = Vec2{0, 1}; break;
    case GamepadButton::A: activate = true; break;
    default: break;
    }
    bool used = false;
    // A handler above may have removed or moved things: look again.
    pf = playerFocus(player);
    if (dir || activate) {
        if (!pf || dir) {
            used = !pf ? !g.repeat && focusFirstForPlayer(player, scope) : navigatePlayer(player, scope, *pf, *dir);
            // The player's focus moved by the pad (no user code ran since: putPlayerFocus runs none).
            if (Widget* now = playerFocus(player); used && now && now != pf)
                ctx_->emitFeedback(UiFeedback::FocusMove, now);
        } else if (!g.repeat && pf->enabled() && !ctx_->removalPending(*pf)) {
            pf->runActivate();
            used = true;
        }
    }
    if (used) return;
    // The bindings, from the player's focus chain (none while it is inside an open Menu).
    pf = playerFocus(player);
    const Widget* from = pf ? pf : &scope;
    if (scope.window_ != this) return;
    for (const Widget* w = from; w; w = w->parent())
        if (auto* m = dynamic_cast<const Menu*>(w); m && m->isOpen()) return;
    ChainScratch scratch(bindingScratch_);
    std::vector<const Widget*>& chain = scratch.list;
    appendBindingChain(ctx_->removalPending(*from) ? nullptr : from, chain);
    ctx_->commands().routeButton(*this, chain, g, !modals_.empty());
}

}  // namespace wb
