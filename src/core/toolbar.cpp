// Toolbar and ToolButton: command buttons in a clipping or wrapping row, one Tab stop with
// roving arrow keys.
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

#include "layout_detail.hpp"
#include "widget_text.hpp"
#include "widgetbox/context.hpp"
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
}

void ToolButton::refreshTooltip() {
    // A tooltip that is not the one last built from the command was set by the user.
    if (userTooltip_ || tooltip() != autoTooltip_) {
        userTooltip_ = true;
        return;
    }
    if (!command_) return;
    tooltipApple_ = appleOf(*this);
    std::string t = command_->plainLabel();
    if (const auto& s = command_->shortcut()) t += " (" + s->text(tooltipApple_) + ")";
    autoTooltip_ = t;
    Widget::setTooltip(std::move(t));
}

ToolButton& ToolButton::setTooltip(std::string text) {
    userTooltip_ = true;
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
// signal and is unknown while the button is built: a layout that finds it changed rebuilds the
// tooltip right after the layout (arrange runs no code that could change the tree).
void ToolButton::arrange(Rect r) {
    Widget::arrange(r);
    if (!userTooltip_ && command_ && appleOf(*this) != tooltipApple_) requestAfterLayout();
}

void ToolButton::afterLayout() {
    if (command_ && appleOf(*this) != tooltipApple_) refreshTooltip();
}

void ToolButton::activate() {
    Command* c = command_;
    if (!c || !enabled()) return;
    std::optional<Context::DispatchGuard> guard;
    if (Context* ctx = context()) guard.emplace(*ctx);
    // The updater may remove the command (or this button): keep it alive through trigger().
    const std::shared_ptr<Command> keep = c->shared_from_this();
    c->update();
    if (command_ != c) return;  // removed by the updater
    c->trigger();
}

void ToolButton::paintContent(Painter& p) {
    const Style& st = style();
    const Rect content = bounds().inset(st.padding);
    const Size is = iconSize();
    const bool text = textShown() && !text_.empty();
    const float textW = text ? detail::measureText(*this, text_, {}).w : 0.f;
    const float total = is.w + (icon_ && text ? kTextGap : 0.f) + textW;
    float x = content.x + std::max(0.f, (content.w - total) * 0.5f);
    if (icon_) {
        if (icon_->texture != TextureId::Invalid && is.w > 0 && is.h > 0) {
            const Rect dst{x, content.y + (content.h - is.h) * 0.5f, is.w, is.h};
            p.image(icon_->texture, dst, icon_->uv, icon_->monochrome ? st.foreground : Color{255, 255, 255, 255});
        }
        x += is.w + (text ? kTextGap : 0.f);
    }
    if (text)
        detail::paintText(p, *this, text_, {x, content.y, std::max(0.f, content.x + content.w - x), content.h},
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

// Toolbar.

struct Toolbar::Placed {
    Widget* w;
    Size size;
    float main;       // the offset along the line from the inner start
    std::size_t line;
};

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
        if (!c->visible()) continue;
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

void Toolbar::arrange(Rect r) {
    Widget::arrange(r);
    const Rect inner = r.inset(style().padding);
    const bool horizontal = orientation_ == Orientation::Horizontal;
    std::vector<Placed> placed;
    std::vector<float> lines;
    flow(horizontal ? inner.w : inner.h, horizontal ? inner.h : inner.w, placed, lines);
    // Where each line starts across the toolbar.
    std::vector<float> starts(lines.size());
    float at = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        starts[i] = at;
        at += lines[i] + spacing_;
    }
    for (const Placed& p : placed) {
        const float m = horizontal ? p.size.w : p.size.h;
        const float x = lines[p.line];
        const Rect rc = horizontal ? Rect{inner.x + p.main, inner.y + starts[p.line], m, x}
                                   : Rect{inner.x + starts[p.line], inner.y + p.main, x, m};
        p.w->arrangeCached(rc);
    }
}

const ToolButton* Toolbar::tabStop() const {
    const ToolButton* first = nullptr;
    for (const auto& c : children()) {
        auto* b = dynamic_cast<const ToolButton*>(c.get());
        if (!b || !b->visible() || !b->enabled() || removalPendingFor(*b)) continue;
        if (b->current_) return b;
        if (!first) first = b;
    }
    return first;
}

void Toolbar::makeCurrent(const ToolButton& b) {
    for (const auto& c : children())
        if (auto* t = dynamic_cast<ToolButton*>(c.get())) t->current_ = t == &b;
}

bool Toolbar::handleEvent(const Event& e) {
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down || k->mods.ctrl || k->mods.alt || k->mods.super || k->mods.shift) return false;
    const bool horizontal = orientation_ == Orientation::Horizontal;
    int step = 0;
    if (k->key == (horizontal ? Key::Left : Key::Up)) step = -1;
    else if (k->key == (horizontal ? Key::Right : Key::Down)) step = 1;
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
        const bool usable = c->visible() && c->enabled() && c->focusable() && !removalPendingFor(*c) &&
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
    target->focus();
    if (!target->hasFocus()) return false;
    target->scrollIntoView();
    return true;
}

Rect Toolbar::childClipRect() const {
    const Rect b = bounds();
    const Insets pad = style().padding;
    if (orientation_ == Orientation::Horizontal) return {b.x, b.y, std::max(0.f, b.w - std::max(0.f, pad.right)), b.h};
    return {b.x, b.y, b.w, std::max(0.f, b.h - std::max(0.f, pad.bottom))};
}

}  // namespace wb
