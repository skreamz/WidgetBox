// Menu and MenuItem: popup menus bound to commands, with submenus, keys and mnemonics.
#include "widgetbox/menu.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "widget_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/scroll_area.hpp"

namespace wb {

namespace {

constexpr std::array<std::string_view, 3> kParts{"check", "shortcut", "arrow"};
// The columns (see MenuItem).
constexpr float kCheckWidth = 16;
constexpr float kIconWidth = 16, kIconGap = 6;
constexpr float kShortcutGap = 24;
constexpr float kArrowWidth = 12;
constexpr float kSeparatorMargin = 4;

// Decodes the UTF-8 code point at s[i] (a lone or invalid byte reads as itself). `len` gets its
// length in bytes.
char32_t decodeAt(std::string_view s, std::size_t i, std::size_t& len) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    std::size_t n = b0 < 0x80 ? 1 : (b0 >> 5) == 0x6 ? 2 : (b0 >> 4) == 0xE ? 3 : (b0 >> 3) == 0x1E ? 4 : 1;
    if (i + n > s.size()) n = 1;
    char32_t c = n == 1 ? b0 : n == 2 ? (b0 & 0x1F) : n == 3 ? (b0 & 0x0F) : (b0 & 0x07);
    for (std::size_t k = 1; k < n; ++k) {
        const auto b = static_cast<unsigned char>(s[i + k]);
        if ((b & 0xC0) != 0x80) {
            n = 1;
            c = b0;
            break;
        }
        c = (c << 6) | (b & 0x3F);
    }
    len = n;
    return c;
}

char32_t lowerAscii(char32_t c) { return c >= U'A' && c <= U'Z' ? c - U'A' + U'a' : c; }

// The character a letter or digit key types (lower case), else 0.
char32_t keyChar(Key k) {
    static constexpr std::pair<Key, char32_t> kKeys[] = {
        {Key::A, U'a'}, {Key::B, U'b'}, {Key::C, U'c'}, {Key::D, U'd'}, {Key::E, U'e'}, {Key::F, U'f'},
        {Key::G, U'g'}, {Key::H, U'h'}, {Key::I, U'i'}, {Key::J, U'j'}, {Key::K, U'k'}, {Key::L, U'l'},
        {Key::M, U'm'}, {Key::N, U'n'}, {Key::O, U'o'}, {Key::P, U'p'}, {Key::Q, U'q'}, {Key::R, U'r'},
        {Key::S, U's'}, {Key::T, U't'}, {Key::U, U'u'}, {Key::V, U'v'}, {Key::W, U'w'}, {Key::X, U'x'},
        {Key::Y, U'y'}, {Key::Z, U'z'}, {Key::Num0, U'0'}, {Key::Num1, U'1'}, {Key::Num2, U'2'},
        {Key::Num3, U'3'}, {Key::Num4, U'4'}, {Key::Num5, U'5'}, {Key::Num6, U'6'}, {Key::Num7, U'7'},
        {Key::Num8, U'8'}, {Key::Num9, U'9'}};
    for (const auto& [key, c] : kKeys)
        if (key == k) return c;
    return 0;
}

// Whether w is `chain` or inside a popup that `chain` owns (in turn).
bool inChainOf(const Widget* w, const Popup& chain) {
    for (; w; w = w->parent())
        if (auto* p = dynamic_cast<const Popup*>(w)) {
            for (const Popup* o = p; o; o = o->owner())
                if (o == &chain) return true;
            return false;
        }
    return false;
}

}  // namespace

// MenuItem.

MenuItem::MenuItem(Passkey, Command& c) : command_(&c) {
    changedConn_ = c.changed.connect([this] { syncCommand(); });
    removedConn_ = c.removed.connect([this] { commandRemoved(); });
    syncCommand();
}

MenuItem::MenuItem(Passkey, std::string text, std::function<void()> fn, std::optional<Shortcut> shown)
    : action_(std::move(fn)), shown_(shown) {
    setMarkup(text);
}

MenuItem::MenuItem(Passkey, std::string text, Menu& submenu) : submenu_(&submenu) {
    setMarkup(text);
    submenuGone_ = submenu.destroyed.connect([this] {
        submenu_ = nullptr;
        submenuGone_.disconnect();
    });
}

// Runs inside Widget::teardown's dispatch scope (in a window), so the removal is deferred.
MenuItem::~MenuItem() {
    if (!submenu_) return;
    submenuGone_.disconnect();
    std::exchange(submenu_, nullptr)->remove();
}

void MenuItem::setMarkup(const std::string& markup) {
    std::string plain;
    plain.reserve(markup.size());
    mnemonicAt_ = std::string::npos;
    mnemonicLen_ = 0;
    mnemonic_ = 0;
    for (std::size_t i = 0; i < markup.size(); ++i) {
        if (markup[i] != '&' || i + 1 >= markup.size()) {
            plain += markup[i];
            continue;
        }
        ++i;  // the character after '&'
        if (markup[i] == '&') {
            plain += '&';
            continue;
        }
        std::size_t len = 1;
        const char32_t c = decodeAt(markup, i, len);
        if (mnemonicAt_ == std::string::npos) {
            mnemonicAt_ = plain.size();
            mnemonicLen_ = len;
            mnemonic_ = c;
        }
        plain.append(markup, i, len);
        i += len - 1;
    }
    if (plain != text_) {
        text_ = std::move(plain);
        invalidateLayout();
    }
    invalidatePaint();
}

void MenuItem::syncCommand() {
    Command* c = command_;
    if (!c) return;
    setMarkup(c->label());
    if (shown_ != c->shortcut()) {
        shown_ = c->shortcut();
        invalidateLayout();
    }
    setEnabledInMenu(c->enabled());
    setCheckedState(c->checkable() && c->checked());
    radio_ = !c->group().empty();
    if (icon_ != c->icon()) {
        const bool presence = icon_.has_value() != c->icon().has_value();
        icon_ = c->icon();
        if (presence)
            if (Menu* m = menu()) m->invalidateItems();
    }
    invalidatePaint();
}

// Keeps the last text and shortcut.
void MenuItem::commandRemoved() {
    command_ = nullptr;
    changedConn_.disconnect();
    removedConn_.disconnect();
    setEnabledInMenu(false);
}

// A focused item that gets disabled hands focus to its open menu, so the keys still reach it.
void MenuItem::setEnabledInMenu(bool on) {
    const bool hadFocus = hasFocus();
    setEnabled(on);
    if (hadFocus && !hasFocus())
        if (Menu* m = menu(); m && m->isOpen()) m->focus();
}

std::string MenuItem::shortcutText() const {
    if (!shown_) return {};
    const Context* c = context();
    return shown_->text(c && c->appleModifiers());
}

Menu* MenuItem::menu() const {
    for (Widget* w = parent(); w; w = w->parent())
        if (auto* m = dynamic_cast<Menu*>(w)) return m;
    return nullptr;
}

std::span<const std::string_view> MenuItem::styleParts() const { return kParts; }

Size MenuItem::measure(Size) {
    const Insets pad = style().padding;
    const Size t = detail::measureText(*this, text_, {});
    float w = kCheckWidth + t.w + kArrowWidth;
    const Menu* m = menu();
    if (m && m->hasIcons()) w += kIconWidth + kIconGap;
    if (const std::string sc = shortcutText(); !sc.empty())
        w += kShortcutGap + detail::measureText(*this, sc, {}).w;
    const float h = std::max(t.h, kCheckWidth);
    return {w + pad.left + pad.right, h + pad.top + pad.bottom};
}

bool MenuItem::handleEvent(const Event& e) {
    Menu* m = menu();
    if (!m) return false;
    if (auto* p = std::get_if<PointerEvent>(&e)) {
        if (p->action == PointerAction::Move && p->type != PointerType::Touch) m->hoverItem(*this);
        return false;
    }
    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        if (!g->down) return false;
        if (g->button == GamepadButton::DPadDown) m->navigate(this, 1, 0, 0);
        else if (g->button == GamepadButton::DPadUp) m->navigate(this, -1, 0, 0);
        else return false;
        return true;
    }
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down) return false;
    switch (k->key) {
    case Key::Down: m->navigate(this, 1, 0, 0); return true;
    case Key::Up: m->navigate(this, -1, 0, 0); return true;
    case Key::Home: m->navigate(this, 0, -1, 0); return true;
    case Key::End: m->navigate(this, 0, 1, 0); return true;
    case Key::PageUp: m->navigate(this, 0, 0, -1); return true;
    case Key::PageDown: m->navigate(this, 0, 0, 1); return true;
    default: return false;
    }
}

void MenuItem::activate() {
    if (Menu* m = menu()) m->activateItem(*this, false);
}

void MenuItem::paintContent(Painter& p) {
    const Style& st = style();
    const Rect c = bounds().inset(st.padding);
    const float cy = c.y + c.h * 0.5f;
    const Menu* m = menu();
    float x = c.x;
    if (state() & Checked) {
        const Color col = partStyle(0).foreground;
        const float cx = x + kCheckWidth * 0.5f;
        if (radio_) {
            p.fillRoundedRect({cx - 3, cy - 3, 6, 6}, 3, col);
        } else {
            const Vec2 pts[] = {{cx - 4, cy}, {cx - 1, cy + 3}, {cx + 4, cy - 3}};
            p.strokePolyline(pts, 1.5f, col);
        }
    }
    x += kCheckWidth;
    if (m && m->hasIcons()) {
        if (icon_ && icon_->texture != TextureId::Invalid) {
            const Rect dst{x, cy - kIconWidth * 0.5f, kIconWidth, kIconWidth};
            p.image(icon_->texture, dst, icon_->uv, icon_->monochrome ? st.foreground : Color{255, 255, 255, 255});
        }
        x += kIconWidth + kIconGap;
    }
    const float right = c.x + c.w - kArrowWidth;
    float labelRight = right;
    if (const std::string sc = shortcutText(); !sc.empty()) {
        const float w = detail::measureText(*this, sc, {}).w;
        detail::paintText(p, *this, sc, {right - w, c.y, w, c.h}, partStyle(1).foreground, {});
        labelRight = right - w - kShortcutGap;
    }
    const Rect label{x, c.y, std::max(0.f, labelRight - x), c.h};
    detail::paintText(p, *this, text_, label, st.foreground, {});
    if (m && m->mnemonicsShown() && mnemonicAt_ != std::string::npos) {
        const std::string_view t = text_;
        const Size run = detail::measureText(*this, t, {});
        const float before = detail::measureText(*this, t.substr(0, mnemonicAt_), {}).w;
        const float w = detail::measureText(*this, t.substr(mnemonicAt_, mnemonicLen_), {}).w;
        float ascent = run.h * 0.8f;
        if (Context* ctx = context())
            ascent = ctx->fonts().metrics(detail::fontFamilyOf(*this), st.fontSize, p.scale()).ascent;
        const float top = label.y + (label.h - run.h) * 0.5f;
        if (label.x + before < label.x + label.w) p.fillRect({label.x + before, top + ascent + 1, w, 1}, st.foreground);
    }
    if (submenu_) {
        const float ax = right + kArrowWidth * 0.5f;
        const Vec2 pts[] = {{ax - 2, cy - 4}, {ax + 2, cy}, {ax - 2, cy + 4}};
        p.strokePolyline(pts, 1.5f, partStyle(2).foreground);
    }
}

// Menu.

Menu::Menu() {
    list();
    closedConn_ = closed.connect([this] {
        cancelHoverTimer();
        hoverItem_ = nullptr;
        hoverGone_.disconnect();
    });
}

Menu::~Menu() { cancelHoverTimer(); }

ScrollArea& Menu::list() {
    if (!list_) {
        list_ = &add<ScrollArea>();
        listGone_ = list_->destroyed.connect([this] {
            list_ = nullptr;
            listGone_.disconnect();
        });
    }
    return *list_;
}

MenuItem& Menu::addCommand(Command& c) {
    MenuItem& it = list().add<MenuItem>(MenuItem::Passkey{}, c);
    if (c.icon()) invalidateItems();
    return it;
}

MenuItem& Menu::addAction(std::string text, std::function<void()> fn, std::optional<Shortcut> shown) {
    return list().add<MenuItem>(MenuItem::Passkey{}, std::move(text), std::move(fn), shown);
}

Menu& Menu::addSubmenu(std::string text) {
    Window* win = window();
    if (!win) throw std::logic_error("wb::Menu: addSubmenu needs the menu in a window");
    Menu& sub = win->overlay().add<Menu>();
    sub.setGap(0);
    sub.setOwner(this);
    list().add<MenuItem>(MenuItem::Passkey{}, std::move(text), sub);
    return sub;
}

Separator& Menu::addSeparator() {
    Separator& s = list().add<Separator>();
    s.layout().margin = Insets{0, kSeparatorMargin, 0, kSeparatorMargin};
    return s;
}

void Menu::clear() {
    if (!list_) return;
    // In a window, the removals wait for this scope, so every pointer below stays valid; a
    // detached menu runs no handlers.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    std::vector<Widget*> kids;
    for (const auto& c : list_->children()) kids.push_back(c.get());
    for (Widget* w : kids) w->remove();
}

Menu& Menu::showBelow(Widget& anchor, bool fromKeyboard) {
    const Rect r = anchor.bounds();
    show(anchor, std::nullopt, Placement::Below, {r.x, r.y + r.h},
         fromKeyboard ? FocusOnOpen::FirstItem : FocusOnOpen::Self, fromKeyboard);
    return *this;
}

Menu& Menu::showAt(Widget& target, Vec2 windowPoint, bool fromKeyboard) {
    show(target, windowPoint, Placement::Below, windowPoint,
         fromKeyboard ? FocusOnOpen::FirstItem : FocusOnOpen::Self, fromKeyboard);
    return *this;
}

void Menu::show(Widget& target, std::optional<Vec2> point, Placement placement, Vec2 announced,
                FocusOnOpen focus, bool fromKeyboard) {
    // aboutToOpen handlers and updaters are user code: removals wait for this scope.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    aboutToOpen.emit(target, announced);
    if (list_) {
        std::vector<std::weak_ptr<Command>> cmds;
        for (const auto& c : list_->children())
            if (auto* it = dynamic_cast<MenuItem*>(c.get()); it && it->command_)
                cmds.push_back(it->command_->weak_from_this());
        for (const auto& w : cmds)
            if (auto c = w.lock()) c->update();
    }
    // The chain root remembers where focus was, unless it is already inside the chain.
    if (Window* win = window(); win && !owner()) {
        Widget* f = win->focusedWidget();
        if (!inChainOf(f, *this)) {
            returnFocus_ = f;
            returnGone_.disconnect();
            if (f)
                returnGone_ = f->destroyed.connect([this] {
                    returnFocus_ = nullptr;
                    returnGone_.disconnect();
                });
        }
    }
    if (point) openAt(target, *point);
    else open(target, placement);
    if (!isOpen()) return;
    const Context* ctx = context();
    mnemonicsShown_ = fromKeyboard && ctx && !ctx->appleModifiers();
    invalidateItems();  // the shortcut texts follow appleModifiers(), which has no signal
    if (focus == FocusOnOpen::Self) {
        this->focus();
    } else if (focus == FocusOnOpen::FirstItem) {
        const auto items = enabledItems();
        if (items.empty()) {
            this->focus();
        } else {
            list_->scrollToChild(*items.front());  // not laid out yet: revealed at layout
            items.front()->focus();
        }
    }
}

Menu* Menu::chainRoot() {
    Menu* root = this;
    for (Popup* o = owner(); o; o = o->owner())
        if (auto* m = dynamic_cast<Menu*>(o)) root = m;
    return root;
}

std::vector<MenuItem*> Menu::enabledItems() const {
    std::vector<MenuItem*> out;
    if (!list_) return out;
    for (const auto& c : list_->children())
        if (auto* it = dynamic_cast<MenuItem*>(c.get()); it && it->visible() && it->enabled()) out.push_back(it);
    return out;
}

bool Menu::hasIcons() const {
    if (!list_) return false;
    for (const auto& c : list_->children())
        if (auto* it = dynamic_cast<const MenuItem*>(c.get()); it && it->icon_) return true;
    return false;
}

void Menu::invalidateItems() {
    if (!list_) return;
    for (const auto& c : list_->children()) c->invalidateLayout();
}

MenuItem* Menu::focusedItem() const {
    Window* win = window();
    auto* it = win ? dynamic_cast<MenuItem*>(win->focusedWidget()) : nullptr;
    return it && it->menu() == this ? it : nullptr;
}

void Menu::navigate(MenuItem* from, int step, int jump, int page) {
    const auto items = enabledItems();
    if (items.empty()) return;
    const int n = static_cast<int>(items.size());
    const auto found = std::find(items.begin(), items.end(), from);
    const int i = found == items.end() ? -1 : static_cast<int>(found - items.begin());
    int target;
    if (jump != 0) {
        target = jump < 0 ? 0 : n - 1;
    } else if (page != 0) {
        // How many items of this height fit in the list's viewport (at least 1).
        const float h = items.front()->bounds().h;
        const int per = list_ && h > 0 ? std::max(1, static_cast<int>(list_->bounds().h / h)) : 1;
        target = i < 0 ? (page > 0 ? 0 : n - 1) : std::clamp(i + page * per, 0, n - 1);
    } else if (i < 0) {
        target = step > 0 ? 0 : n - 1;
    } else {
        target = ((i + step) % n + n) % n;
    }
    focusItem(*items[static_cast<std::size_t>(target)]);
}

void Menu::focusItem(MenuItem& it) {
    it.focus();  // focus handlers are user code
    if (it.hasFocus()) it.scrollIntoView();
}

void Menu::activateItem(MenuItem& it, bool fromKeyboard) {
    if (!it.enabled()) return;
    if (it.submenu_) {
        openSubmenu(it, fromKeyboard ? FocusOnOpen::FirstItem : FocusOnOpen::Keep, fromKeyboard);
        return;
    }
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    // Copied first: closing runs handlers that may remove the item, this menu or the command.
    const bool isCommand = it.command_ != nullptr;
    std::weak_ptr<Command> cmd = isCommand ? it.command_->weak_from_this() : std::weak_ptr<Command>{};
    std::function<void()> fn = it.action_;
    chainRoot()->close();
    if (isCommand) {
        if (auto c = cmd.lock()) c->trigger();
    } else if (fn) {
        fn();
    }
}

void Menu::openSubmenu(MenuItem& it, FocusOnOpen focus, bool fromKeyboard) {
    Menu* sub = it.submenu_;
    if (!sub || !it.enabled()) return;
    cancelHoverTimer();
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    // Another item's open submenu closes first.
    if (list_)
        for (const auto& c : list_->children())
            if (auto* other = dynamic_cast<MenuItem*>(c.get()); other && other != &it && other->submenu_ &&
                                                                other->submenu_->isOpen())
                other->submenu_->close();
    const Rect r = it.bounds();
    sub->show(it, std::nullopt, Placement::Right, {r.x + r.w, r.y}, focus, fromKeyboard);
}

void Menu::hoverItem(MenuItem& it) {
    if (hoverItem_ != &it) {
        cancelHoverTimer();
        hoverItem_ = &it;
        hoverGone_ = it.destroyed.connect([this] {
            cancelHoverTimer();
            hoverItem_ = nullptr;
            hoverGone_.disconnect();
        });
        std::optional<Context::DispatchGuard> guard;
        if (Context* c = context()) guard.emplace(*c);
        // Hovering another item closes the open submenu at once.
        if (list_)
            for (const auto& c : list_->children())
                if (auto* other = dynamic_cast<MenuItem*>(c.get()); other && other != &it && other->submenu_ &&
                                                                    other->submenu_->isOpen())
                    other->submenu_->close();
        if (hoverItem_ == &it && it.submenu_ && !it.submenu_->isOpen() && it.enabled())
            if (Context* c = context())
                // Cancelled by every hover change, close and ~Menu, so `this` is alive when it fires.
                hoverTimer_ = c->addTimer(kSubmenuDelay, [this] {
                    hoverTimer_ = TimerId::Invalid;
                    if (isOpen() && hoverItem_ && hoverItem_->submenu_)
                        openSubmenu(*hoverItem_, FocusOnOpen::Keep, false);
                });
    }
    if (hoverItem_ == &it && !it.hasFocus()) it.focus();
}

void Menu::cancelHoverTimer() {
    if (hoverTimer_ == TimerId::Invalid) return;
    if (Context* c = context()) c->cancelTimer(hoverTimer_);
    hoverTimer_ = TimerId::Invalid;
}

bool Menu::mnemonicKey(const KeyEvent& k) {
    if (k.mods.ctrl || k.mods.super) return false;
    const char32_t ch = keyChar(k.key);
    if (!ch) return false;
    std::vector<MenuItem*> matches;
    for (MenuItem* it : enabledItems())
        if (it->mnemonic_ && lowerAscii(it->mnemonic_) == ch) matches.push_back(it);
    if (matches.empty()) return false;
    if (matches.size() == 1) {
        if (!k.repeat) activateItem(*matches.front(), true);
        return true;
    }
    const auto cur = std::find(matches.begin(), matches.end(), focusedItem());
    const std::size_t next = cur == matches.end() ? 0 : static_cast<std::size_t>(cur - matches.begin() + 1) % matches.size();
    focusItem(*matches[next]);
    return true;
}

bool Menu::handleEvent(const Event& e) {
    if (!isOpen()) return Popup::handleEvent(e);
    MenuItem* cur = focusedItem();
    // Left, Right and activation, shared by the keys and the D-pad.
    auto left = [&] {
        if (dynamic_cast<Menu*>(owner())) close();  // back to the parent item
        else navigateOut.emit(-1);
        return true;
    };
    auto right = [&] {
        if (cur && cur->submenu_) openSubmenu(*cur, FocusOnOpen::FirstItem, true);
        else chainRoot()->navigateOut.emit(1);
        return true;
    };
    auto enter = [&](bool repeat) {
        if (cur && !repeat) activateItem(*cur, true);
        return cur != nullptr;
    };
    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        if (!g->down) return false;
        switch (g->button) {
        case GamepadButton::DPadLeft: return left();
        case GamepadButton::DPadRight: return right();
        case GamepadButton::A: return enter(false);
        // The Menu itself has focus (an item handles these itself).
        case GamepadButton::DPadDown: navigate(nullptr, 1, 0, 0); return true;
        case GamepadButton::DPadUp: navigate(nullptr, -1, 0, 0); return true;
        default: return false;
        }
    }
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down) return false;
    switch (k->key) {
    case Key::Left: return left();
    case Key::Right: return right();
    case Key::Enter:
    case Key::Space: return enter(k->repeat);
    case Key::Tab:
        chainRoot()->close();  // focus returns, then the built-in Tab moves on from there
        return false;
    // The Menu itself has focus (an item handles these itself).
    case Key::Down: navigate(nullptr, 1, 0, 0); return true;
    case Key::Up: navigate(nullptr, -1, 0, 0); return true;
    case Key::Home:
    case Key::PageUp: navigate(nullptr, 0, -1, 0); return true;
    case Key::End:
    case Key::PageDown: navigate(nullptr, 0, 1, 0); return true;
    default: return mnemonicKey(*k);
    }
}

Widget* Menu::focusReturnTarget() const { return returnFocus_ ? returnFocus_ : anchor(); }

// moveTo closed the submenus (anchored in the moved subtree) before the move, so they move
// closed. windowChanged runs in a dispatch scope: removals wait, so the pointers stay valid.
void Menu::windowChanged(Window* /*old*/) {
    Window* win = window();
    if (!win || !list_) return;
    std::vector<MenuItem*> items;
    for (const auto& c : list_->children())
        if (auto* it = dynamic_cast<MenuItem*>(c.get()); it && it->submenu_) items.push_back(it);
    for (MenuItem* it : items) {
        Menu* sub = it->submenu_;
        if (!sub || sub->window() == win) continue;
        if (!sub->moveTo(win->overlay())) {  // the submenu is being removed: forget it
            it->submenuGone_.disconnect();
            std::exchange(it->submenu_, nullptr)->remove();
        }
    }
}

}  // namespace wb
