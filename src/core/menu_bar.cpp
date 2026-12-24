// MenuBar and MenuBarItem: the in-window menu bar, with hover switching, F10 and Alt mnemonics.
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "layout_detail.hpp"
#include "menu_detail.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {

// Visible itself and under no hidden ancestor.
bool shown(const Widget& w) {
    for (const Widget* x = &w; x; x = x->parent())
        if (!x->visible()) return false;
    return true;
}

}  // namespace

// MenuBarItem.

MenuBarItem::MenuBarItem(Passkey, std::string text, Menu& menu) : menu_(&menu) {
    detail::MenuMarkup m = detail::parseMenuMarkup(text);
    text_ = std::move(m.plain);
    mnemonicAt_ = m.mnemonicAt;
    mnemonicLen_ = m.mnemonicLen;
    mnemonic_ = m.mnemonic;
    menu.barTitle_ = this;
    menuGone_ = menu.destroyed.connect([this] {
        menu_ = nullptr;
        outConn_.disconnect();
        menuGone_.disconnect();
        setCheckedState(false);
    });
    outConn_ = menu.navigateOut.connect([this](NavDirection dir) {
        if (MenuBar* b = bar()) b->navigateOut(*this, dir == NavDirection::Left ? -1 : 1);
    });
}

// Runs inside Widget::teardown's dispatch scope (titles only exist in a window), so the removal
// is deferred.
MenuBarItem::~MenuBarItem() {
    if (Menu* m = menu_) {
        dropMenu();
        m->remove(Transition::Immediate);
    }
}

void MenuBarItem::dropMenu() {
    if (!menu_) return;
    if (menu_->barTitle_ == this) menu_->barTitle_ = nullptr;
    menuGone_.disconnect();
    outConn_.disconnect();
    menu_ = nullptr;
    setCheckedState(false);
}

void MenuBarItem::syncChecked() { setCheckedState(menu_ && menu_->isOpen()); }

MenuBar* MenuBarItem::bar() const { return dynamic_cast<MenuBar*>(parent()); }

// Only while the bar is giving a title focus (F10, arrows) or a title already has it: a click
// never moves focus to the bar, so the menu returns focus where it was.
bool MenuBarItem::focusable() const {
    const MenuBar* b = bar();
    return b && (b->focusing_ || hasFocus());
}

// The bar's mnemonics show while one of its titles has focus. Focus leaving the titles ends
// bar mode, which forgets the focus from before it (no user code runs here).
void MenuBarItem::focusChanged(bool gained) {
    MenuBar* b = bar();
    invalidatePaint();
    if (!b) return;
    b->invalidatePaint();
    if (gained) return;
    const Window* w = window();
    auto* now = w ? dynamic_cast<const MenuBarItem*>(w->focusedWidget()) : nullptr;
    if (!now || now->bar() != b) b->forgetSavedFocus();
}

Size MenuBarItem::measure(Size) {
    const Insets pad = style().padding;
    const Size t = detail::measureText(*this, text_, {});
    return {t.w + pad.left + pad.right, t.h + pad.top + pad.bottom};
}

bool MenuBarItem::handleEvent(const Event& e) {
    MenuBar* b = bar();
    if (!b) return false;
    if (auto* p = std::get_if<PointerEvent>(&e)) {
        if (p->action == PointerAction::Down && p->button == 0) {
            if (menu_ && menu_->isOpen()) menu_->close();
            else b->openMenu(*this, false);
            return true;
        }
        // While a menu of the bar is open, hovering another title switches to its menu.
        if (p->action == PointerAction::Move && p->type != PointerType::Touch) {
            MenuBarItem* open = b->openTitle();
            if (open && open != this) b->openMenu(*this, false);
        }
        return false;
    }
    if (!hasFocus()) return false;
    auto step = [&](int dir) {
        if (MenuBarItem* t = b->stepFrom(this, dir)) {
            const bool moved = !t->hasFocus();
            std::optional<Context::DispatchGuard> guard;  // t stays alive through the feedback
            Context* const ctx = context();
            if (ctx) guard.emplace(*ctx);
            b->focusTitle(*t);
            // A keyboard or gamepad move to another title (last: nothing is used after).
            if (ctx && moved && t->hasFocus()) ctx->emitFeedback(UiFeedback::FocusMove, t);
        }
        return true;
    };
    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        if (!g->down) return false;
        switch (g->button) {
        case GamepadButton::DPadLeft: return step(-1);
        case GamepadButton::DPadRight: return step(1);
        case GamepadButton::DPadDown:
        case GamepadButton::A: b->openMenu(*this, true); return true;
        default: return false;
        }
    }
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down) return false;
    if (k->mods.ctrl || k->mods.alt || k->mods.super) return false;
    switch (k->key) {
    case Key::Left: return step(-1);
    case Key::Right: return step(1);
    case Key::Down:
    case Key::Enter:
    case Key::Space:
        if (!k->repeat) b->openMenu(*this, true);
        return true;
    case Key::Escape: b->leaveKeyboard(); return true;
    default: {
        const char32_t c = detail::keyChar(k->key);
        return c && !k->mods.shift && b->mnemonicKey(c);
    }
    }
}

void MenuBarItem::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = text_;
    out.states.checked = false;  // the Checked look shows the open menu: that is `expanded`
    out.states.expandable = menu_ != nullptr;
    out.states.expanded = menu_ && menu_->isOpen();
    // The title is focusable only in bar mode, but a press opens it at any time.
    if (enabled() && menu_ && bar()) out.actions.add(AccessAction::Activate);
}

// Activate: a press on the title closes its open menu; otherwise Enter's path opens it from the
// keyboard (focus on its first item, as a screen reader needs).
bool MenuBarItem::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    if (action != AccessAction::Activate) return Widget::performAccessibilityAction(action, args);
    MenuBar* b = bar();
    if (!enabled() || !b || !menu_) return false;
    if (menu_->isOpen()) menu_->close();
    else b->openMenu(*this, true);
    return true;
}

void MenuBarItem::paintContent(Painter& p) {
    const Style& st = style();
    const Rect c = bounds().inset(st.padding);
    detail::paintText(p, *this, text_, c, st.foreground, {});
    const MenuBar* b = bar();
    if (!b || !b->mnemonicsShown() || mnemonicAt_ == std::string::npos) return;
    const std::string_view t = text_;
    const Size run = detail::measureText(*this, t, {});
    // The letter spacing after the text before the mnemonic (measured without it).
    const float before = detail::measureText(*this, t.substr(0, mnemonicAt_), {}).w +
                         (mnemonicAt_ > 0 && std::isfinite(st.letterSpacing) ? st.letterSpacing : 0.f);
    const float w = detail::measureText(*this, t.substr(mnemonicAt_, mnemonicLen_), {}).w;
    float ascent = run.h * 0.8f;
    if (Context* ctx = context())
        ascent = ctx->fonts().metricsFor(detail::fontKeyOf(*this), st.fontSize, p.scale()).ascent;
    const float top = c.y + (c.h - run.h) * 0.5f;
    if (before < c.w) p.fillRect({c.x + before, top + ascent + 1, w, 1}, st.foreground);
}

// MenuBar.

MenuBar::MenuBar() = default;
MenuBar::~MenuBar() = default;

Menu& MenuBar::addMenu(std::string text) {
    Window* win = window();
    if (!win) throw std::logic_error("wb::MenuBar: add the bar to a window before adding menus");
    Menu& m = win->overlay().add<Menu>();
    m.setPassThrough(this);
    add<MenuBarItem>(MenuBarItem::Passkey{}, std::move(text), m);
    rebind();
    return m;
}

bool MenuBar::mnemonicsShown() const {
    const Context* c = context();
    const Window* w = window();
    if (!c || !w || c->appleModifiers()) return false;
    auto* t = dynamic_cast<const MenuBarItem*>(w->focusedWidget());
    return t && t->bar() == this;
}

Size MenuBar::measure(Size available) {
    const Insets pad = style().padding;
    const Size inner{available.w - pad.left - pad.right, available.h - pad.top - pad.bottom};
    float w = 0, h = 0;
    for (const auto& c : children()) {
        if (!c->visible()) continue;
        const Size s = detail::preferredSize(*c, {std::numeric_limits<float>::infinity(), inner.h});
        w += s.w;
        h = std::max(h, s.h);
    }
    return {w + pad.left + pad.right, h + pad.top + pad.bottom};
}

void MenuBar::arrange(Rect r) {
    Widget::arrange(r);
    const Rect inner = r.inset(style().padding);
    float x = inner.x;
    for (const auto& c : children()) {
        if (!c->visible()) continue;
        const Size s = detail::preferredSize(*c, {std::numeric_limits<float>::infinity(), inner.h});
        c->arrangeCached({x, inner.y, s.w, std::max(0.f, inner.h)});
        x += s.w;
    }
}

// A press elsewhere on the bar (a title or another widget declined it) closes the open menu.
bool MenuBar::handleEvent(const Event& e) {
    if (auto* p = std::get_if<PointerEvent>(&e); p && p->action == PointerAction::Down && p->button == 0)
        if (MenuBarItem* t = openTitle()) t->menu_->close();
    return false;
}

std::vector<MenuBarItem*> MenuBar::titles() const {
    std::vector<MenuBarItem*> out;
    for (const auto& c : children())
        if (auto* t = dynamic_cast<MenuBarItem*>(c.get());
            t && t->menu_ && t->visible() && t->enabled() && !removalPendingFor(*t))
            out.push_back(t);
    return out;
}

MenuBarItem* MenuBar::openTitle() const {
    for (const auto& c : children())
        if (auto* t = dynamic_cast<MenuBarItem*>(c.get()); t && t->menu_ && t->menu_->isOpen()) return t;
    return nullptr;
}

MenuBarItem* MenuBar::stepFrom(const MenuBarItem* from, int step) const {
    const auto ts = titles();
    if (ts.empty()) return nullptr;
    const int n = static_cast<int>(ts.size());
    const auto it = std::find(ts.begin(), ts.end(), from);
    if (it == ts.end()) return step > 0 ? ts.front() : ts.back();
    const int i = static_cast<int>(it - ts.begin());
    return ts[static_cast<std::size_t>(((i + step) % n + n) % n)];
}

void MenuBar::openMenu(MenuBarItem& t, bool fromKeyboard, const PointerEvent* press) {
    Menu* m = t.menu_;
    Window* win = window();
    Context* ctx = context();
    if (!m || !win || !ctx || !shown(t) || !t.enabled() || removalPendingFor(t)) return;
    MenuBarItem* cur = openTitle();
    if (cur == &t) return;
    // Handlers run below (aboutToOpen, focus, closed): removals wait for this scope.
    Context::DispatchGuard guard(*ctx);
    // Where focus goes back on close: what the switched-from menu would have returned to, or
    // the focus from before F10 when a title has it; else the menu records it itself.
    std::optional<Widget*> ret;
    if (cur) {
        ret = cur->menu_->returnFocus_;
    } else if (auto* f = dynamic_cast<MenuBarItem*>(win->focusedWidget()); f && f->bar() == this) {
        ret = savedFocus_;
    }
    m->showBelow(t, fromKeyboard);
    if (!m->isOpen()) return;
    if (ret) m->setReturnFocus(*ret);
    // A held press moves to the new menu before the old one hides (which would drop it).
    if (press && cur && cur->menu_ && cur->menu_->isOpen()) m->takePressFrom(*cur->menu_, *press);
    // Focus is in the new menu now, so the old one closes without moving it.
    if (cur && cur != &t && cur->menu_ && cur->menu_->isOpen()) cur->menu_->close();
}

void MenuBar::navigateOut(MenuBarItem& from, int dir) {
    if (MenuBarItem* next = stepFrom(&from, dir); next && next != &from) openMenu(*next, true);
}

void MenuBar::focusTitle(MenuBarItem& t) {
    struct Focusing {
        bool& flag;
        explicit Focusing(bool& f) : flag(f) { flag = true; }
        ~Focusing() { flag = false; }
    } focusing{focusing_};
    t.focus();
    if (t.hasFocus()) detail::scrollIntoViewInstant(t);
}

MenuBarItem* MenuBar::focusedTitle() const {
    const Window* w = window();
    auto* t = w ? dynamic_cast<MenuBarItem*>(w->focusedWidget()) : nullptr;
    return t && t->bar() == this ? t : nullptr;
}

bool MenuBar::enterKeyboard() {
    if (!window() || removalPendingFor(*this)) return false;
    // A held F10 toggles nothing: its repeats pass on.
    if (const KeyEvent* k = detail::routedKey(); k && k->repeat) return false;
    if (focusedTitle()) {
        leaveKeyboard();  // F10 again leaves the bar
        return true;
    }
    const auto ts = titles();
    return !ts.empty() && enterAt(*ts.front());
}

bool MenuBar::enterAt(MenuBarItem& t) {
    Window* win = window();
    Context* ctx = context();
    if (!win || !ctx || !shown(t)) return false;
    if (focusedTitle()) {  // already in bar mode: keep the focus from before it
        focusTitle(t);
        return t.hasFocus();
    }
    Context::DispatchGuard guard(*ctx);
    Widget* prev = win->focusedWidget();
    focusTitle(t);
    if (!t.hasFocus()) return false;
    savedFocus_ = prev;
    savedGone_.disconnect();
    if (prev)
        savedGone_ = prev->destroyed.connect([this] { forgetSavedFocus(); });
    return true;
}

void MenuBar::forgetSavedFocus() {
    savedFocus_ = nullptr;
    savedGone_.disconnect();
}

void MenuBar::leaveKeyboard() {
    Widget* s = savedFocus_;
    Window* win = window();
    Context* ctx = context();
    if (!win || !ctx) return;
    Context::DispatchGuard guard(*ctx);  // s stays alive through the handlers below
    forgetSavedFocus();
    if (s) s->focus();
    // Nothing was focused before (or that widget can no longer take focus): nothing is now.
    if (focusedTitle()) win->clearFocus();
}

bool MenuBar::mnemonicKey(char32_t c) {
    const Context* ctx = context();
    if (!ctx || ctx->appleModifiers() || removalPendingFor(*this)) return false;
    std::vector<MenuBarItem*> matches;
    for (MenuBarItem* t : titles())
        if (t->mnemonic_ && detail::lowerAscii(t->mnemonic_) == c && shown(*t)) matches.push_back(t);
    if (matches.empty()) return false;
    if (matches.size() == 1) {
        openMenu(*matches.front(), true);
        return true;
    }
    // Several titles share it: they take focus in turn (as Menu's items do).
    const auto cur = std::find(matches.begin(), matches.end(), focusedTitle());
    const std::size_t next =
        cur == matches.end() ? 0 : static_cast<std::size_t>(cur - matches.begin() + 1) % matches.size();
    enterAt(*matches[next]);
    return true;
}

void MenuBar::rebind() {
    bindings_.clear();
    Window* win = window();
    Context* ctx = context();
    if (!win || !ctx) return;
    CommandRegistry& reg = ctx->commands();
    const ShortcutScope scope = ShortcutScope::of(*win);
    bindings_.push_back(reg.bindKey(Shortcut{.key = Key::F10}, scope, [this] { return enterKeyboard(); },
                                    KeyBinding::Fallback));
    std::vector<char32_t> bound;
    for (const auto& c : children()) {
        auto* t = dynamic_cast<MenuBarItem*>(c.get());
        if (!t || !t->mnemonic_) continue;
        const char32_t ch = detail::lowerAscii(t->mnemonic_);
        const Key k = detail::keyForChar(ch);
        if (k == Key::Unknown || std::find(bound.begin(), bound.end(), ch) != bound.end()) continue;
        bound.push_back(ch);
        // Apple mode has no change signal: the handler checks it when it fires (mnemonicKey).
        bindings_.push_back(reg.bindKey(Shortcut{.key = k, .alt = true}, scope, [this, ch] { return mnemonicKey(ch); },
                                        KeyBinding::Fallback));
    }
}

// moveTo closed the menus (anchored on the titles) before the move, so they move closed, and
// their submenus with them (Menu::windowChanged). Runs in a dispatch scope: removals wait.
void MenuBar::windowChanged(Window* /*old*/) {
    forgetSavedFocus();
    Window* win = window();
    if (!win) {
        bindings_.clear();
        return;
    }
    std::vector<MenuBarItem*> ts;
    for (const auto& c : children())
        if (auto* t = dynamic_cast<MenuBarItem*>(c.get()); t && t->menu_) ts.push_back(t);
    for (MenuBarItem* t : ts) {
        Menu* m = t->menu_;
        if (!m || m->window() == win) continue;
        if (!m->moveTo(win->overlay())) {  // the menu is being removed: forget it
            t->dropMenu();
            m->remove(Transition::Immediate);
        }
    }
    rebind();
}

}  // namespace wb
