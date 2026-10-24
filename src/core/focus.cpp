// Focus: the per-window focused widget, keyboard/gamepad routing, Tab order and spatial navigation.
#include <algorithm>
#include <cmath>
#include <optional>
#include <type_traits>
#include <variant>

#include "widgetbox/context.hpp"
#include "widgetbox/popup.hpp"

namespace wb {

namespace {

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

void Window::navigateTab(bool backwards) {
    std::vector<Widget*> list = focusOrder();
    if (list.empty()) return;
    auto it = std::find(list.begin(), list.end(), focused_);
    std::size_t n = list.size(), i;
    if (it == list.end()) i = backwards ? n - 1 : 0;
    else {
        auto cur = static_cast<std::size_t>(it - list.begin());
        i = backwards ? (cur + n - 1) % n : (cur + 1) % n;
    }
    focusAndReveal(list[i]);
}

// Focus handlers may move focus elsewhere: only a widget that kept it is revealed.
void Window::focusAndReveal(Widget* w) {
    setFocus(w);
    if (w && focused_ == w) w->scrollIntoView();
}

// direction is a unit axis vector. Candidates must lie in the 90 degree cone around it.
void Window::navigateSpatial(Vec2 dir) {
    std::vector<Widget*> list = focusOrder();
    if (list.empty()) return;
    if (!focused_) {
        focusAndReveal(list.front());
        return;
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
    if (best) focusAndReveal(best);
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

// Escape or Back (key-down, not a repeat) and gamepad B (down) close the topmost popup.
bool isPopupDismissInput(const Event& e) {
    if (auto* k = std::get_if<KeyEvent>(&e))
        return k->down && !k->repeat && (k->key == Key::Escape || k->key == Key::Back);
    if (auto* g = std::get_if<GamepadEvent>(&e)) return g->down && g->button == GamepadButton::B;
    return false;
}
}  // namespace

void Window::routeKeyboard(const Event& e) {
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
    if (focused_ && dispatch(focused_, e)) return;
    if (auto* k = std::get_if<KeyEvent>(&e); k && k->down && routeShortcut(*k)) return;
    if (navigation && typing) setFocusVisible(true);
    // Built-in navigation and activation: key-down and gamepad-down only.
    bool tab = false, backwards = false, activate = false, back = false;
    std::optional<Vec2> dir;
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (!k->down) return;
        switch (k->key) {
        case Key::Tab: tab = true; backwards = k->mods.shift; break;
        case Key::Left: dir = Vec2{-1, 0}; break;
        case Key::Right: dir = Vec2{1, 0}; break;
        case Key::Up: dir = Vec2{0, -1}; break;
        case Key::Down: dir = Vec2{0, 1}; break;
        case Key::Enter:
        case Key::Space: activate = !k->repeat; break;
        case Key::Back: back = !k->repeat; break;
        default: break;
        }
    } else if (auto* g = std::get_if<GamepadEvent>(&e)) {
        if (!g->down) return;
        switch (g->button) {
        case GamepadButton::DPadLeft: dir = Vec2{-1, 0}; break;
        case GamepadButton::DPadRight: dir = Vec2{1, 0}; break;
        case GamepadButton::DPadUp: dir = Vec2{0, -1}; break;
        case GamepadButton::DPadDown: dir = Vec2{0, 1}; break;
        case GamepadButton::A: activate = true; break;
        default: break;
        }
    } else {
        return;  // text input has no built-in behavior
    }
    if (back) backRequested.emit();
    else if (tab) navigateTab(backwards);
    else if (dir) navigateSpatial(*dir);
    else if (activate && focused_ && focused_->enabled() && !ctx_->removalPending(*focused_))
        focused_->activate();
}

bool Window::routeShortcut(const KeyEvent& k) {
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
