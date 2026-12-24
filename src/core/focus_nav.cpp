// Focus neighbours, focus groups and focus memory: the Widget setters, Widget::enterFocus, and
// the Window helpers and searches that Window::navigateSpatial (focus.cpp) runs.
#include "focus_nav.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <utility>

#include "tree_detail.hpp"
#include "widgetbox/context.hpp"
#include "layout_detail.hpp"

namespace wb {

namespace detail {

namespace {
// Widgets whose FocusNav holds a player scope (relaxed: only an early-out).
std::atomic<int> gPlayerScopes{0};
}  // namespace

bool anyPlayerScopes() noexcept { return gPlayerScopes.load(std::memory_order_relaxed) > 0; }

FocusNav::~FocusNav() {
    remember(nullptr);
    if (playerScope) gPlayerScopes.fetch_sub(1, std::memory_order_relaxed);
}

void FocusNavDeleter::operator()(FocusNav* n) const noexcept { delete n; }

void FocusNav::remember(Widget* w) noexcept {
    if (memory == w) return;
    if (memory) {
        if (memPrev) memPrev->memNext = memNext;
        else memory->rememberedBy_ = memNext;
        if (memNext) memNext->memPrev = memPrev;
        memPrev = memNext = nullptr;
    }
    memory = w;
    if (w) {
        memNext = w->rememberedBy_;
        if (memNext) memNext->memPrev = this;
        w->rememberedBy_ = this;
    }
}

void FocusNav::forgetRemembered(Widget& w) noexcept {
    while (FocusNav* n = w.rememberedBy_) n->remember(nullptr);
}

NavDirection navDirectionOf(Vec2 dir) {
    if (dir.x < 0) return NavDirection::Left;
    if (dir.x > 0) return NavDirection::Right;
    if (dir.y < 0) return NavDirection::Up;
    return NavDirection::Down;
}

Widget* innermostFocusGroup(Widget* w) {
    for (; w; w = w->parent())
        if (w->focusGroup()) return w;
    return nullptr;
}

namespace {

Vec2 centreOf(const Widget& w) { return w.mapRectToWindow(w.bounds()).center(); }

// The candidates of a search: in focus order (already drawn ones only), inside group (null:
// all), not from.
template <class F>
void forEachCandidate(const std::vector<Widget*>& list, const Widget& from, const Widget* group, F&& f) {
    for (Widget* c : list) {
        if (c == &from) continue;
        if (group && !within(c, *group)) continue;
        f(*c);
    }
}

}  // namespace

Widget* coneWinner(const std::vector<Widget*>& list, const Widget& from, const Widget* group, Vec2 dir) {
    const Vec2 origin = centreOf(from);
    Widget* best = nullptr;
    float bestScore = 0;
    forEachCandidate(list, from, group, [&](Widget& c) {
        const Vec2 to = centreOf(c);
        const float dx = to.x - origin.x, dy = to.y - origin.y;
        const float primary = dx * dir.x + dy * dir.y;
        const float perp = std::abs(dx * dir.y - dy * dir.x);
        if (!(primary > 0) || perp > primary) return;
        const float score = primary + 2 * perp;
        if (!best || score < bestScore) {
            best = &c;
            bestScore = score;
        }
    });
    return best;
}

Widget* wrapWinner(const std::vector<Widget*>& list, const Widget& from, const Widget& group, Vec2 dir) {
    const Rect fromRect = from.mapRectToWindow(from.bounds());
    const Vec2 origin = fromRect.center();
    const bool horizontal = dir.x != 0;
    // The band across dir: a horizontal move keeps the row (vertical extent), a vertical one the
    // column.
    const float bandLo = horizontal ? fromRect.y : fromRect.x;
    const float bandHi = horizontal ? fromRect.y + fromRect.h : fromRect.x + fromRect.w;
    Widget* farthest = nullptr;
    float farPrimary = 0, farPerp = 0;
    Widget* nearest = nullptr;
    float nearestScore = 0;
    forEachCandidate(list, from, &group, [&](Widget& c) {
        const Rect r = c.mapRectToWindow(c.bounds());
        const Vec2 to = r.center();
        const float dx = to.x - origin.x, dy = to.y - origin.y;
        const float primary = dx * dir.x + dy * dir.y;
        const float perp = std::abs(dx * dir.y - dy * dir.x);
        const float score = primary + 2 * perp;
        if (!nearest || score < nearestScore) {
            nearest = &c;
            nearestScore = score;
        }
        const float lo = horizontal ? r.y : r.x;
        const float hi = horizontal ? r.y + r.h : r.x + r.w;
        if (!(std::min(hi, bandHi) - std::max(lo, bandLo) > 0)) return;
        if (!farthest || primary < farPrimary || (primary == farPrimary && perp < farPerp)) {
            farthest = &c;
            farPrimary = primary;
            farPerp = perp;
        }
    });
    return farthest ? farthest : nearest;
}

}  // namespace detail

Widget& Widget::setFocusNeighbor(NavDirection d, Widget* target) {
    if (!target && !focusNav_) return *this;  // nothing to clear: stay unallocated
    if (!focusNav_) focusNav_.reset(new detail::FocusNav);
    detail::FocusNav::Link& link = focusNav_->links[static_cast<std::size_t>(d)];
    link.blocked = false;
    if (link.target == target) return *this;
    link.gone.disconnect();
    link.target = target;
    if (target) {
        link.gone = target->destroyed.connect([&link] {
            link.target = nullptr;
            link.gone.disconnect();
        });
    }
    return *this;
}

Widget& Widget::blockFocus(NavDirection d) {
    if (!focusNav_) focusNav_.reset(new detail::FocusNav);
    detail::FocusNav::Link& link = focusNav_->links[static_cast<std::size_t>(d)];
    link.gone.disconnect();
    link.target = nullptr;
    link.blocked = true;
    return *this;
}

Widget& Widget::setFocusGroup(std::optional<FocusGroup> g) {
    if (!g && !focusNav_) return *this;
    if (!focusNav_) focusNav_.reset(new detail::FocusNav);
    detail::FocusNav& nav = *focusNav_;
    nav.group = g;
    if (!g || !g->remember) nav.remember(nullptr);
    return *this;
}

Widget& Widget::setPlayerScope(std::optional<int> player) {
    if (player && *player < 0) player.reset();
    if (playerScope() == player) return *this;
    if (!focusNav_) focusNav_.reset(new detail::FocusNav);
    if (player.has_value() != focusNav_->playerScope.has_value())
        detail::gPlayerScopes.fetch_add(player ? 1 : -1, std::memory_order_relaxed);
    focusNav_->playerScope = player;
    if (window_) {
        window_->scopesDirty_ = true;
        window_->prunePlayerFocus();
    }
    return *this;
}

std::optional<int> Widget::playerScope() const { return focusNav_ ? focusNav_->playerScope : std::nullopt; }

const FocusGroup* Widget::focusGroup() const {
    return focusNav_ && focusNav_->group ? &*focusNav_->group : nullptr;
}

bool Widget::enterFocus() {
    Window* const win = window_;
    if (!win) return false;
    // Focus handlers may remove widgets (this one included): removals wait for this call.
    Context::DispatchGuard guard(win->context());
    auto inside = [&] { return window_ == win && detail::within(win->focusedWidget(), *this); };
    if (win->navEligible(*this)) {
        focus();
        if (inside()) return true;
    }
    if (focusNav_ && focusNav_->group && focusNav_->group->remember) {
        Widget* m = focusNav_->memory;
        if (m && m != this && detail::within(m, *this) && win->navEligible(*m)) {
            m->focus();
            if (inside()) return true;
        }
    }
    if (window_ != win) return false;
    win->focusFirstIn(*this);
    return inside();
}

bool Window::navEligible(const Widget& w) const {
    if (w.window_ != this || kind_ == WindowKind::Preview) return false;
    if (!w.isFocusable() || !w.drawn()) return false;
    for (const Widget* x = &w; x; x = x->parent_)
        if (!x->visible_ || !x->enabled_ || x->dying_ || x->inputExcluded_) return false;
    if (ctx_->removalPending(w)) return false;
    // As focusOrder(): the modal itself is never a navigation target.
    return &w != modal() && inModalRegion(w);
}

bool Window::followNeighbor(Widget& from, NavDirection d) {
    if (!from.focusNav_) return false;
    const detail::FocusNav::Link& link = from.focusNav_->links[static_cast<std::size_t>(d)];
    if (link.blocked) return true;
    Widget* t = link.target;
    if (!t || t == focused_ || t->window_ != this) return false;
    Widget* const before = focused_;
    if (t->enterFocus()) {
        if (focused_) detail::scrollIntoViewInstant(*focused_);
        return true;
    }
    // A focus handler moved focus elsewhere: the move is spent.
    return focused_ != before;
}

void Window::focusNavWinner(Widget& to, const Widget* group) {
    // Ruling R4: a D-pad move lands on the nearest widget in the pressed direction, unless it
    // enters a remembering group (strictly inside `group`, focus not already in it) that holds an
    // eligible remembered widget: then that widget. The outermost such group wins.
    Widget* remembered = nullptr;
    for (Widget* x = to.parent_; x && x != group; x = x->parent_) {
        const detail::FocusNav* nav = x->focusNav_.get();
        if (!nav || !nav->group || !nav->group->remember || detail::within(focused_, *x)) continue;
        Widget* m = nav->memory;
        if (m && m != x && detail::within(m, *x) && navEligible(*m)) remembered = m;
    }
    focusAndReveal(remembered ? remembered : &to);
}

void Window::rememberFocus(Widget& w) {
    for (Widget* a = w.parent_; a; a = a->parent_) {
        detail::FocusNav* nav = a->focusNav_.get();
        if (nav && nav->group && nav->group->remember) nav->remember(&w);
    }
}

}  // namespace wb
