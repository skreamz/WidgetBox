// TabBar: a strip of tabs (reorder, drag-out, overflow, touch, keyboard).
#include "widgetbox/tab_bar.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <optional>
#include <type_traits>
#include <utility>

#include "icon_paint.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/scroll_area.hpp"

namespace wb {

namespace {

constexpr std::array<std::string_view, 5> kParts{"tab", "close", "indicator", "overflow", "insert"};
constexpr float kCloseSize = 16;     // the close button's square
constexpr float kGap = 4;            // between the icon, the text and the close button
constexpr float kOverflowWidth = 24; // the chevron at the end of an overflowing strip
constexpr float kIndicatorH = 2;     // the current tab's bar
constexpr float kInsertW = 2;        // the insert caret
constexpr float kStroke = 1.5f;

float positiveOr0(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

// A menu label showing `text` literally ('&' marks a mnemonic in menus).
std::string menuLabel(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        out += c;
        if (c == '&') out += '&';
    }
    return out;
}

}  // namespace

TabBar::TabBar() = default;

// Runs inside Widget::teardown's dispatch scope, so the removal is deferred.
TabBar::~TabBar() {
    stopAutoScroll();
    life_.reset();
    menuFill_.disconnect();
    if (!menu_) return;
    menuGone_.disconnect();
    std::exchange(menu_, nullptr)->remove(Transition::Immediate);
}

std::span<const std::string_view> TabBar::styleParts() const { return kParts; }

bool TabBar::gone(const Window* win) const { return window() != win || removalPendingFor(*this); }

std::size_t TabBar::indexOfId(std::uint64_t id) const {
    for (std::size_t i = 0; i < tabs_.size(); ++i)
        if (tabs_[i].id == id) return i;
    return npos;
}

const Style& TabBar::tabPartStyle(std::size_t part, WidgetStates state) const {
    // The cache holds the states this widget uses; any other bit (ReadOnly, a future one) is
    // dropped first, so no state can index past the cache.
    constexpr WidgetStates kCached = WidgetState::Hovered | WidgetState::Pressed | WidgetState::Focused |
                                     WidgetState::Disabled | WidgetState::Checked;
    static_assert(kCached.bits() < std::tuple_size_v<std::remove_cvref_t<decltype(cache_.styles[0])>>);
    state &= kCached;
    const Theme& th = theme();
    if (cache_.theme != &th || cache_.generation != th.generation() || cache_.skins != codeSkinVersion() ||
        cache_.tag != tag()) {
        cache_.theme = &th;
        cache_.generation = th.generation();
        cache_.skins = codeSkinVersion();
        cache_.tag = tag();
        for (auto& row : cache_.styles)
            for (auto& s : row) s.reset();
    }
    std::optional<Style>& slot = cache_.styles[part][state.bits()];
    if (!slot) slot = resolvePartIn(th, state, part);  // the theme, then the code skins
    return *slot;
}

bool TabBar::tabEnabled(std::uint64_t id) const {
    const std::size_t i = indexOfId(id);
    return i != npos && tabs_[i].info.enabled;
}

std::optional<std::size_t> TabBar::stepTab(bool on) const {
    const std::size_t n = tabs_.size();
    // From before the first tab when none is current.
    const std::size_t from = current_ ? *current_ : n - 1;
    for (std::size_t k = 1; k <= n; ++k) {
        const std::size_t i = on || !current_ ? (from + k) % n : (from + n - k) % n;
        if (tabs_[i].info.enabled) return i;
    }
    return std::nullopt;
}

// Programmatic changes.

std::size_t TabBar::addTab(TabInfo info) {
    insertTab(tabs_.size(), std::move(info));
    return tabs_.size() - 1;
}

void TabBar::insertTab(std::size_t index, TabInfo info) {
    index = std::min(index, tabs_.size());
    cancelReorder();
    tabs_.insert(tabs_.begin() + static_cast<std::ptrdiff_t>(index), Tab{std::move(info), nextId_++});
    ++tabsChange_;
    if (current_) {
        if (*current_ >= index) ++*current_;
    } else if (tabs_[index].info.enabled) {
        current_ = index;
    }
    hoverTab_.reset();
    hoverClose_ = false;
    revealPending_ = true;
    layoutTabs();
    invalidateLayout();
}

void TabBar::removeTab(std::size_t index) {
    if (index >= tabs_.size()) return;
    if (press_ && press_->tab == tabs_[index].id) cancelPress();
    cancelReorder();
    tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(index));
    ++tabsChange_;
    if (current_) {
        if (*current_ == index) {
            const auto on = [](const Tab& t) { return t.info.enabled; };
            const auto at = tabs_.begin() + static_cast<std::ptrdiff_t>(index);
            if (const auto next = std::find_if(at, tabs_.end(), on); next != tabs_.end()) {
                current_ = static_cast<std::size_t>(next - tabs_.begin());
            } else {
                current_.reset();
                for (std::size_t i = index; i-- > 0 && !current_;)
                    if (tabs_[i].info.enabled) current_ = i;
            }
        } else if (*current_ > index) {
            --*current_;
        }
    }
    hoverTab_.reset();
    hoverClose_ = false;
    revealPending_ = true;
    layoutTabs();
    invalidateLayout();
}

void TabBar::setTab(std::size_t index, TabInfo info) {
    if (index >= tabs_.size()) return;
    tabs_[index].info = std::move(info);
    const std::uint64_t id = tabs_[index].id;
    // A disabled tab is let go. A finger on it may still swipe the strip.
    if (!tabs_[index].info.enabled && press_ && press_->tab == id &&
        (press_->dragging || press_->type != PointerType::Touch))
        cancelPress();
    layoutTabs();
    invalidateLayout();
    if (!tabs_[index].info.enabled && outTab_ == id)
        if (Context* c = context()) c->cancelDrag();  // last: user code (the drag's end)
}

const TabInfo& TabBar::tab(std::size_t index) const {
    assert(index < tabs_.size());
    return tabs_[index].info;
}

TabBar& TabBar::setCurrent(std::size_t index) {
    if (index >= tabs_.size()) return *this;
    revealTab(index);  // the geometry is current: every change re-places the tabs
    if (current_ == index) return *this;
    current_ = index;
    invalidatePaint();
    return *this;
}

void TabBar::moveTab(std::size_t from, std::size_t to) {
    if (from >= tabs_.size()) return;
    to = std::min(to, tabs_.size() - 1);
    if (from == to) return;
    cancelReorder();
    const std::uint64_t cur = current_ ? tabs_[*current_].id : 0;
    Tab moving = std::move(tabs_[from]);
    tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(from));
    tabs_.insert(tabs_.begin() + static_cast<std::ptrdiff_t>(to), std::move(moving));
    ++tabsChange_;
    if (current_) current_ = indexOfId(cur);
    hoverTab_.reset();
    hoverClose_ = false;
    revealPending_ = true;
    layoutTabs();
    invalidateLayout();
}

TabBar& TabBar::setMovable(bool on) {
    movable_ = on;
    if (!on) cancelReorder();
    return *this;
}

TabBar& TabBar::setDragOutEnabled(bool on) {
    dragOut_ = on;
    return *this;
}

TabBar& TabBar::setInsertIndicator(std::optional<std::size_t> index) {
    if (insert_ == index) return *this;
    insert_ = index;
    invalidatePaint();
    return *this;
}

std::optional<TooltipSpot> TabBar::tooltipAt(Vec2 p) const {
    const std::optional<std::size_t> t = tabAt(p);
    if (!t || tabs_[*t].info.tooltip.empty()) return std::nullopt;
    // A tab scrolled partly out of the strip opens its tooltip below the part that shows.
    return TooltipSpot{tabs_[*t].info.tooltip, tabRect(*t).intersect(stripRect())};
}

// Geometry.

float TabBar::tabHeight() const {
    const Style& s = tabPartStyle(0, {});
    float line = 0;
    float minTab = 0;
    if (Context* ctx = context()) {
        minTab = ctx->scalePreset().minTargetSize;
        const float scale = ctx->userScale() * (window() ? window()->dpiScale() : 1.0f);
        line = positiveOr0(ctx->fonts().metricsFor(detail::fontKeyOf(*this, s), s.fontSize, scale).lineHeight);
    }
    return std::max(line + positiveOr0(s.padding.top) + positiveOr0(s.padding.bottom), minTab);
}

float TabBar::naturalWidth(const Tab& t) const {
    const Style& s = tabPartStyle(0, {});
    float w = positiveOr0(s.padding.left) + positiveOr0(s.padding.right);
    const float text = t.info.text.empty() ? 0.f : positiveOr0(detail::measureText(*this, s, t.info.text, {}).w);
    w += text;
    if (t.info.icon) w += positiveOr0(t.info.icon->size.w) + (text > 0 ? kGap : 0.f);
    if (t.info.closable) w += kGap + kCloseSize;
    return std::clamp(w, kMinTabWidth, kMaxTabWidth);
}

Size TabBar::measure(Size) {
    float w = 0;
    for (const Tab& t : tabs_) w += naturalWidth(t);
    return {w, tabHeight() + positiveOr0(style().borderWidth)};
}

void TabBar::arrange(Rect r) {
    const Rect was = bounds();
    Widget::arrange(r);
    if (r.w != laidOutWidth_) revealPending_ = true;
    laidOutWidth_ = r.w;
    const bool right = detail::rtl(*this);
    const bool turned = fromRight_ && *fromRight_ != right;
    const bool startMoved = fromRight_ && right && was.x + was.w != r.x + r.w;
    fromRight_ = right;
    layoutTabs();
    if (turned || startMoved) followStart();
    // An open menu goes along with its button, which hangs from the window's right edge right to left.
    if (menu_ && menu_->isOpen() && (turned || (right && overflowMenuPoint() != menuAt_))) requestAfterLayout();
}

void TabBar::afterLayout() {
    if (!menu_ || !menu_->isOpen()) return;
    menuAt_ = overflowMenuPoint();
    menu_->movePoint(menuAt_);
}

// The strip hangs from its starting side. When that side changed or moved, other tabs are under a pointer
// that rests in the window; a tab it holds stays under it, held as far from the tab's start as before.
void TabBar::followStart() {
    setHover(std::nullopt, false, false);  // the pointer's next move tells
    if (!press_) return;
    Press& pr = *press_;
    pr.scroll0 = scroll_;
    if (pr.swiped) {
        pr.start.x = pr.lastX;
        return;
    }
    const std::size_t index = indexOfId(pr.tab);
    if (index >= ws_.size()) return;
    const float hold = restX(index) - scroll_ + std::min(pr.fromStart, ws_[index]);
    pr.grabX = placed({bounds().x + hold, 0, 0, 0}).x;
    if (!pr.dragging) return;
    updateReorder();
    armAutoScroll();
}

void TabBar::layoutTabs() {
    const std::size_t n = tabs_.size();
    const float avail = positiveOr0(bounds().w);
    ws_.resize(n);
    float total = 0;
    for (std::size_t i = 0; i < n; ++i) total += ws_[i] = naturalWidth(tabs_[i]);
    overflowing_ = false;
    if (total > avail && n > 0) {
        const float minTotal = static_cast<float>(n) * kMinTabWidth;
        if (minTotal <= avail) {
            // Shrink each tab's part above the minimum in proportion.
            const float shrinkable = total - minTotal, need = total - avail;
            const float k = shrinkable > 0 ? std::min(1.f, need / shrinkable) : 0.f;
            for (float& w : ws_) w -= (w - kMinTabWidth) * k;
        } else {
            std::fill(ws_.begin(), ws_.end(), kMinTabWidth);
            overflowing_ = true;
        }
    }
    placeTabs();
    if (std::exchange(revealPending_, false) && current_) revealTab(*current_);
    clampScroll();
}

void TabBar::placeTabs() {
    const std::size_t n = std::min(tabs_.size(), ws_.size());
    xs_.assign(n, 0.f);
    const std::size_t from = press_ && press_->dragging ? indexOfId(press_->tab) : npos;
    float x = 0;
    std::size_t done = 0;  // tabs placed so far, the dragged one excluded
    for (std::size_t i = 0; i < n; ++i) {
        if (i == from) continue;
        if (from < n && done == press_->slot) {
            xs_[from] = x;
            x += ws_[from];
        }
        xs_[i] = x;
        x += ws_[i];
        ++done;
    }
    if (from < n && done <= press_->slot) xs_[from] = x;
}

float TabBar::restX(std::size_t index) const {
    return std::accumulate(ws_.begin(), ws_.begin() + static_cast<std::ptrdiff_t>(std::min(index, ws_.size())), 0.f);
}

float TabBar::contentWidth() const { return std::accumulate(ws_.begin(), ws_.end(), 0.f); }

// The bar's places are worked out left to right (tabPlace, stripPlace) and reflected here.

bool TabBar::fromRight() const { return fromRight_ ? *fromRight_ : detail::rtl(*this); }

Rect TabBar::placed(Rect r) const { return detail::mirrorIf(fromRight(), bounds(), r); }

float TabBar::towardsEnd(float dx) const { return fromRight() ? -dx : dx; }

Rect TabBar::stripRect() const { return placed(stripPlace()); }

Rect TabBar::stripPlace() const {
    const Rect b = bounds();
    return {b.x, b.y, overflowing_ ? std::max(0.f, b.w - kOverflowWidth) : b.w, b.h};
}

Rect TabBar::overflowRect() const {
    if (!overflowing_) return {};
    const Rect b = bounds();
    const float w = std::min(kOverflowWidth, b.w);
    return placed({b.x + b.w - w, b.y, w, std::max(0.f, b.h - positiveOr0(style().borderWidth))});
}

void TabBar::clampScroll() {
    const float max = std::max(0.f, contentWidth() - stripRect().w);
    if (!std::isfinite(scroll_)) scroll_ = 0;
    scroll_ = std::clamp(scroll_, 0.f, max);
}

void TabBar::revealTab(std::size_t index) {
    if (index >= xs_.size() || index >= ws_.size()) return;
    const float sw = stripRect().w;
    const float x = xs_[index], w = ws_[index];
    const float before = scroll_;
    if (x < scroll_) scroll_ = x;
    else if (x + w > scroll_ + sw) scroll_ = x + w - sw;
    clampScroll();
    if (scroll_ != before) invalidatePaint();
}

Rect TabBar::tabRect(std::size_t index) const {
    if (index >= tabs_.size() || index >= xs_.size() || index >= ws_.size()) return {};
    return placed(tabPlace(index));
}

Rect TabBar::tabPlace(std::size_t index) const {
    const Rect b = bounds();
    return {b.x + xs_[index] - scroll_, b.y, ws_[index], std::max(0.f, b.h - positiveOr0(style().borderWidth))};
}

Rect TabBar::closeRect(std::size_t index) const {
    if (index >= tabs_.size() || !tabs_[index].info.closable) return {};
    return closeIn(tabRect(index), tabPartStyle(0, {}).padding);
}

Rect TabBar::closeIn(Rect tab, const Insets& padding) const {
    const Rect in = tab.inset(padding);
    return detail::mirrorIf(fromRight(), tab,
                            {in.x + in.w - kCloseSize, in.y + (in.h - kCloseSize) * 0.5f, kCloseSize, kCloseSize});
}

std::optional<std::size_t> TabBar::tabAt(Vec2 p) const {
    const Rect strip = stripRect();
    if (!strip.contains(p)) return std::nullopt;
    for (std::size_t i = 0; i < tabs_.size(); ++i)
        if (tabRect(i).contains(p)) return i;
    return std::nullopt;
}

std::size_t TabBar::insertionIndexAt(Vec2 p) const {
    std::size_t n = 0;
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        const Rect r = tabRect(i);
        if (fromRight() ? r.x + r.w * 0.5f > p.x : r.x + r.w * 0.5f < p.x) ++n;
    }
    return n;
}

std::size_t TabBar::slotFor(std::size_t from, float dx) const {
    // Against the tabs' places without the drag, so the slot does not flip back and forth.
    const std::size_t n = std::min(tabs_.size(), ws_.size());
    if (from >= n || !std::isfinite(dx)) return from;
    const float centre = restX(from) + ws_[from] * 0.5f + dx;
    std::size_t slot = 0;
    float at = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (i != from && at + ws_[i] * 0.5f < centre) ++slot;
        at += ws_[i];
    }
    return slot;
}

// Pointer and keys.

void TabBar::setHover(std::optional<std::size_t> tab, bool close, bool overflow) {
    if (tab == hoverTab_ && close == hoverClose_ && overflow == hoverOverflow_) return;
    hoverTab_ = tab;
    hoverClose_ = close;
    hoverOverflow_ = overflow;
    invalidatePaint();
}

void TabBar::hoverWithinChanged(bool inside) {
    if (!inside) setHover(std::nullopt, false, false);
}

void TabBar::cancelPress() {
    if (!press_) return;
    stopAutoScroll();
    press_.reset();
    placeTabs();
    invalidatePaint();
}

void TabBar::cancelReorder() {
    if (!press_ || !press_->dragging) return;
    stopAutoScroll();
    press_->dragging = false;
    press_->dx = 0;
    placeTabs();
    invalidatePaint();
}

bool TabBar::cancelPointerGesture() {
    if (!press_) return false;
    cancelPress();
    return true;
}

void TabBar::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (press_ && press_->type == type && press_->id == pointerId) cancelPress();
}

void TabBar::userSelect(std::size_t index, bool byKey) {
    if (index >= tabs_.size() || !tabs_[index].info.enabled) return;
    revealTab(index);
    if (current_ == index) return;
    current_ = index;
    invalidatePaint();
    std::optional<Context::DispatchGuard> guard;  // a removal waits for currentChanged
    if (Context* c = context()) {
        guard.emplace(*c);
        if (byKey) c->emitFeedback(UiFeedback::FocusMove, this);
    }
    currentChanged.emit(current_);  // last: user code
}

// --- Accessibility -------------------------------------------------------------------------------

void TabBar::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.actions.remove(AccessAction::Activate);  // activate() does nothing: the tabs activate
    if (out.name.empty()) out.name = detail::stringsOf(*this).get(StringId::TabsName);  // focusable: it needs a name
}

int TabBar::accessibilityPartCount() const { return static_cast<int>(tabs_.size()); }

void TabBar::describeAccessibilityPart(int index, AccessInfo& out) const {
    const auto i = static_cast<std::size_t>(index);
    const TabInfo& info = tabs_[i].info;
    out.role = AccessRole::Tab;
    out.name = info.text;
    out.description = info.tooltip;
    out.rowIndex = index;
    out.states.disabled = !enabled() || !info.enabled;
    out.states.selectable = true;
    out.states.selected = current_ == i;
    if (!out.states.disabled) out.actions.add(AccessAction::Activate);
}

// What shows of it: a scrolled tab may run on under the overflow button.
Rect TabBar::accessibilityPartRect(int index) const {
    return tabRect(static_cast<std::size_t>(index)).intersect(stripRect());
}

bool TabBar::accessibilityPartTakesPress(int index, Vec2 p, PointerType /*type*/) const {
    const auto i = static_cast<std::size_t>(index);
    return tabAt(p) == i && !closeRect(i).contains(p);
}

// Activate selects the tab through userSelect, as a click on it does.
bool TabBar::performAccessibilityPartAction(int index, AccessAction action, const AccessArgs& /*args*/) {
    const auto i = static_cast<std::size_t>(index);
    if (action != AccessAction::Activate || !enabled() || !tabs_[i].info.enabled) return false;
    userSelect(i);  // user code
    return true;
}

std::shared_ptr<detail::AccessPartTarget> TabBar::accessibilityPartTarget(int index) {
    auto target = std::make_shared<detail::AccessPartTarget>();
    const auto i = static_cast<std::size_t>(index);
    if (i < tabs_.size()) target->key = tabs_[i].id;  // ids start at 1
    return target;
}

int TabBar::accessibilityPartOfTarget(const detail::AccessPartTarget& target) const {
    const std::size_t i = indexOfId(target.key);
    return i == npos ? -1 : static_cast<int>(i);
}

bool TabBar::tryDragOut(const PointerEvent& p) {
    Press& pr = *press_;
    pr.outAsked = true;
    const std::size_t index = indexOfId(pr.tab);
    if (index == npos) return false;
    Window* const win = window();
    const std::uint64_t pressed = pr.tab;
    DragData data;
    DragOptions options;
    options.label = tabs_[index].info.text;
    options.icon = tabs_[index].info.icon;
    dragStarting.emit(index, data, options);  // user code
    if (gone(win)) return true;
    // A handler that removed the tab (or ended the press) leaves nothing to drag.
    if (!press_ || press_->tab != pressed || press_->type != p.type || press_->id != p.pointerId) return true;
    if (!tabEnabled(pressed)) {  // disabled by the handler: setTab keeps a finger's press
        cancelPress();
        return true;
    }
    if (data.formats().empty()) return false;
    cancelPress();  // the tab returns to its place; the drag owns the pointer from here
    // The drag's tab, until its end (setTab). The end is not told once this bar is gone.
    options.finished = [this, done = std::move(options.finished)](const DragResult& r) {
        outTab_ = 0;
        if (done) done(r);  // user code: last
    };
    outTab_ = pressed;
    if (!startDrag(p, std::move(data), std::move(options))) outTab_ = 0;
    return true;
}

void TabBar::updateReorder() {
    if (!press_ || !press_->dragging) return;
    Press& pr = *press_;
    const float dx = towardsEnd(pr.lastX - pr.grabX) + (scroll_ - pr.scroll0);
    if (std::isfinite(dx)) pr.dx = dx;
    const std::size_t slot = slotFor(indexOfId(pr.tab), pr.dx);
    if (slot != pr.slot) {
        pr.slot = slot;
        placeTabs();
    }
    invalidatePaint();
}

// A reorder held within ScrollArea::kAutoScrollMargin of either end of the strip (or past
// it) scrolls an overflowing strip from a 1/60 s Context timer; the tab stays under the pointer.
void TabBar::armAutoScroll() {
    if (static_cast<std::uint64_t>(timer_) != 0 || !press_ || !press_->dragging || !overflowing_) return;
    const Rect strip = stripRect();
    constexpr float m = ScrollArea::kAutoScrollMargin;
    const float x = press_->lastX;
    if (!(x < strip.x + m || x > strip.x + strip.w - m)) return;
    Context* ctx = context();
    if (!ctx) return;
    timerCtx_ = ctx;
    lastStep_ = ctx->time();
    timer_ = ctx->addTimer(ScrollArea::kAutoScrollFrame, [this] { autoScrollStep(); });
}

void TabBar::stopAutoScroll() {
    if (timerCtx_ && static_cast<std::uint64_t>(timer_) != 0) timerCtx_->cancelTimer(timer_);
    timer_ = TimerId{};
}

void TabBar::autoScrollStep() {
    timer_ = TimerId{};  // fired
    Context* const ctx = timerCtx_;
    if (!ctx || !press_ || !press_->dragging || !window() || removalPendingFor(*this)) return;
    const double now = ctx->time();
    const float dt = static_cast<float>(std::clamp(now - lastStep_, 0.0, ScrollArea::kAutoScrollMaxStep));
    lastStep_ = now;
    // As ScrollArea::autoScroll, along the strip only.
    const Rect strip = stripRect();
    constexpr float m = ScrollArea::kAutoScrollMargin;
    const float x = press_->lastX;
    float toStart = std::clamp(m - (x - strip.x), 0.f, m);
    float toEnd = std::clamp(m - (strip.x + strip.w - x), 0.f, m);
    if (fromRight()) std::swap(toStart, toEnd);
    if (toStart == toEnd) return;
    const float step = ScrollArea::kAutoScrollMaxSpeed * dt * std::min(1.f, std::max(toStart, toEnd) / m);
    const float before = scroll_;
    scroll_ += toStart > toEnd ? -step : step;
    clampScroll();
    // At the strip's end (or once the pointer left the edges) the steps stop; the next Move
    // near an edge starts them again.
    if (scroll_ == before) return;
    updateReorder();
    armAutoScroll();
}

bool TabBar::handlePointer(const PointerEvent& p) {
    const bool mine = press_ && press_->type == p.type && press_->id == p.pointerId;
    Window* const win = window();
    switch (p.action) {
    case PointerAction::Down: {
        if (press_ && !mine) return bounds().contains(p.pos);  // another pointer never takes over
        cancelPress();  // defensive: a press whose end was never seen
        if (p.button == 0 && overflowRect().contains(p.pos)) {
            openOverflowMenu();
            return true;
        }
        const std::optional<std::size_t> t = tabAt(p.pos);
        if (!t || (p.button != 0 && p.button != 1)) return false;
        capturePointer(p);
        Press pr;
        pr.tab = tabs_[*t].id;
        pr.type = p.type;
        pr.id = p.pointerId;
        pr.button = p.button;
        pr.clicks = p.clicks;
        pr.start = p.pos;
        pr.time = context() ? context()->time() : 0.0;
        pr.onClose = p.button == 0 && closeRect(*t).contains(p.pos);
        pr.scroll0 = scroll_;
        pr.grabX = p.pos.x;
        const Rect held = tabRect(*t);
        pr.fromStart = fromRight() ? held.x + held.w - p.pos.x : p.pos.x - held.x;
        pr.slot = *t;
        press_ = pr;
        invalidatePaint();
        if (p.button == 0 && !pr.onClose && p.type != PointerType::Touch) {
            userSelect(*t);  // user code
            if (gone(win)) return true;
            if (p.clicks == 2) {
                const std::size_t i = indexOfId(pr.tab);
                if (i != npos && tabs_[i].info.enabled) tabDoubleClicked.emit(i);  // user code
            }
        }
        return true;
    }
    case PointerAction::Move: {
        if (!mine) {
            if (!press_) {
                const std::optional<std::size_t> t = tabAt(p.pos);
                setHover(t, t && closeRect(*t).contains(p.pos), overflowRect().contains(p.pos));
            }
            return false;
        }
        if (press_->button != 0 || press_->onClose) {
            const std::size_t i = indexOfId(press_->tab);
            setHover(hoverTab_, i != npos && closeRect(i).contains(p.pos), false);
            return true;
        }
        press_->lastX = p.pos.x;
        if (press_->swiped) {
            scroll_ = press_->scroll0 + towardsEnd(press_->start.x - p.pos.x);
            clampScroll();
            invalidatePaint();
            return true;
        }
        if (p.type == PointerType::Touch && !press_->decided) {
            // A long press drags; a quicker move past the slop is a swipe, as is any on a disabled tab.
            const float d = std::hypot(p.pos.x - press_->start.x, p.pos.y - press_->start.y);
            if (!(d > kLongPressSlop)) return true;
            press_->decided = true;
            const double held = (context() ? context()->time() : 0.0) - press_->time;
            const double longPress = context() ? context()->gestureSettings().longPressSeconds : kLongPressSeconds;
            if (!tabEnabled(press_->tab) || !(held >= longPress)) {
                press_->swiped = true;
                press_->scroll0 = scroll_;
                scroll_ = scroll_ + towardsEnd(press_->start.x - p.pos.x);
                clampScroll();
                invalidatePaint();
                return true;
            }
            if (dragOut_ && !press_->outAsked && (tryDragOut(p) || !press_)) return true;
            if (movable_) {
                press_->dragging = true;
                press_->slot = indexOfId(press_->tab);
            }
        }
        if (!tabEnabled(press_->tab)) return true;
        if (dragOut_ && !press_->outAsked) {
            const Rect b = bounds();
            // Across: travel past the distance with the pointer off the bar (above or below it).
            const bool across = std::abs(p.pos.y - press_->start.y) > kDragOutDistance &&
                                (p.pos.y < b.y || p.pos.y >= b.y + b.h);
            const bool past = p.pos.x < b.x - kDragOutDistance || p.pos.x > b.x + b.w + kDragOutDistance;
            if ((across || past) && (tryDragOut(p) || !press_)) return true;
        }
        Press& pr = *press_;
        if (!pr.dragging && movable_ && p.type != PointerType::Touch &&
            std::abs(p.pos.x - pr.start.x) > kDragThreshold) {
            pr.dragging = true;
            pr.slot = indexOfId(pr.tab);
        }
        if (pr.dragging) {
            updateReorder();
            armAutoScroll();
        }
        return true;
    }
    case PointerAction::Up:
    case PointerAction::Cancel: {
        if (!mine) return false;
        const Press pr = *press_;
        stopAutoScroll();
        press_.reset();
        placeTabs();
        invalidatePaint();
        // The hover follows the pointer again (a mouse or pen that left the pressed tab).
        if (p.type != PointerType::Touch && p.action == PointerAction::Up && bounds().contains(p.pos)) {
            const std::optional<std::size_t> t = tabAt(p.pos);
            setHover(t, t && closeRect(*t).contains(p.pos), overflowRect().contains(p.pos));
        } else {
            setHover(std::nullopt, false, false);
        }
        if (p.action == PointerAction::Cancel || pr.swiped) return true;
        const std::size_t index = indexOfId(pr.tab);
        if (index == npos) return true;
        if (pr.dragging) {
            const std::size_t to = std::min(pr.slot, tabs_.size() - 1);
            if (to != index) {
                moveTab(index, to);
                tabMoved.emit(index, to);  // last: user code
            }
            return true;
        }
        if (!tabs_[index].info.enabled) return true;
        const bool closable = tabs_[index].info.closable;
        if (pr.onClose) {
            if (closable && closeRect(index).contains(p.pos)) closeRequested.emit(index);
            return true;
        }
        const std::optional<std::size_t> under = tabAt(p.pos);
        if (pr.button == 1) {
            if (closable && under == index) closeRequested.emit(index);
            return true;
        }
        if (pr.type == PointerType::Touch && under == index) {
            userSelect(index);  // user code
            if (gone(win) || pr.clicks != 2) return true;
            if (const std::size_t i = indexOfId(pr.tab); i != npos && tabs_[i].info.enabled) tabDoubleClicked.emit(i);
        }
        return true;
    }
    case PointerAction::Leave:
        if (!press_) setHover(std::nullopt, false, false);
        return false;
    }
    return false;
}

bool TabBar::handleKey(const KeyEvent& k) {
    if (!k.down || tabs_.empty()) return false;
    const Modifiers& m = k.mods;
    const bool plain = !m.shift && !m.ctrl && !m.alt && !m.super;
    const bool primaryOnly = m.primary && !m.shift && !m.alt && !(m.ctrl && m.super);
    auto requestClose = [&] {
        if (!current_ || !tabs_[*current_].info.closable || !tabs_[*current_].info.enabled) return false;
        if (!k.repeat) closeRequested.emit(*current_);  // user code
        return true;
    };
    if (k.key == Key::W && primaryOnly) return requestClose();
    if (!plain) return false;
    const auto select = [&](std::optional<std::size_t> to) {
        if (to) userSelect(*to, true);  // user code
        return true;
    };
    const auto on = [](const Tab& t) { return t.info.enabled; };
    switch (detail::sided(k.key, fromRight())) {
    case Key::Left: return select(stepTab(false));  // to the start
    case Key::Right: return select(stepTab(true));
    case Key::Home: {
        const auto first = std::find_if(tabs_.begin(), tabs_.end(), on);
        return first == tabs_.end() || select(static_cast<std::size_t>(first - tabs_.begin()));
    }
    case Key::End: {
        const auto last = std::find_if(tabs_.rbegin(), tabs_.rend(), on);
        return last == tabs_.rend() || select(static_cast<std::size_t>(tabs_.rend() - last) - 1);
    }
    case Key::Delete: return requestClose();
    case Key::Menu: {
        const Rect r = current_ ? tabRect(*current_) : bounds();
        return showContextMenuAt(mapToWindow({fromRight() ? r.x + r.w : r.x, r.y + r.h}));  // the drawn point
    }
    default: return false;
    }
}

bool TabBar::handleEvent(const Event& e) {
    if (auto* p = std::get_if<PointerEvent>(&e)) return handlePointer(*p);
    if (auto* k = std::get_if<KeyEvent>(&e)) return handleKey(*k);
    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        // A bare bar takes the shoulders like Left and Right; inside a TabView the view takes
        // them (it moves focus into the page and may have switching off).
        const GamepadButton button = detail::sided(g->button, fromRight());
        const bool back = button == GamepadButton::LeftShoulder, on = button == GamepadButton::RightShoulder;
        if (!g->down || !(back || on) || tabs_.empty() || dynamic_cast<const TabView*>(parent())) return false;
        if (const std::optional<std::size_t> to = stepTab(on)) userSelect(*to, true);  // user code
        return true;
    }
    if (auto* s = std::get_if<ScrollEvent>(&e)) {
        if (!overflowing_ || !std::isfinite(s->delta.x) || !std::isfinite(s->delta.y)) return false;
        const float before = scroll_;
        // A vertical wheel scrolls along the strip: down (negative) towards its end.
        scroll_ += (towardsEnd(s->delta.x) - s->delta.y) * ScrollArea::kWheelStep;
        clampScroll();
        if (scroll_ == before) return false;
        invalidatePaint();
        return true;
    }
    return false;
}

// The overflow menu (Dropdown's lifetime pattern).

void TabBar::openOverflowMenu() {
    Window* win = window();
    if (!win || !overflowing_ || tabs_.empty() || removalPendingFor(*this)) return;
    // The handlers below (aboutToOpen, focus) may remove this bar: the removal waits.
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
    menuAt_ = overflowMenuPoint();
    menu_->showAt(*this, menuAt_);
}

// The button's lower corner at the strip's end: the menu opens onwards from it, or back from it at the
// window's edge. When the tabs fit, a menu that is still open stays at the bar's end.
Vec2 TabBar::overflowMenuPoint() const {
    const Rect b = bounds();
    const Rect o = overflowing_ ? overflowRect()
                                : placed({b.x + b.w, b.y, 0, std::max(0.f, b.h - positiveOr0(style().borderWidth))});
    return mapToWindow({fromRight() ? o.x : o.x + o.w, o.y + o.h});
}

void TabBar::fillOverflowMenu() {
    if (!menu_) return;
    menu_->clear();
    const std::weak_ptr<int> life = life_;
    for (const Tab& t : tabs_) {
        const std::uint64_t id = t.id;
        menu_->addAction(menuLabel(t.info.text), [this, life, id] {
            if (life.expired() || removalPendingFor(*this)) return;
            const std::size_t i = indexOfId(id);
            if (i != npos) userSelect(i);
        }).setEnabled(t.info.enabled);
    }
}

// moveTo closed the menu (anchored on this bar) before the move, so it moves closed.
void TabBar::windowChanged(Window* /*old*/) {
    Window* win = window();
    if (!menu_ || !win || menu_->window() == win) return;
    if (!menu_->moveTo(win->overlay())) {  // the menu is being removed: forget it
        menuGone_.disconnect();
        menuFill_.disconnect();
        std::exchange(menu_, nullptr)->remove(Transition::Immediate);
    }
}

// Painting.

void TabBar::paint(Painter& p) {
    const Style& s = style();
    const Rect b = bounds();
    detail::paintSkinOrFill(p, *this, 0, backgroundRect(), s, 0);
    const Rect strip = stripRect();
    const bool right = fromRight();
    const WidgetStates base = state() & WidgetState::Disabled;
    const bool hovered = state().has(WidgetState::Hovered);
    const std::size_t pressed = press_ && !press_->swiped && press_->button == 0 && !press_->onClose
                                    ? indexOfId(press_->tab)
                                    : npos;
    const std::size_t dragged = press_ && press_->dragging ? pressed : npos;
    const bool ring = hasAnyFocus() && window() && window()->focusVisible();
    const Style& indicator = partStyle(2);
    auto drawTab = [&](std::size_t i, Rect r) {
        if (!(r.w > 0) || r.x >= strip.x + strip.w || r.x + r.w <= strip.x) return;
        const TabInfo& info = tabs_[i].info;
        const WidgetStates own = info.enabled ? base : base | WidgetState::Disabled;
        const bool lit = info.enabled && hovered && dragged == npos && hoverTab_ == i;
        WidgetStates st = own;
        if (lit) st |= WidgetState::Hovered;
        if (info.enabled && i == pressed) st |= WidgetState::Pressed;
        if (current_ == i) st |= WidgetState::Checked;
        // The parts' slots: tab 1, close 2, indicator 3, overflow 4, insert 5.
        const Style& ts = tabPartStyle(0, st);
        {
            detail::PartEffects fx(p, *this, 1, r, ts);
            detail::paintSkinOrFill(p, *this, 1, r, ts, ts.radius);
        }
        if (current_ == i) {
            const Rect bar{r.x, r.y + r.h - kIndicatorH, r.w, kIndicatorH};
            detail::PartEffects fx(p, *this, 3, bar, indicator);
            detail::paintSkinOrFill(p, *this, 3, bar, indicator, 0);
        }
        Rect in = r.inset(ts.padding);  // left to right, as what is worked out from it
        if (info.closable && in.w > kCloseSize) {
            const Rect c = closeIn(r, ts.padding);
            const Style& cs = tabPartStyle(1, lit && hoverClose_ ? own | WidgetState::Hovered : own);
            detail::PartEffects fx(p, *this, 2, c, cs);
            detail::paintSkinOrFill(p, *this, 2, c, cs, cs.radius);
            const Vec2 m = c.center();
            constexpr float h = 3.5f;
            const Vec2 a[] = {{m.x - h, m.y - h}, {m.x + h, m.y + h}};
            const Vec2 d[] = {{m.x - h, m.y + h}, {m.x + h, m.y - h}};
            detail::paintMark(p, *this, 2, {m.x - h, m.y - h, 2 * h, 2 * h}, cs, [&] {
                p.strokePolyline(a, kStroke, cs.foreground);
                p.strokePolyline(d, kStroke, cs.foreground);
            });
            in.w = std::max(0.f, in.w - kCloseSize - kGap);
        }
        if (info.icon) {
            const float iw = positiveOr0(info.icon->size.w), ih = positiveOr0(info.icon->size.h);
            if (info.icon->texture != TextureId::Invalid && iw > 0 && ih > 0 && iw <= in.w) {
                const Rect dst = detail::mirrorIf(right, r, {in.x, in.y + (in.h - ih) * 0.5f, iw, ih});
                detail::paintIcon(p, *this, *info.icon, dst, ts.foreground);
            }
            const float used = std::min(in.w, iw + (info.text.empty() ? 0.f : kGap));
            in.x += used;
            in.w -= used;
        }
        if (!info.text.empty() && in.w > 0 && in.h > 0) {
            TextOptions opts;
            opts.maxWidth = in.w;
            opts.elide = true;
            detail::paintText(p, *this, ts, info.text, detail::mirrorIf(right, r, in), ts.foreground, opts);
        }
        const FocusRing& fr = ts.focusRing;
        if (ring && current_ == i && (fr.color.a > 0 || ts.focusRingSkin) && fr.width > 0 &&
            std::isfinite(fr.width) && std::isfinite(fr.offset))
            detail::paintFocusRing(p, *this, 1, r, ts.radius, ts);
    };
    p.pushClip(strip);
    for (std::size_t i = 0; i < tabs_.size(); ++i)
        if (i != dragged) drawTab(i, tabRect(i));
    if (dragged != npos && dragged < ws_.size()) {
        // The dragged tab follows the pointer, over the others, kept inside the strip.
        const Rect all = stripPlace();
        Rect r = tabPlace(dragged);
        const float x = b.x + restX(dragged) + press_->dx - scroll_;
        r.x = std::clamp(x, all.x, std::max(all.x, all.x + all.w - r.w));
        drawTab(dragged, placed(r));
    }
    if (insert_) {
        const std::size_t n = std::min(xs_.size(), ws_.size());
        const Rect all = stripPlace();
        float x = all.x;
        if (*insert_ < n) x = tabPlace(*insert_).x;
        else if (n > 0) x = tabPlace(n - 1).x + ws_[n - 1];
        const float least = all.x + kInsertW * 0.5f;
        x = std::clamp(x, least, std::max(least, all.x + all.w - kInsertW * 0.5f));  // a strip may have no width
        const Style& is = partStyle(4);
        const Rect caret =
            placed({x - kInsertW * 0.5f, b.y, kInsertW, std::max(0.f, b.h - positiveOr0(s.borderWidth))});
        if (caret.h > 0) {
            detail::PartEffects fx(p, *this, 5, caret, is);
            detail::paintSkinOrFill(p, *this, 5, caret, is, 0);
        }
    }
    p.popClip();
    if (overflowing_) {
        // A chevron pointing down: the menu of every tab.
        const Vec2 c = overflowRect().center();
        const Vec2 pts[] = {{c.x - 4, c.y - 2}, {c.x, c.y + 2}, {c.x + 4, c.y - 2}};
        const Style& os = partStyle(3);
        detail::paintMark(p, *this, 4, detail::markBox({c.x - 4, c.y - 2, 8, 4}), os,
                          [&] { p.strokePolyline(pts, kStroke, os.foreground); });
    }
    // The bottom line.
    const float lw = positiveOr0(s.borderWidth);
    if (lw > 0 && s.border.a > 0) p.fillRect({b.x, b.y + b.h - lw, b.w, lw}, s.border);
}

bool TabBar::touchDragPending(PointerType type, std::uint64_t id) const {
    return press_ && press_->type == PointerType::Touch && press_->type == type && press_->id == id &&
           press_->button == 0 && !press_->onClose && !press_->decided && (dragOut_ || movable_) &&
           tabEnabled(press_->tab);
}

void TabBar::dropTouchDrag(PointerType type, std::uint64_t id) {
    if (!touchDragPending(type, id)) return;
    press_.reset();
    invalidatePaint();
}

}  // namespace wb
