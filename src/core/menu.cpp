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

#include "command_window.hpp"
#include "icon_paint.hpp"
#include "menu_detail.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/scroll_area.hpp"
#include "layout_detail.hpp"

namespace wb {

namespace {

constexpr std::array<std::string_view, 3> kParts{"check", "shortcut", "arrow"};
// The columns (see MenuItem).
constexpr float kCheckWidth = 16;
constexpr float kIconWidth = 16, kIconGap = 6;
constexpr float kShortcutGap = 24;
constexpr float kArrowWidth = 12;
constexpr float kSeparatorMargin = 4;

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

namespace detail {

MenuMarkup parseMenuMarkup(std::string_view markup) {
    MenuMarkup out;
    out.plain.reserve(markup.size());
    // As Command::plainLabel(): "&&" is '&', a lone trailing '&' is dropped.
    for (std::size_t i = 0; i < markup.size(); ++i) {
        if (markup[i] != '&') {
            out.plain += markup[i];
            continue;
        }
        if (++i >= markup.size()) break;  // the character after '&'
        if (markup[i] == '&') {
            out.plain += '&';
            continue;
        }
        std::size_t end = i;
        const char32_t c = decodeUtf8(markup, end);
        if (out.mnemonicAt == std::string::npos) {
            out.mnemonicAt = out.plain.size();
            out.mnemonic = c;
        }
        out.plain.append(markup, i, end - i);
        i = end - 1;
    }
    return out;
}

char32_t lowerAscii(char32_t c) { return c >= U'A' && c <= U'Z' ? c - U'A' + U'a' : c; }

namespace {
constexpr std::pair<Key, char32_t> kKeyChars[] = {
    {Key::A, U'a'}, {Key::B, U'b'}, {Key::C, U'c'}, {Key::D, U'd'}, {Key::E, U'e'}, {Key::F, U'f'},
    {Key::G, U'g'}, {Key::H, U'h'}, {Key::I, U'i'}, {Key::J, U'j'}, {Key::K, U'k'}, {Key::L, U'l'},
    {Key::M, U'm'}, {Key::N, U'n'}, {Key::O, U'o'}, {Key::P, U'p'}, {Key::Q, U'q'}, {Key::R, U'r'},
    {Key::S, U's'}, {Key::T, U't'}, {Key::U, U'u'}, {Key::V, U'v'}, {Key::W, U'w'}, {Key::X, U'x'},
    {Key::Y, U'y'}, {Key::Z, U'z'}, {Key::Num0, U'0'}, {Key::Num1, U'1'}, {Key::Num2, U'2'},
    {Key::Num3, U'3'}, {Key::Num4, U'4'}, {Key::Num5, U'5'}, {Key::Num6, U'6'}, {Key::Num7, U'7'},
    {Key::Num8, U'8'}, {Key::Num9, U'9'}};
}  // namespace

char32_t keyChar(Key k) {
    for (const auto& [key, c] : kKeyChars)
        if (key == k) return c;
    return 0;
}

Key keyForChar(char32_t c) {
    c = lowerAscii(c);
    for (const auto& [key, ch] : kKeyChars)
        if (ch == c) return key;
    return Key::Unknown;
}

}  // namespace detail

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
    if (owner_ && icon_) owner_->iconsChanged();
    if (!submenu_) return;
    submenuGone_.disconnect();
    std::exchange(submenu_, nullptr)->remove(Transition::Immediate);
}

void MenuItem::setMarkup(const std::string& markup) {
    detail::MenuMarkup m = detail::parseMenuMarkup(markup);
    mnemonicAt_ = m.mnemonicAt;
    mnemonic_ = m.mnemonic;
    if (m.plain != text_) {
        text_ = std::move(m.plain);
        invalidateLayout();
    }
    invalidatePaint();
}

MenuItem& detail::OwnMenuItem::add(Menu& menu, StringId text, std::function<void()> fn,
                                   std::optional<Shortcut> shown) {
    MenuItem& item = menu.addAction(stringsOf(menu).get(text), std::move(fn), shown);
    item.ownText_ = text;
    noteTable(item.ownTextFrom_, menu);
    return item;
}

void MenuItem::refreshOwnText() {
    if (!ownText_ || !detail::textOutdated(ownTextFrom_, *this)) return;
    setMarkup(detail::stringsOf(*this).get(*ownText_));
    detail::noteTable(ownTextFrom_, *this);
}

void MenuItem::stringsChanged() { refreshOwnText(); }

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
            if (Menu* m = menu()) m->iconsChanged();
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

// Removed (or moved out of its menu) while focused: the menu takes focus after the next layout.
// No user code may run here, so the focus waits for Menu::afterLayout.
void MenuItem::focusChanged(bool gained) {
    if (owner_) owner_->openingFocus_ = false;  // moved; an opening sets it again
    if (!gained && owner_ && !menu() && owner_->isOpen()) owner_->requestRefocus();
}

// A focused item that gets disabled hands focus to its open menu, so the keys still reach it.
void MenuItem::setEnabledInMenu(bool on) {
    const bool hadFocus = hasFocus();
    Menu* const owner = hadFocus ? menu() : nullptr;
    const bool opening = owner && owner->openingFocus_;
    setEnabled(on);
    if (hadFocus && !hasFocus())
        if (Menu* m = menu(); m && m->isOpen()) {
            m->focus();
            // Menu::askAgain finds another item for it.
            if (m == owner && m->hasFocus()) m->openingFocus_ = opening;
        }
}

std::string MenuItem::shortcutText() const {
    if (!shown_) return {};
    const Context* c = context();
    return shown_->text(c && c->appleModifiers(), detail::stringsOf(*this));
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

void MenuItem::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = text_;
    out.description = shortcutText();
    if (command_ && command_->checkable()) out.states.checkable = true;
    if (submenu_) {
        out.states.expandable = true;
        out.states.expanded = submenu_->isOpen();
        if (enabled() && !out.states.expanded) out.actions.add(AccessAction::Expand);
    }
}

// Activate is Widget's (activate(): a click). Expand opens the submenu on its first item, as
// Right does on a focused submenu item.
bool MenuItem::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    if (action != AccessAction::Expand) return Widget::performAccessibilityAction(action, args);
    Menu* m = menu();
    if (!enabled() || !m || !submenu_ || submenu_->isOpen()) return false;
    m->openSubmenu(*this, Menu::FocusOnOpen::FirstItem, true);
    return true;
}

void MenuItem::paintContent(Painter& p) {
    const Style& st = style();
    // The columns are worked out left to right, and each part's box is turned as it is drawn.
    const Rect c = bounds().inset(st.padding);
    const auto turned = [&, turn = detail::rtl(*this)](Rect r) { return detail::mirrorIf(turn, bounds(), r); };
    const float cy = c.y + c.h * 0.5f;
    const Menu* m = menu();
    float x = c.x;
    {
        // Part "check"'s mark (one image for the tick and the radio dot), over the square
        // around the shape. It shows while checked: a transition into or out of the checked
        // state fades it in or out.
        const Style& cs = partStyle(0);
        const Color col = cs.foreground;
        const float cx = turned({x, c.y, kCheckWidth, c.h}).x + kCheckWidth * 0.5f;
        const detail::MarkShown shown{.from = detail::SkinClocks::transitionFrom(*this).has(WidgetState::Checked),
                                      .to = state().has(WidgetState::Checked)};
        if (radio_) {
            const Rect dot{cx - 3, cy - 3, 6, 6};
            detail::paintMark(p, *this, 1, detail::markBox(dot), cs, shown, [&] { p.fillRoundedRect(dot, 3, col); });
        } else {
            const Vec2 pts[] = {{cx - 4, cy}, {cx - 1, cy + 3}, {cx + 4, cy - 3}};
            detail::paintMark(p, *this, 1, detail::markBox({cx - 4, cy - 3, 8, 6}), cs, shown,
                              [&] { p.strokePolyline(pts, 1.5f, col); });
        }
    }
    x += kCheckWidth;
    if (m && m->hasIcons()) {
        if (icon_ && icon_->texture != TextureId::Invalid) {
            const Rect dst = turned({x, cy - kIconWidth * 0.5f, kIconWidth, kIconWidth});
            detail::paintIcon(p, *this, *icon_, dst, st.foreground);
        }
        x += kIconWidth + kIconGap;
    }
    const float right = c.x + c.w - kArrowWidth;
    float labelRight = right;
    if (const std::string sc = shortcutText(); !sc.empty()) {
        const float w = detail::measureText(*this, sc, {}).w;
        detail::paintText(p, *this, sc, turned({right - w, c.y, w, c.h}), partStyle(1).foreground, {});
        labelRight = right - w - kShortcutGap;
    }
    const Rect label = turned({x, c.y, std::max(0.f, labelRight - x), c.h});
    detail::paintText(p, *this, text_, label, st.foreground, {});
    if (m && m->mnemonicsShown() && mnemonicAt_ != std::string::npos)
        detail::paintMnemonicLine(p, *this, text_, mnemonicAt_, label, st.foreground);
    if (submenu_) {
        const float ax = turned({right, c.y, kArrowWidth, c.h}).x + kArrowWidth * 0.5f;
        const Vec2 pts[] = {{ax - 2, cy - 4}, {ax + 2, cy}, {ax - 2, cy + 4}};
        const Style& as = partStyle(2);
        detail::paintEndArrow(p, *this, 3, detail::markBox({ax - 2, cy - 4, 4, 8}), as,
                              [&] { p.strokePolyline(pts, 1.5f, as.foreground); });
    }
}

// Menu.

Menu::Menu() {
    list();
    closedConn_ = closed.connect([this] {
        press_.reset();
        cancelHoverTimer();
        hoverItem_ = nullptr;
        hoverGone_.disconnect();
    });
}

Menu::~Menu() {
    cancelHoverTimer();
    // A detached menu's items are destroyed after this body: they must not reach it.
    if (list_)
        for (const auto& c : list_->children())
            if (auto* it = dynamic_cast<MenuItem*>(c.get())) it->owner_ = nullptr;
}

MenuItem& Menu::adopt(MenuItem& it) {
    it.owner_ = this;
    it.ownerGone_ = destroyed.connect([&it] { it.owner_ = nullptr; });
    if (it.icon_) iconsChanged();
    return it;
}

void Menu::iconsChanged() {
    iconsKnown_ = false;
    invalidateItems();
}

void Menu::requestRefocus() { requestAfterLayout(); }

void Menu::afterLayout() {
    Popup::afterLayout();
    Window* win = window();
    if (isOpen() && win && !win->focusedWidget()) focus();
    askAgain();
}

void Menu::updateCommands() {
    if (!list_) return;
    std::vector<std::weak_ptr<Command>> cmds;
    for (const auto& c : list_->children())
        if (auto* it = dynamic_cast<MenuItem*>(c.get()); it && it->command_ && !removalPendingFor(*it))
            cmds.push_back(it->command_->weak_from_this());
    const detail::CommandWindowScope from(context(), window());
    for (const auto& w : cmds)
        if (auto c = w.lock()) c->update();
}

// What the lost focus owes (a field's commit) is done in afterLayout() too, in an order that isn't
// known. So with anything left to run after this it waits a turn, and after that it asks at once (the
// menu is about to be drawn) and, if something is left even then, a last time. The layout's dispatch
// scope keeps this alive.
void Menu::askAgain() {
    if (asksLeft_ == 0) return;
    const bool first = asksLeft_ == kAsks;
    --asksLeft_;
    Window* win = window();
    if (!isOpen() || !win || !win->afterLayoutWaits(*this)) asksLeft_ = 0;
    if (!isOpen()) return;
    if (asksLeft_ > 0) {
        requestAfterLayout();
        if (first) return;
    }
    updateCommands();
    // Still where the opening put it, but on the Menu: its item was disabled, or none was enabled.
    if (isOpen() && openingFocus_ && hasFocus()) focusFirstItem();
    if (asksLeft_ == 0) openingFocus_ = false;
}

void Menu::focusFirstItem() {
    for (MenuItem* it : enabledItems()) {
        it->focus();  // focus handlers are user code
        if (!it->hasFocus()) continue;
        openingFocus_ = true;
        if (!list_ || it->parent() != list_ || list_->children().empty()) return;
        // Revealed from the top: only an item below the first page scrolls the list.
        const float top = list_->children().front()->bounds().y;
        const Rect r = it->bounds();
        const bool laidOut = list_->bounds().h > 0;
        if (!laidOut || r.y + r.h - top > list_->bounds().h) list_->scrollToChild(*it);
        return;
    }
}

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
    return adopt(list().add<MenuItem>(MenuItem::Passkey{}, c));
}

MenuItem& Menu::addAction(std::string text, std::function<void()> fn, std::optional<Shortcut> shown) {
    return adopt(list().add<MenuItem>(MenuItem::Passkey{}, std::move(text), std::move(fn), shown));
}

Menu& Menu::addSubmenu(std::string text) {
    Window* win = window();
    if (!win) throw std::logic_error("wb::Menu: addSubmenu needs the menu in a window");
    Menu& sub = win->overlay().add<Menu>();
    sub.setGap(0);
    sub.setOwner(this);
    adopt(list().add<MenuItem>(MenuItem::Passkey{}, std::move(text), sub));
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
    // Focus inside the chain (an item, or a submenu that goes with its item) moves to the menu
    // first, so the keys still reach it.
    if (Window* win = window();
        win && isOpen() && win->focusedWidget() != this && inChainOf(win->focusedWidget(), *this))
        focus();
    std::vector<Widget*> kids;
    for (const auto& c : list_->children()) kids.push_back(c.get());
    for (Widget* w : kids) w->remove(Transition::Immediate);
}

Menu& Menu::showBelow(Widget& anchor, bool fromKeyboard) {
    const Rect r = anchor.mapRectToWindow(anchor.bounds());  // the drawn box
    show(anchor, std::nullopt, Placement::Below, {detail::rtl(anchor) ? r.x + r.w : r.x, r.y + r.h},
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
    updateCommands();
    // A menu filled before it was in a window has English texts, and nothing told it since.
    if (list_)
        for (const auto& c : list_->children())
            if (auto* it = dynamic_cast<MenuItem*>(c.get())) it->refreshOwnText();
    // The chain root remembers where focus was, unless it is already inside the chain.
    if (Window* win = window(); win && !owner()) {
        Widget* f = win->focusedWidget();
        if (!inChainOf(f, *this)) setReturnFocus(f);
    }
    // Each opening starts scrolled to the top (applied at the next layout).
    if (list_) list_->setScrollOffset({0, 0});
    if (point) openAt(target, *point);
    else open(target, placement);
    if (!isOpen()) return;
    const Context* ctx = context();
    mnemonicsShown_ = fromKeyboard && ctx && !ctx->appleModifiers();
    invalidateItems();  // the shortcut texts follow appleModifiers(), which has no signal
    openingFocus_ = false;
    if (focus == FocusOnOpen::Self) {
        this->focus();
    } else if (focus == FocusOnOpen::FirstItem) {
        // The first enabled item that takes focus; else the Menu itself, so the keys still work.
        focusFirstItem();
        if (!openingFocus_) {
            this->focus();
            openingFocus_ = hasFocus();
        }
    }
    if (!isOpen()) return;
    asksLeft_ = kAsks;
    requestAfterLayout();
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
        if (auto* it = dynamic_cast<MenuItem*>(c.get()); it && it->visible() && it->enabled() && !removalPendingFor(*it))
            out.push_back(it);
    return out;
}

bool Menu::hasIcons() const {
    if (!iconsKnown_) {
        hasIcons_ = false;
        if (list_)
            for (const auto& c : list_->children())
                if (auto* it = dynamic_cast<const MenuItem*>(c.get()); it && it->icon_) hasIcons_ = true;
        iconsKnown_ = true;
    }
    return hasIcons_;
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
    // The menu's own keys and D-pad: a keyboard or gamepad move (UiFeedback::FocusMove).
    std::optional<Window::NavMove> nav;
    if (Window* win = window()) nav.emplace(*win);
    const int n = static_cast<int>(items.size());
    const auto found = std::find(items.begin(), items.end(), from);
    const int i = found == items.end() ? -1 : static_cast<int>(found - items.begin());
    int target;
    if (jump != 0) {
        target = jump < 0 ? 0 : n - 1;
    } else if (page != 0) {
        if (MenuItem* paged = pageTarget(from, page)) focusItem(*paged);
        return;
    } else if (i < 0) {
        target = step > 0 ? 0 : n - 1;
    } else {
        target = ((i + step) % n + n) % n;
    }
    focusItem(*items[static_cast<std::size_t>(target)]);
}

MenuItem* Menu::pageTarget(const MenuItem* from, int dir) const {
    if (!list_) return nullptr;
    // Every shown row counts: items (disabled ones too) and separators.
    std::vector<Widget*> rows;
    for (const auto& c : list_->children())
        if (c->visible() && !removalPendingFor(*c)) rows.push_back(c.get());
    if (rows.empty()) return nullptr;
    const int n = static_cast<int>(rows.size());
    auto usable = [&](int k) -> MenuItem* {
        auto* it = dynamic_cast<MenuItem*>(rows[static_cast<std::size_t>(k)]);
        return it && it->enabled() ? it : nullptr;
    };
    const float page = list_->bounds().h;
    int t;
    if (!(page > 0)) {
        t = dir > 0 ? n - 1 : 0;  // not laid out: the far end
    } else {
        // From the current item, or from the top (PageDown) or the bottom (PageUp) of the list.
        const bool fromRow = from && std::find(rows.begin(), rows.end(), from) != rows.end();
        const float ref = fromRow ? from->bounds().y : (dir > 0 ? rows.front() : rows.back())->bounds().y;
        const float y = ref + static_cast<float>(dir) * page;
        // The row containing y (clamped to the ends).
        t = n - 1;
        for (int k = 0; k < n; ++k) {
            const Rect r = rows[static_cast<std::size_t>(k)]->bounds();
            if (r.y + r.h > y) {
                t = k;
                break;
            }
        }
    }
    // The nearest enabled item; on a tie, the one back toward the start of the move.
    for (int d = 0; d < n; ++d) {
        if (t - dir * d >= 0 && t - dir * d < n)
            if (MenuItem* it = usable(t - dir * d)) return it;
        if (d > 0 && t + dir * d >= 0 && t + dir * d < n)
            if (MenuItem* it = usable(t + dir * d)) return it;
    }
    return nullptr;
}

void Menu::focusItem(MenuItem& it) {
    it.focus();  // focus handlers are user code
    if (it.hasFocus()) detail::scrollIntoViewInstant(it);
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
    Window* const win = window();
    // Activate, then the chain's Close (the item stays alive under the guard).
    if (Context* c = context()) c->emitFeedback(UiFeedback::Activate, &it);
    chainRoot()->close();
    const detail::CommandWindowScope from(win ? &win->context() : nullptr, win);
    if (isCommand) {
        // Asked again, as for a shortcut: the item may show what was true before the menu opened.
        if (auto c = cmd.lock()) {
            c->update();
            c->trigger();
        }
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
    closeOtherSubmenus(&it);  // another item's open submenu closes first
    const Rect r = it.bounds();
    sub->show(it, std::nullopt, Placement::End, {detail::rtl(it) ? r.x : r.x + r.w, r.y}, focus, fromKeyboard);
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
        closeOtherSubmenus(&it);  // hovering another item closes the open submenu at once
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

void Menu::closeOtherSubmenus(const MenuItem* keep) {
    if (!list_) return;
    // Collected first: closing runs handlers (removals wait for the caller's dispatch scope).
    std::vector<Menu*> open;
    for (const auto& c : list_->children())
        if (auto* other = dynamic_cast<MenuItem*>(c.get());
            other && other != keep && other->submenu_ && other->submenu_->isOpen())
            open.push_back(other->submenu_);
    for (Menu* sub : open) sub->close();
}

void Menu::cancelHoverTimer() {
    if (hoverTimer_ == TimerId::Invalid) return;
    if (Context* c = context()) c->cancelTimer(hoverTimer_);
    hoverTimer_ = TimerId::Invalid;
}

bool Menu::mnemonicKey(const KeyEvent& k) {
    if (k.mods.ctrl || k.mods.super) return false;
    const char32_t ch = detail::keyChar(k.key);
    if (!ch) return false;
    std::vector<MenuItem*> matches;
    for (MenuItem* it : enabledItems())
        if (it->mnemonic_ && detail::lowerAscii(it->mnemonic_) == ch) matches.push_back(it);
    if (matches.empty()) return false;
    if (matches.size() == 1) {
        if (!k.repeat) activateItem(*matches.front(), true);
        return true;
    }
    const auto cur = std::find(matches.begin(), matches.end(), focusedItem());
    const std::size_t next =
        cur == matches.end() ? 0 : static_cast<std::size_t>(cur - matches.begin() + 1) % matches.size();
    std::optional<Window::NavMove> nav;  // a keyboard move
    if (Window* win = window()) nav.emplace(*win);
    focusItem(*matches[next]);
    return true;
}

void Menu::pressTaken(const PointerEvent& e) { press_ = Press{e.type, e.pointerId, e.button, e.pos}; }

void Menu::takePressFrom(Menu& from, const PointerEvent& e) {
    Window* win = window();
    if (!from.press_ || !win || !isOpen()) return;
    const Press p = *from.press_;
    // `from` gets the Cancel, which forgets its press.
    if (win->moveCapture(*this, e)) press_ = p;
}

bool Menu::pressEvent(const PointerEvent& local) {
    if (local.action == PointerAction::Cancel) {
        press_.reset();
        return true;
    }
    // The press is tracked in window units (pressTaken's origin, the hit-test, the hand-over to
    // another title): handleEvent gave it in this menu's frame.
    PointerEvent e = local;
    e.pos = mapToWindow(local.pos);
    if (!press_->moved) {
        const Vec2 d = e.pos - press_->origin;
        press_->moved = d.x * d.x + d.y * d.y > kDragThreshold * kDragThreshold;
    }
    if (e.action != PointerAction::Move && e.action != PointerAction::Up) return true;  // a chord, Leave
    if (e.action == PointerAction::Up) {
        if (e.button != press_->button) return true;
        const bool moved = press_->moved;
        press_.reset();
        if (!moved) return true;  // a click: the menu stays open
    }
    Window* win = window();
    if (!win || !isOpen()) return true;
    Widget* hit = win->hitTest(e.pos, e.type);
    auto* it = dynamic_cast<MenuItem*>(hit);
    if (it && (!it->enabled() || !inChainOf(it, *this))) it = nullptr;
    if (e.action == PointerAction::Up) {
        // Over an enabled item of the chain; elsewhere (a title, a disabled item, a separator,
        // outside) the menu stays open.
        if (it)
            if (Menu* m = it->menu()) m->activateItem(*it, false);
        return true;
    }
    if (it) {
        if (Menu* m = it->menu()) m->hoverItem(*it);
        return true;
    }
    // Another title of this menu's bar: switch menus, the press moving along.
    if (auto* t = dynamic_cast<MenuBarItem*>(hit); t && barTitle_ && t != barTitle_ && t->bar() &&
                                                   t->bar() == barTitle_->bar() && t->enabled())
        t->bar()->openMenu(*t, false, &e);
    return true;
}

bool Menu::handleEvent(const Event& e) {
    if (auto* p = std::get_if<PointerEvent>(&e); p && press_ && p->type == press_->type && p->pointerId == press_->id) {
        // The press this menu holds (a Cancel arrives after the capture moved on).
        if (holdsCapture(*p) || p->action == PointerAction::Cancel) return pressEvent(*p);
        press_.reset();  // the capture was dropped (the menu was hidden): it is over
    }
    if (!isOpen()) return Popup::handleEvent(e);
    MenuItem* cur = focusedItem();
    // Sideways and activation, shared by the keys and the D-pad. A key opens the submenu that stands
    // where it points, at this menu's end; or closes this one, pointing back to the item it opened from,
    // whose menu may read the other way. navigateOut tells the way the key points.
    auto sideways = [&](bool right) {
        const Menu* parent = dynamic_cast<const Menu*>(owner());
        if (cur && cur->submenu_ && right != detail::rtl(*this)) openSubmenu(*cur, FocusOnOpen::FirstItem, true);
        else if (parent && right == detail::rtl(anchor() ? *anchor() : *this)) close();  // back to the parent item
        else chainRoot()->navigateOut.emit(right ? NavDirection::Right : NavDirection::Left);
        return true;
    };
    auto enter = [&](bool repeat) {
        if (cur && !repeat) activateItem(*cur, true);
        return cur != nullptr;
    };
    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        if (!g->down) return false;
        switch (g->button) {
        case GamepadButton::DPadLeft: return sideways(false);
        case GamepadButton::DPadRight: return sideways(true);
        case GamepadButton::A: return enter(g->repeat);
        // The Menu itself has focus (an item handles these itself).
        case GamepadButton::DPadDown: navigate(nullptr, 1, 0, 0); return true;
        case GamepadButton::DPadUp: navigate(nullptr, -1, 0, 0); return true;
        default: return false;
        }
    }
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down) return false;
    switch (k->key) {
    case Key::Left: return sideways(false);
    case Key::Right: return sideways(true);
    case Key::Enter:
    case Key::Space: return enter(k->repeat);
    case Key::Tab:
        chainRoot()->close();  // focus returns, then the built-in Tab moves on from there
        return false;
    // The Menu itself has focus (an item handles these itself).
    case Key::Down: navigate(nullptr, 1, 0, 0); return true;
    case Key::Up: navigate(nullptr, -1, 0, 0); return true;
    case Key::Home: navigate(nullptr, 0, -1, 0); return true;
    case Key::End: navigate(nullptr, 0, 1, 0); return true;
    case Key::PageUp: navigate(nullptr, 0, 0, -1); return true;
    case Key::PageDown: navigate(nullptr, 0, 0, 1); return true;
    default: return mnemonicKey(*k);
    }
}

void Menu::describeAccessibility(AccessInfo& out) const {
    Popup::describeAccessibility(out);
    out.actions.remove(AccessAction::Activate);  // activate() does nothing
    if (!out.name.empty()) return;
    // Named by what opened it: its menu bar title, or the item it is the submenu of.
    if (barTitle_) {
        out.name = barTitle_->text();
    } else if (const auto* parent = dynamic_cast<const Menu*>(owner()); parent && parent->list_) {
        for (const auto& c : parent->list_->children())
            if (const auto* it = dynamic_cast<const MenuItem*>(c.get()); it && it->submenu() == this) out.name = it->text();
    }
    if (out.name.empty()) out.name = detail::stringsOf(*this).get(StringId::MenuName);
}

void Menu::openChanged() {
    if (barTitle_) barTitle_->syncChecked();
}

void Menu::setReturnFocus(Widget* w) {
    returnFocus_ = w;
    focusAtOpen_ = w ? w->serial() : 0;  // it had the focus before this menu, or its bar's titles
    returnGone_.disconnect();
    if (w)
        returnGone_ = w->destroyed.connect([this] {
            returnFocus_ = nullptr;
            returnGone_.disconnect();
        });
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
            std::exchange(it->submenu_, nullptr)->remove(Transition::Immediate);
        }
    }
}

}  // namespace wb
