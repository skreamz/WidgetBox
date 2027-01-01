// Toolbar, ToolButton and ToolbarOverflow: command buttons in a row that hides what does not
// fit behind an overflow menu, or wraps; one Tab stop with roving arrow keys.
#include "widgetbox/toolbar.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "command_window.hpp"
#include "icon_paint.hpp"
#include "layout_detail.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {

constexpr float kTextGap = 4;  // between the icon and the text

float clean(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

bool appleOf(const Widget& w) {
    const Context* c = w.context();
    return c && c->appleModifiers();
}

}  // namespace

// ToolButton.

ToolButton::ToolButton(Command& c) : command_(&c) {
    changedConn_ = c.changed.connect([this] { syncCommand(); });
    removedConn_ = c.removed.connect([this] { commandRemoved(); });
    syncCommand();
}

void ToolButton::syncCommand() {
    Command* c = command_;
    if (!c) return;
    if (std::string t = c->plainLabel(); t != text_) {
        text_ = std::move(t);
        invalidateLayout();
    }
    if (icon_ != c->icon()) {
        icon_ = c->icon();
        invalidateLayout();
    }
    setEnabled(c->enabled());
    setCheckedState(c->checkable() && c->checked());
    refreshTooltip();
    invalidatePaint();
}

// Keeps the last text, icon and tooltip.
void ToolButton::commandRemoved() {
    command_ = nullptr;
    changedConn_.disconnect();
    removedConn_.disconnect();
    setEnabled(false);
    invalidateLayout();  // a toolbar's overflow button may no longer be needed
}

void ToolButton::refreshTooltip() {
    if (!command_ || detail::OwnText::isAppSet(*this, detail::OwnText::Tooltip)) return;
    const Strings& strings = detail::stringsOf(*this);
    tooltipApple_ = appleOf(*this);
    detail::noteTable(tooltipFrom_, *this);
    std::string t = command_->plainLabel();
    if (const auto& s = command_->shortcut())
        t = strings.format(StringId::ToolbarTip, {{"name", t}, {"shortcut", s->text(tooltipApple_, strings)}});
    detail::OwnText::tooltip(*this, std::move(t));
}

bool ToolButton::tooltipOutdated() const {
    return command_ && !detail::OwnText::isAppSet(*this, detail::OwnText::Tooltip) &&
           (appleOf(*this) != tooltipApple_ || detail::textOutdated(tooltipFrom_, *this));
}

void ToolButton::stringsChanged() { refreshTooltip(); }

ToolButton& ToolButton::setTooltip(std::string text) {
    Widget::setTooltip(std::move(text));
    return *this;
}

ToolButton& ToolButton::setTooltip(RichText text) {
    Widget::setTooltip(std::move(text));
    return *this;
}

ToolButton& ToolButton::setShowText(bool on) {
    if (showText_ == on) return *this;
    showText_ = on;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

Size ToolButton::iconSize() const {
    if (!icon_) return {0, 0};
    return {clean(icon_->size.w), clean(icon_->size.h)};
}

bool ToolButton::textShown() const { return !icon_ || showText_; }

Size ToolButton::measure(Size) {
    const Insets pad = style().padding;
    Size s = iconSize();
    if (textShown() && !text_.empty()) {
        const Size t = detail::measureText(*this, text_, {});
        if (icon_) s.w += kTextGap;
        s.w += t.w;
        s.h = std::max(s.h, t.h);
    }
    return {s.w + pad.left + pad.right, s.h + pad.top + pad.bottom};
}

// The tooltip's shortcut text depends on the context's appleModifiers(), which has no change
// signal, and both it and the strings are unknown while the button is built: a layout that finds
// one changed rebuilds the tooltip right after the layout (arrange runs no code that could change the tree).
void ToolButton::arrange(Rect r) {
    Widget::arrange(r);
    if (tooltipOutdated()) requestAfterLayout();
}

void ToolButton::afterLayout() {
    if (tooltipOutdated()) refreshTooltip();
}

void ToolButton::activate() {
    Command* c = command_;
    if (!c || !enabled()) return;
    std::optional<Context::DispatchGuard> guard;
    if (Context* ctx = context()) guard.emplace(*ctx);
    // The updater may remove the command (or this button): keep it alive through trigger().
    const std::shared_ptr<Command> keep = c->shared_from_this();
    const detail::CommandWindowScope from(context(), window());
    c->update();
    if (command_ != c) return;  // removed by the updater
    c->trigger();
}

void ToolButton::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = text_;
    if (command_ && command_->checkable()) out.states.checkable = true;
}

void ToolButton::paintContent(Painter& p) {
    const Style& st = style();
    // Worked out left to right, and each part reflected.
    const Rect content = bounds().inset(st.padding);
    const auto placed = [&, turn = detail::rtl(*this)](Rect r) { return detail::mirrorIf(turn, bounds(), r); };
    const Size is = iconSize();
    const bool text = textShown() && !text_.empty();
    const float textW = text ? detail::measureText(*this, text_, {}).w : 0.f;
    const float total = is.w + (icon_ && text ? kTextGap : 0.f) + textW;
    float x = content.x + std::max(0.f, (content.w - total) * 0.5f);
    if (icon_) {
        if (icon_->texture != TextureId::Invalid && is.w > 0 && is.h > 0) {
            const Rect dst = placed({x, content.y + (content.h - is.h) * 0.5f, is.w, is.h});
            detail::paintIcon(p, *this, *icon_, dst, st.foreground);
        }
        x += is.w + (text ? kTextGap : 0.f);
    }
    if (text)
        detail::paintText(p, *this, text_,
                          placed({x, content.y, std::max(0.f, content.x + content.w - x), content.h}),
                          st.foreground, {});
}

Toolbar* ToolButton::toolbar() const { return dynamic_cast<Toolbar*>(parent()); }

void ToolButton::focusChanged(bool gained) {
    if (!gained) return;
    if (Toolbar* t = toolbar()) t->makeCurrent(*this);
}

bool ToolButton::skipsTab() const {
    const Toolbar* t = toolbar();
    return t && t->tabStop() != this;
}

// ToolbarOverflow.

namespace {
constexpr float kChevronSize = 16;  // the measured content (the toolbar makes it a square)
}  // namespace

ToolbarOverflow::ToolbarOverflow(Passkey) {
    detail::OwnText::tooltip(*this, detail::englishStrings().get(StringId::ToolbarMore));
}

void ToolbarOverflow::stringsChanged() {
    detail::OwnText::tooltip(*this, detail::stringsOf(*this).get(StringId::ToolbarMore));
}

Toolbar* ToolbarOverflow::toolbar() const { return dynamic_cast<Toolbar*>(parent()); }

Size ToolbarOverflow::measure(Size) {
    const Insets pad = style().padding;
    return {kChevronSize + pad.left + pad.right, kChevronSize + pad.top + pad.bottom};
}

bool ToolbarOverflow::handleEvent(const Event& e) {
    Toolbar* t = toolbar();
    if (!t) return false;
    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        if (!g->down || g->repeat || g->button != GamepadButton::A) return false;
        t->openOverflowMenu(true);
        return true;
    }
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down || k->mods.ctrl || k->mods.alt || k->mods.super || k->mods.shift) return false;
    const Key open = t->orientation() == Orientation::Horizontal ? Key::Down : Key::Right;
    const Key pressed = detail::sided(k->key, detail::rtl(*this));  // a vertical bar's menu opens to the end
    if (pressed != Key::Enter && pressed != Key::Space && pressed != open) return false;
    if (!k->repeat) t->openOverflowMenu(true);
    return true;
}

void ToolbarOverflow::activate() {
    if (Toolbar* t = toolbar()) t->openOverflowMenu(false);
}

void ToolbarOverflow::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = tooltip();
    if (out.description == out.name) out.description.clear();
    const Toolbar* t = toolbar();
    const Menu* m = t ? t->overflowMenu() : nullptr;
    out.states.expandable = true;
    out.states.expanded = m && m->isOpen();
}

bool ToolbarOverflow::skipsTab() const {
    const Toolbar* t = toolbar();
    return t && t->tabStop() != this;
}

// Two arrowheads pointing along the toolbar (to the end, or down when vertical).
void ToolbarOverflow::paintContent(Painter& p) {
    const Toolbar* t = toolbar();
    const bool vertical = t && t->orientation() == Orientation::Vertical;
    const Vec2 c = bounds().center();
    const Style& s = style();
    const Color col = s.foreground;
    // The chevrons are the widget's own mark, over the square around them.
    const Rect shape = vertical ? Rect{c.x - 4, c.y - 5, 8, 10} : Rect{c.x - 5, c.y - 4, 10, 8};
    const auto heads = [&] {
        for (const float o : {-3.f, 3.f}) {
            if (vertical) {
                const Vec2 pts[] = {{c.x - 4, c.y + o - 2}, {c.x, c.y + o + 2}, {c.x + 4, c.y + o - 2}};
                p.strokePolyline(pts, 1.5f, col);
            } else {
                const Vec2 pts[] = {{c.x + o - 2, c.y - 4}, {c.x + o + 2, c.y}, {c.x + o - 2, c.y + 4}};
                p.strokePolyline(pts, 1.5f, col);
            }
        }
    };
    if (vertical) detail::paintMark(p, *this, 0, detail::markBox(shape), s, heads);
    else detail::paintEndArrow(p, *this, 0, detail::markBox(shape), s, heads);
}

// Toolbar.

struct Toolbar::Placed {
    Widget* w;
    Size size;
    float main;       // the offset along the line from the inner start
    std::size_t line;
};

// Runs inside Widget::teardown's dispatch scope, so the removal is deferred.
Toolbar::~Toolbar() {
    menuFill_.disconnect();
    if (!menu_) return;
    menuGone_.disconnect();
    std::exchange(menu_, nullptr)->remove(Transition::Immediate);
}

ToolButton& Toolbar::addCommand(Command& c) { return add<ToolButton>(c); }

Separator& Toolbar::addSeparator() {
    return add<Separator>(orientation_ == Orientation::Horizontal ? Orientation::Vertical : Orientation::Horizontal);
}

Toolbar& Toolbar::setSpacing(float s) {
    s = clean(s);
    if (s == spacing_) return *this;
    spacing_ = s;
    invalidateLayout();
    return *this;
}

Toolbar& Toolbar::setWrap(bool on) {
    if (wrap_ == on) return *this;
    wrap_ = on;
    invalidateLayout();
    return *this;
}

void Toolbar::flow(float innerMain, float cross, std::vector<Placed>& out, std::vector<float>& lines) {
    const bool horizontal = orientation_ == Orientation::Horizontal;
    constexpr float inf = std::numeric_limits<float>::infinity();
    const Size avail = horizontal ? Size{inf, cross} : Size{cross, inf};
    const bool wraps = wrap_ && std::isfinite(innerMain);
    float pos = 0;
    bool lineEmpty = true;
    lines.clear();
    for (const auto& c : children()) {
        if (!c->visible() || c.get() == overflow_) continue;  // the overflow button is placed apart
        const Size s = detail::preferredSize(*c, avail);
        const float m = horizontal ? s.w : s.h;
        const float x = horizontal ? s.h : s.w;
        if (wraps && !lineEmpty && pos + spacing_ + m > innerMain) {
            lineEmpty = true;
            pos = 0;
        }
        if (lineEmpty) {
            lines.push_back(0);
            lineEmpty = false;
        } else {
            pos += spacing_;
        }
        out.push_back({c.get(), s, pos, lines.size() - 1});
        pos += m;
        lines.back() = std::max(lines.back(), x);
    }
}

Size Toolbar::measure(Size available) {
    const Insets pad = style().padding;
    const bool horizontal = orientation_ == Orientation::Horizontal;
    const float innerMain = horizontal ? available.w - pad.left - pad.right : available.h - pad.top - pad.bottom;
    const float innerCross = horizontal ? available.h - pad.top - pad.bottom : available.w - pad.left - pad.right;
    std::vector<Placed> placed;
    std::vector<float> lines;
    flow(innerMain, innerCross, placed, lines);
    float main = 0, cross = 0;
    for (const Placed& p : placed) main = std::max(main, p.main + (horizontal ? p.size.w : p.size.h));
    for (std::size_t i = 0; i < lines.size(); ++i) cross += lines[i] + (i ? spacing_ : 0.f);
    const Size inner = horizontal ? Size{main, cross} : Size{cross, main};
    return {inner.w + pad.left + pad.right, inner.h + pad.top + pad.bottom};
}

// Runs no user code: the overflow button is created, shown, hidden and moved last by
// afterLayout(), which this asks for when the need changed.
void Toolbar::arrange(Rect r) {
    Widget::arrange(r);
    // Worked out left to right; each child's box is reflected in the toolbar's as it is given.
    const bool right = detail::rtl(*this);
    const auto give = [&](Widget& w, Rect box) { w.arrangeCached(detail::mirrorIf(right, r, box)); };
    const Rect inner = r.inset(style().padding);
    const bool horizontal = orientation_ == Orientation::Horizontal;
    const float innerMain = horizontal ? inner.w : inner.h;
    std::vector<Placed> placed;
    std::vector<float> lines;
    flow(innerMain, horizontal ? inner.h : inner.w, placed, lines);
    // Where each line starts across the toolbar.
    std::vector<float> starts(lines.size());
    float at = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        starts[i] = at;
        at += lines[i] + spacing_;
    }
    // Without wrap, items past the end make room for the overflow button: a square of the
    // line's cross size at the end of the line.
    bool overflows = false;
    if (!wrap_ && !placed.empty()) {
        float end = 0;
        for (const Placed& p : placed) end = std::max(end, p.main + (horizontal ? p.size.w : p.size.h));
        overflows = end > innerMain;
    }
    const float square = lines.empty() ? 0.f : lines.front();
    const Rect empty = horizontal ? Rect{inner.x + std::max(0.f, innerMain), inner.y, 0, 0}
                                  : Rect{inner.x, inner.y + std::max(0.f, innerMain), 0, 0};
    // The items hidden when the shown ones must end by `limit`: from the first one that does
    // not, every later one.
    auto hide = [&](float limit) {
        overflowItems_.clear();
        bool hiding = false;
        for (const Placed& p : placed) {
            hiding = hiding || p.main + (horizontal ? p.size.w : p.size.h) > limit;
            if (hiding) overflowItems_.push_back(p.w);
        }
    };
    // The button shows only when a hidden item gives its menu an entry; otherwise the items
    // that do not fit are hidden without it.
    bool needed = false;
    if (overflows) {
        hide(innerMain - square - spacing_);
        needed = std::any_of(overflowItems_.begin(), overflowItems_.end(), [](Widget* w) {
            auto* b = dynamic_cast<ToolButton*>(w);
            return b && b->command();
        });
        if (!needed) hide(innerMain);
    } else {
        overflowItems_.clear();
    }
    for (const Placed& p : placed) {
        if (hiddenForRoom(*p.w)) {
            give(*p.w, empty);
            continue;
        }
        const float m = horizontal ? p.size.w : p.size.h;
        const float x = lines[p.line];
        const Rect rc = horizontal ? Rect{inner.x + p.main, inner.y + starts[p.line], m, x}
                                   : Rect{inner.x + starts[p.line], inner.y + p.main, x, m};
        give(*p.w, rc);
    }
    const bool shown = overflow_ && overflow_->visible();
    if (shown) {
        const float main = innerMain - square;
        if (needed)
            give(*overflow_, horizontal ? Rect{inner.x + main, inner.y, square, square}
                                        : Rect{inner.x, inner.y + main, square, square});
        else
            give(*overflow_, empty);  // until afterLayout() hides it
    }
    const bool last = overflow_ && !children().empty() && children().back().get() == overflow_;
    if (needed != shown || (needed && !last) || (needed && overflowFocusHidden())) requestAfterLayout();
    overflowNeeded_ = needed;
    // Right to left the button hangs from the window's right edge: an open menu beside it goes along.
    if (!horizontal && needed && shown && menu_ && menu_->isOpen() &&
        (right != fromRight_ || (right && besideOverflow() != menuAt_))) {
        menuStale_ = true;
        requestAfterLayout();
    }
    fromRight_ = right;
}

void Toolbar::afterLayout() {
    if (std::exchange(menuStale_, false) && overflow_ && menu_ && menu_->isOpen()) {
        menuAt_ = besideOverflow();
        menu_->movePoint(menuAt_);
    }
    if (!overflowNeeded_) {
        if (!overflow_ || !overflow_->visible()) return;
        ToolbarOverflow* more = overflow_;
        // A focused button hands focus to the last shown item (else the first item) before it
        // hides, so a keyboard user keeps focus in the toolbar.
        if (more->hasFocus()) {
            Widget* target = nullptr;
            Widget* first = nullptr;
            for (const auto& c : children()) {
                Widget* w = c.get();
                if (w == more || !w->visible() || !w->enabled() || !w->isFocusable() || removalPendingFor(*w)) continue;
                if (!first) first = w;
                if (!hiddenForRoom(*w)) target = w;
            }
            if (!target) target = first;
            if (target) target->focus();  // user code: `more` stays alive (dispatch scope)
        }
        if (overflow_ == more && more->visible() && !overflowNeeded_) more->setVisible(false, Transition::Immediate);
        return;
    }
    if (removalPendingFor(*this)) return;
    if (!overflow_) {
        overflow_ = &add<ToolbarOverflow>(ToolbarOverflow::Passkey{});
        overflow_->stringsChanged();  // in the Context's language from the start
        overflowGone_ = overflow_->destroyed.connect([this] {
            overflow_ = nullptr;
            overflowGone_.disconnect();
        });
    }
    ToolbarOverflow* more = overflow_;
    if (removalPendingFor(*more)) return;
    if (children().back().get() != more) more->moveTo(*this);  // kept last: the arrows reach it last
    if (!more->visible()) more->setVisible(true, Transition::Immediate);
    // A hidden item holding focus hands it to the button, so the keys do not go to an item
    // that is not shown.
    if (overflow_ == more && overflowFocusHidden()) more->focus();
}

bool Toolbar::overflowFocusHidden() const {
    const Window* win = window();
    const Widget* f = win ? win->focusedWidget() : nullptr;
    while (f && f->parent() != this) f = f->parent();
    return f && hiddenForRoom(*f);
}

bool Toolbar::hiddenForRoom(const Widget& w) const {
    return std::find(overflowItems_.begin(), overflowItems_.end(), &w) != overflowItems_.end();
}

void Toolbar::openOverflowMenu(bool fromKeyboard) {
    Window* win = window();
    ToolbarOverflow* more = overflow_;
    if (!win || !more || !more->visible() || removalPendingFor(*this)) return;
    // Nothing to list (the hidden commands were removed since the layout): no empty menu.
    bool any = false;
    for (const auto& c : children())
        if (auto* b = dynamic_cast<ToolButton*>(c.get()); b && b->command() && hiddenForRoom(*b)) any = true;
    if (!any) return;
    // The handlers below (aboutToOpen, focus) may remove this toolbar: the removal waits.
    Context::DispatchGuard guard(*context());
    if (!menu_) {
        menu_ = &win->overlay().add<Menu>();
        menuGone_ = menu_->destroyed.connect([this] {
            menu_ = nullptr;
            menuGone_.disconnect();
            menuFill_.disconnect();
        });
        menuFill_ = menu_->aboutToOpen.connect([this](Widget&, Vec2) { fillOverflowMenu(); });
    }
    if (orientation_ == Orientation::Horizontal) {
        menu_->showBelow(*more, fromKeyboard);
    } else {
        menuAt_ = besideOverflow();
        menu_->showAt(*more, menuAt_, fromKeyboard);
    }
}

Vec2 Toolbar::besideOverflow() const {
    const Rect b = overflow_->bounds();
    return overflow_->mapToWindow({detail::rtl(*overflow_) ? b.x : b.x + b.w, b.y});
}

// The hidden ToolButtons' commands, in order. Read through children(), so a stale entry of
// overflowItems_ (removed since the last layout) is never dereferenced.
void Toolbar::fillOverflowMenu() {
    if (!menu_) return;
    menu_->clear();
    for (const auto& c : children()) {
        auto* b = dynamic_cast<ToolButton*>(c.get());
        if (b && b->command() && hiddenForRoom(*b) && !removalPendingFor(*b)) menu_->addCommand(*b->command());
    }
}

// moveTo closed the menu (anchored on the button) before the move, so it moves closed.
void Toolbar::windowChanged(Window* /*old*/) {
    Window* win = window();
    if (!menu_ || !win || menu_->window() == win) return;
    if (!menu_->moveTo(win->overlay())) {  // the menu is being removed: forget it
        menuGone_.disconnect();
        menuFill_.disconnect();
        std::exchange(menu_, nullptr)->remove(Transition::Immediate);
    }
}

const Widget* Toolbar::tabStop() const {
    const ToolButton* first = nullptr;
    for (const auto& c : children()) {
        auto* b = dynamic_cast<const ToolButton*>(c.get());
        if (!b || !b->visible() || !b->enabled() || removalPendingFor(*b) || hiddenForRoom(*b)) continue;
        if (b->current_) return b;
        if (!first) first = b;
    }
    if (first) return first;
    if (overflow_ && overflow_->visible() && overflow_->enabled() && !removalPendingFor(*overflow_)) return overflow_;
    return nullptr;
}

void Toolbar::makeCurrent(const ToolButton& b) {
    for (const auto& c : children())
        if (auto* t = dynamic_cast<ToolButton*>(c.get())) t->current_ = t == &b;
}

bool Toolbar::handleEvent(const Event& e) {
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down || k->mods.ctrl || k->mods.alt || k->mods.super || k->mods.shift) return false;
    const bool horizontal = orientation_ == Orientation::Horizontal;
    const Key pressed = detail::sided(k->key, detail::rtl(*this));
    int step = 0;
    if (pressed == (horizontal ? Key::Left : Key::Up)) step = -1;
    else if (pressed == (horizontal ? Key::Right : Key::Down)) step = 1;
    else return false;
    Window* win = window();
    // The child the focus is in.
    const Widget* from = win ? win->focusedWidget() : nullptr;
    while (from && from->parent() != this) from = from->parent();
    if (!from) return false;
    // The focusable children, and where `from` sits among them.
    std::vector<Widget*> items;
    std::size_t at = 0;
    bool fromIsItem = false;
    for (const auto& c : children()) {
        const bool usable = c->visible() && c->enabled() && c->isFocusable() && !removalPendingFor(*c) &&
                            !c->visibleBounds().empty();
        if (c.get() == from) {
            at = items.size();
            fromIsItem = usable;
        }
        if (usable) items.push_back(c.get());
    }
    const std::size_t n = items.size();
    if (n == 0 || (n == 1 && fromIsItem)) return false;
    // From an item, step past it; from another child, the next item is the one at `at`.
    std::size_t i;
    if (step > 0) i = fromIsItem ? (at + 1) % n : at % n;
    else i = (at + n - 1) % n;
    Widget* target = items[i];
    std::optional<Context::DispatchGuard> guard;
    if (Context* ctx = context()) guard.emplace(*ctx);
    const bool moved = !target->hasFocus();
    target->focus();
    if (!target->hasFocus()) return false;
    detail::scrollIntoViewInstant(*target);
    // A keyboard move (target stays alive under the guard; nothing is used after).
    if (Context* ctx = context(); ctx && moved) ctx->emitFeedback(UiFeedback::FocusMove, target);
    return true;
}

Rect Toolbar::childClipRect() const {
    const Rect b = bounds();
    const Insets pad = style().padding;
    if (orientation_ == Orientation::Horizontal)
        return detail::mirrorIf(detail::rtl(*this), b,
                                {b.x, b.y, std::max(0.f, b.w - std::max(0.f, pad.right)), b.h});
    return {b.x, b.y, b.w, std::max(0.f, b.h - std::max(0.f, pad.bottom))};
}

}  // namespace wb
