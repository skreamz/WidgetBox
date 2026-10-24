// Focus: the per-window focused widget, keyboard/gamepad routing, Tab order and spatial navigation.
#include <algorithm>
#include <cmath>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>

#include "menu_detail.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"

namespace wb {

namespace {

const KeyEvent* gRoutedKey = nullptr;  // see detail::routedKey (single-threaded UI)

bool effectivelyVisible(const Widget* w) {
    for (; w; w = w->parent())
        if (!w->visible()) return false;
    return true;
}

}  // namespace

void Widget::focus() {
    if (!window_ || !focusable() || !enabled() || !effectivelyVisible(this)) return;
    // Not in a subtree that is being destroyed or waits for a deferred removal.
    for (const Widget* w = this; w; w = w->parent_)
        if (w->dying_) return;
    if (context()->removalPending(*this)) return;
    window_->setFocus(this);
}

void Window::setFocus(Widget* w) {
    if (focused_ == w) return;
    // Handlers run under a dispatch scope, so a widget they remove outlives this call.
    Context::DispatchGuard guard(*ctx_);
    Widget* old = std::exchange(focused_, w);
    // blurred is only owed to a widget whose focused signal was emitted.
    const bool owed = std::exchange(focusAnnounced_, false);
    if (old) old->setStateFlag(Focused, false);
    if (w) w->setStateFlag(Focused, true);
    // The internal hooks: no user code, so both run before either signal.
    if (old) old->focusChanged(false);
    if (w) w->focusChanged(true);
    ctx_->requestRedraw();
    // Losing focus to a removal runs inside Widget::teardown, which is noexcept: that is the
    // destruction path too, so a throwing platform is swallowed there.
    bool oldDying = false;
    for (const Widget* x = old; x && !oldDying; x = x->parent_) oldDying = x->dying_;
    try {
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
}

void Window::clearFocus() { setFocus(nullptr); }

void Window::syncTextInput(bool silent) {
    const bool want = focused_ && focused_->acceptsTextInput();
    if (want == textInputActive_) return;
    textInputActive_ = want;
    sentArea_.reset();  // a new start sends the area again
    if (!ctx_->platform_) return;
    if (!silent) {
        ctx_->platform_->setTextInput(id_, want);
        return;
    }
    try {
        ctx_->platform_->setTextInput(id_, want);
    } catch (...) {
        // The destruction path runs no user code and must not throw.
    }
}

void Window::reassertTextInput() {
    if (textInputActive_ && ctx_->platform_) ctx_->platform_->setTextInput(id_, true);
}

void Window::sendTextInputArea() {
    if (!textInputActive_ || !focused_ || !ctx_->platform_) return;
    // Ruling [T12]: only the focused widget is asked (a field answers even when unfocused).
    const std::optional<TextInputArea> a = focused_->textInputArea();
    if (!a) return;
    const float s = ctx_->userScale();
    const TextInputArea scaled{{a->rect.x * s, a->rect.y * s, a->rect.w * s, a->rect.h * s}, a->cursorX * s};
    if (sentArea_) {
        constexpr float kSlop = 0.5f;  // platform logical units
        const TextInputArea& o = *sentArea_;
        const bool moved = std::abs(scaled.rect.x - o.rect.x) > kSlop || std::abs(scaled.rect.y - o.rect.y) > kSlop ||
                           std::abs(scaled.rect.w - o.rect.w) > kSlop || std::abs(scaled.rect.h - o.rect.h) > kSlop ||
                           std::abs(scaled.cursorX - o.cursorX) > kSlop;
        if (!moved) return;
    }
    ctx_->platform_->setTextInputArea(id_, scaled.rect, scaled.cursorX);
    sentArea_ = scaled;
}

void Window::collectFocusable(Widget& w, std::vector<Widget*>& out) const {
    // A hidden, disabled or doomed widget hides its whole subtree, so reaching w means no
    // ancestor is any of those: w's own flags decide (O(1) per node).
    if (!w.visible_ || !w.enabled_ || w.dying_ || w.pendingRemoval_) return;
    if (w.focusable()) out.push_back(&w);
    for (auto& c : w.children_) collectFocusable(*c, out);
}

std::vector<Widget*> Window::focusOrder() const {
    std::vector<Widget*> list;
    collectFocusable(*rootPtr_, list);
    collectFocusable(*overlayPtr_, list);
    return list;
}

bool Window::navigateTab(bool backwards) {
    // Tab passes over widgets that skip it (Widget::skipsTab), except the focused one, so Tab
    // moves on from where focus is. Spatial navigation still uses the whole focusOrder().
    std::vector<Widget*> list = focusOrder();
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
    if (w && focused_ == w) w->scrollIntoView();
}

// direction is a unit axis vector. Candidates must lie in the 90 degree cone around it.
bool Window::navigateSpatial(Vec2 dir) {
    std::vector<Widget*> list = focusOrder();
    if (list.empty()) return false;
    if (!focused_) {
        focusAndReveal(list.front());
        return true;
    }
    const Vec2 from = focused_->bounds().center();
    Widget* best = nullptr;
    float bestScore = 0;
    for (Widget* c : list) {
        if (c == focused_) continue;
        Vec2 to = c->bounds().center();
        float dx = to.x - from.x, dy = to.y - from.y;
        float primary = dx * dir.x + dy * dir.y;
        float perp = std::abs(dx * dir.y - dy * dir.x);
        if (!(primary > 0) || perp > primary) continue;
        float score = primary + 2 * perp;
        if (!best || score < bestScore) { best = c; bestScore = score; }
    }
    if (!best) return false;
    focusAndReveal(best);
    return true;
}

void Window::setFocusVisible(bool v) {
    if (focusVisible_ == v) return;
    focusVisible_ = v;
    ctx_->requestRedraw();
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

// The Menu key (with no Ctrl, Alt or Super) or Shift+F10.
bool isContextMenuKey(const KeyEvent& k) {
    const Modifiers& m = k.mods;
    if (m.ctrl || m.alt || m.super) return false;
    return k.key == Key::Menu || (k.key == Key::F10 && m.shift);
}

// Escape or Back (key-down, not a repeat) and gamepad B (down) close the topmost popup.
bool isPopupDismissInput(const Event& e) {
    if (auto* k = std::get_if<KeyEvent>(&e))
        return k->down && !k->repeat && (k->key == Key::Escape || k->key == Key::Back);
    if (auto* g = std::get_if<GamepadEvent>(&e)) return g->down && g->button == GamepadButton::B;
    return false;
}
}  // namespace

const KeyEvent* detail::routedKey() { return gRoutedKey; }

void Window::routeKeyboard(const Event& e) {
    struct RoutedKey {
        const KeyEvent* prev;
        explicit RoutedKey(const KeyEvent* k) : prev(std::exchange(gRoutedKey, k)) {}
        ~RoutedKey() { gRoutedKey = prev; }
        RoutedKey(const RoutedKey&) = delete;
        RoutedKey& operator=(const RoutedKey&) = delete;
    } routed{std::get_if<KeyEvent>(&e)};
    if (auto* k = std::get_if<KeyEvent>(&e); k && k->down) hideTooltip();
    // In a text-input widget, Space, Enter and the arrows edit or move the caret: they show the
    // focus ring only when they navigate (nothing consumed them).
    const bool navigation = isNavigationInput(e);
    const bool typing = focused_ && focused_->acceptsTextInput() && std::holds_alternative<KeyEvent>(e);
    if (navigation && !typing) setFocusVisible(true);
    if (isPopupDismissInput(e)) {
        if (Popup* top = topDismissiblePopup()) {
            top->close();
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
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (!k->down) return;
        // The context-menu keys, declined by the focused widget, open its nearest context menu
        // before any binding sees them.
        if (focused_ && isContextMenuKey(*k) && openContextMenu(*focused_, std::nullopt)) return;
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
    if (dir) navigateSpatial(*dir);
    else if (activate && focused_ && focused_->enabled() && !ctx_->removalPending(*focused_))
        focused_->activate();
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
        if (!k.repeat) focused_->activate();
        return true;
    case Key::Back:
        if (k.repeat) return false;
        backRequested.emit();
        return true;
    default: return false;
    }
}

bool Window::routeShortcut(const KeyEvent& k) {
    // No binding fires while focus is inside an open Menu (the menu owns the keyboard).
    for (const Widget* w = focused_; w; w = w->parent())
        if (auto* m = dynamic_cast<const Menu*>(w); m && m->isOpen()) return false;
    // The focused widget and the widgets it is inside, innermost first: parents, continuing
    // through a popup's anchor (as theme() does).
    // A focused widget awaiting a deferred removal (or inside one) feeds no widget scope, as
    // it gets no activation.
    std::vector<const Widget*> chain;
    const Widget* start = focused_ && !ctx_->removalPending(*focused_) ? focused_ : nullptr;
    for (const Widget* w = start; w;) {
        chain.push_back(w);
        const Widget* source = w->themeSource();
        w = source ? source : w->parent();
    }
    const bool textInput = focused_ && focused_->acceptsTextInput();
    return ctx_->commands().route(*this, chain, textInput, k, ctx_->appleModifiers());
}

}  // namespace wb
