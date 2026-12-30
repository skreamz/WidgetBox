// TabView: pages under a TabBar.
#include <algorithm>
#include <cmath>

#include "mirror.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/tab_bar.hpp"

namespace wb {

namespace {

}  // namespace

TabView::TabView() {
    bar_ = &add<TabBar>();
    // Dropped when the bar leaves this view (childDetached) or dies with it: a moved bar never
    // reaches this view again.
    barSwitched_ = bar_->currentChanged.connect([this](std::optional<std::size_t> i) {
        if (i) userSwitch(*i, true);
    });
    barMoved_ = bar_->tabMoved.connect([this](std::size_t from, std::size_t to) { reorderPage(from, to); });
}

TabBar& TabView::spareBar() const {
    if (!spare_) {
        spare_ = std::make_unique<TabBar>();
        spare_->setVisible(false, Transition::Immediate);
    }
    return *spare_;
}

void TabView::reorderPage(std::size_t from, std::size_t to) {
    if (!bar_ || from >= pages_.size() || to >= pages_.size() || from == to) return;
    Widget* page = pages_[from];
    pages_.erase(pages_.begin() + static_cast<std::ptrdiff_t>(from));
    pages_.insert(pages_.begin() + static_cast<std::ptrdiff_t>(to), page);
    // pages_ is the tab order; the children follow it (a page awaiting removal stays put).
    page->moveTo(*this, 1 + to);
}

void TabView::movePage(std::size_t from, std::size_t to) {
    if (from >= pages_.size() || !bar_) return;
    to = std::min(to, pages_.size() - 1);
    if (from == to) return;
    bar_->moveTab(from, to);  // emits nothing; the current tab follows its page
    reorderPage(from, to);
}

void TabView::pageAdded(Widget& page, std::size_t index, TabInfo info, bool makeCurrent) {
    index = std::min(index, pages_.size());
    pages_.insert(pages_.begin() + static_cast<std::ptrdiff_t>(index), &page);
    if (bar_) {
        bar_->insertTab(index, std::move(info));
        if (makeCurrent) bar_->setCurrent(index);
    }
    syncPages(false);
}

bool TabView::adoptPage(Widget& page, TabInfo info, std::size_t index) {
    return adoptPageImpl(page, std::move(info), index, false);
}

bool TabView::adoptPageImpl(Widget& page, TabInfo info, std::size_t index, bool makeCurrent) {
    if (&page == bar_ || indexOfPage(page) != npos) return false;
    index = std::min(index, pages_.size());
    if (!page.moveTo(*this, 1 + index)) return false;
    // A handler run by a cross-window move may have changed this view: place it where it landed.
    pageAdded(page, std::min(index, pages_.size()), std::move(info), makeCurrent);
    return true;
}

std::size_t TabView::indexOfPage(const Widget& w) const {
    const auto it = std::find(pages_.begin(), pages_.end(), &w);
    return it == pages_.end() ? npos : static_cast<std::size_t>(it - pages_.begin());
}

TabView& TabView::setCurrent(std::size_t index) {
    if (index >= pages_.size() || !bar_) return *this;
    bar_->setCurrent(index);
    syncPages(false);
    return *this;
}

std::optional<std::size_t> TabView::current() const {
    if (!bar_) return std::nullopt;
    const std::optional<std::size_t> c = bar_->current();
    return c && *c < pages_.size() ? c : std::nullopt;
}

Widget* TabView::currentPage() const {
    const std::optional<std::size_t> c = current();
    return c ? pages_[*c] : nullptr;
}

void TabView::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (const std::optional<std::size_t> c = current(); c && out.name.empty()) out.name = bar_->tab(*c).text;
}

TabView& TabView::setPageInfo(std::size_t index, TabInfo info) {
    if (index < pages_.size() && bar_) bar_->setTab(index, std::move(info));
    return *this;
}

void TabView::syncPages(bool focusBar) {
    // Focus and blurred handlers run below: removals wait for this scope.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    Widget* const cur = currentPage();
    bool changed = false;
    if (cur && !cur->visible()) {
        cur->setVisible(true);
        changed = true;
    }
    // Focus inside a page about to hide moves first, so it never drops out of the view.
    if (Window* win = window(); win && win->focusedWidget()) {
        bool inside = false;
        for (const Widget* w = win->focusedWidget(); w && !inside; w = w->parent())
            inside = w != cur && indexOfPage(*w) != npos;
        if (inside) {
            if (focusBar || !cur || !cur->enterFocus()) {
                if (bar_) bar_->focus();
            }
        }
    }
    const std::vector<Widget*> pages = pages_;  // a focus handler may change pages_
    for (Widget* p : pages)
        if (p != currentPage() && indexOfPage(*p) != npos && p->visible()) {
            p->setVisible(false, Transition::Immediate);
            changed = true;
        }
    if (changed) invalidateLayout();
}

void TabView::userSwitch(std::size_t index, bool fromBar) {
    if (index >= pages_.size() || !bar_) return;
    // The handlers below may remove this view: the removal waits for this scope.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    Window* const win = window();
    bar_->setCurrent(index);
    syncPages(fromBar);
    if (window() != win || removalPendingFor(*this)) return;
    currentChanged.emit(current());  // last: user code
}

void TabView::childDetached(Widget& child) {
    if (&child == bar_) {
        // A bar moved or removed by user code: the view has no tabs any more, and the bar's
        // gestures no longer reach it.
        barSwitched_.disconnect();
        barMoved_.disconnect();
        bar_ = nullptr;
        return;
    }
    const std::size_t index = indexOfPage(child);
    if (index == npos) return;
    const bool wasCurrent = current() == index;
    pages_.erase(pages_.begin() + static_cast<std::ptrdiff_t>(index));
    if (bar_) bar_->removeTab(index);  // runs no user code; selects the next tab, else the previous
    if (wasCurrent) emitPending_ = true;
    // Hidden by this view while it was not current: a page moved elsewhere shows again (showing
    // runs no user code).
    if (!child.visible()) child.setVisible(true);
    invalidateLayout();
    requestAfterLayout();  // shows the new current page; currentChanged follows
}

void TabView::afterLayout() {
    syncPages(false);
    if (!std::exchange(emitPending_, false)) return;
    currentChanged.emit(current());  // last: user code
}

bool TabView::handleEvent(const Event& e) {
    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        // A shoulder bubbled from inside (the innermost TabView gets it first). Repeats never
        // occur for shoulders.
        if (!shoulders_ || !g->down || pages_.empty()) return false;
        // As they point along the tabs.
        const Widget& tabs = bar_ ? static_cast<const Widget&>(*bar_) : *this;
        const GamepadButton button = detail::sided(g->button, detail::rtl(tabs));
        if (button != GamepadButton::LeftShoulder && button != GamepadButton::RightShoulder) return false;
        const std::size_t n = pages_.size();
        const std::size_t cur = current().value_or(0);
        const std::size_t next = button == GamepadButton::RightShoulder ? (cur + 1) % n : (cur + n - 1) % n;
        if (current() != next) userSwitch(next, false);
        return true;
    }
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down || pages_.empty()) return false;
    const Modifiers& m = k->mods;
    // Physical Ctrl on every platform (Cmd+Tab is the OS app switcher).
    if (!m.ctrl || m.alt || m.super) return false;
    int step = 0;
    switch (k->key) {
    case Key::Tab: step = m.shift ? -1 : 1; break;
    case Key::PageDown: step = m.shift ? 0 : 1; break;
    case Key::PageUp: step = m.shift ? 0 : -1; break;
    default: break;
    }
    if (step == 0) return false;
    const std::size_t n = pages_.size();
    const std::size_t cur = current().value_or(0);
    const std::size_t next = step > 0 ? (cur + 1) % n : (cur + n - 1) % n;
    if (current() != next) userSwitch(next, false);
    return true;
}

Size TabView::measure(Size available) {
    const Size bar = bar_ ? bar_->measureCached(available) : Size{};
    const float barW = std::isfinite(available.w) ? std::min(bar.w, available.w) : bar.w;
    const Size rest{available.w, std::max(0.f, available.h - bar.h)};
    Size page{};
    for (Widget* p : pages_) {
        const Size s = p->measureCached(rest);
        page = {std::max(page.w, s.w), std::max(page.h, s.h)};
    }
    return {std::max(barW, page.w), bar.h + page.h};
}

void TabView::arrange(Rect r) {
    Widget::arrange(r);
    float bh = 0;
    if (bar_) {
        bh = std::min(std::max(0.f, r.h), bar_->measureCached({r.w, r.h}).h);
        bar_->arrangeCached({r.x, r.y, r.w, bh});
    }
    if (Widget* page = currentPage()) page->arrangeCached({r.x, r.y + bh, r.w, std::max(0.f, r.h - bh)});
}

}  // namespace wb
