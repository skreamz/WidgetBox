// ItemView: pooled, virtualized rows (ViewItem) over a ScrollArea.
#include "widgetbox/item_view.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>

#include "layout_detail.hpp"
#include "widget_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {

constexpr std::array<std::string_view, 1> kItemParts{"branch"};
constexpr float kIconGap = 6;  // between a row's icon and its text
constexpr float kInf = std::numeric_limits<float>::infinity();

float finiteOr0(float v) { return std::isfinite(v) ? v : 0.f; }
float positiveOr0(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

Rect outset(Rect r, float by) { return {r.x - by, r.y - by, r.w + 2 * by, r.h + 2 * by}; }

Rect unite(Rect a, Rect b) {
    const float x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
    const float x1 = std::max(a.x + a.w, b.x + b.w), y1 = std::max(a.y + a.h, b.y + b.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

}  // namespace

// ---- ViewItem ----

ViewItem::ViewItem(Passkey, std::string_view type) : type_(type) {}

ViewItem::~ViewItem() {
    if (view_) view_->forget(*this);
}

ViewItem& ViewItem::setText(std::string text) {
    if (text == text_) return *this;
    text_ = std::move(text);
    invalidatePaint();
    return *this;
}

ViewItem& ViewItem::setIcon(std::optional<Icon> icon) {
    if (icon == icon_) return *this;
    icon_ = std::move(icon);
    invalidatePaint();
    return *this;
}

std::span<const std::string_view> ViewItem::styleParts() const { return kItemParts; }

Rect ViewItem::innerBox(Rect r) const {
    const Rect b = r.inset(style().padding);
    const float inset = view_ ? positiveOr0(view_->leadingInset(*this)) : 0.f;
    return {b.x + inset, b.y, std::max(0.f, b.w - inset), std::max(0.f, b.h)};
}

Size ViewItem::measure(Size available) {
    const Insets pad = style().padding;
    const float inset = view_ ? positiveOr0(view_->leadingInset(*this)) : 0.f;
    const float extraW = pad.left + pad.right + inset, extraH = pad.top + pad.bottom;
    Size c{0, 0};
    if (content_ && content_->visible())
        c = content_->measureCached({std::max(0.f, available.w - extraW), std::max(0.f, available.h - extraH)});
    return {c.w + extraW, c.h + extraH};
}

void ViewItem::arrange(Rect r) {
    Widget::arrange(r);
    if (content_ && content_->visible()) content_->arrangeCached(innerBox(r));
}

bool ViewItem::ringShows() const {
    if (!current_ || !view_ || !view_->hasFocus() || !window() || !window()->focusVisible()) return false;
    const FocusRing& fr = style().focusRing;
    return fr.color.a > 0 && fr.width > 0.f && std::isfinite(fr.width) && std::isfinite(fr.offset);
}

Rect ViewItem::inkBounds() const {
    Rect ink = Widget::inkBounds();
    if (ringShows()) {
        const FocusRing& fr = style().focusRing;
        ink = unite(ink, outset(bounds(), fr.offset + fr.width));
    }
    return ink;
}

void ViewItem::paint(Painter& p) {
    Widget::paint(p);
    // The current row's ring, as Widget::paint draws a focused widget's.
    if (ringShows()) {
        const Style& s = style();
        const FocusRing& fr = s.focusRing;
        const float out = fr.offset + fr.width;
        p.strokeRoundedRect(outset(bounds(), out), s.radius + out, fr.width, fr.color);
    }
}

void ViewItem::paintContent(Painter& p) {
    if (content_) return;
    const Style& s = style();
    const Rect box = innerBox(bounds());
    float x = box.x;
    if (icon_) {
        const float size = ItemView::kIconSize;
        if (icon_->texture != TextureId::Invalid) {
            const Rect dst{x, box.y + (box.h - size) * 0.5f, size, size};
            p.image(icon_->texture, dst, icon_->uv, icon_->monochrome ? s.foreground : Color{255, 255, 255, 255});
        }
        x += size + kIconGap;
    }
    const float w = std::max(0.f, box.x + box.w - x);
    TextOptions opts;
    opts.maxWidth = w;
    opts.elide = true;
    detail::paintText(p, *this, text_, {x, box.y, w, box.h}, s.foreground, opts);
}

// ---- ItemView ----

ItemView::ItemView(std::string_view itemType) : itemType_(itemType) {}

ItemView::~ItemView() {
    // The items are destroyed after this destructor (by ~Widget) on a plain destruction.
    for (ViewItem* it : pool_) it->view_ = nullptr;
}

ItemView& ItemView::setRowHeight(float h) {
    h = positiveOr0(h);
    if (h == fixedRowHeight_) return *this;
    fixedRowHeight_ = h;
    invalidateLayout();
    return *this;
}

float ItemView::rowHeight() const {
    if (fixedRowHeight_ > 0) return fixedRowHeight_;
    const Theme& th = theme();
    const Style s = th.resolve(itemType_, "", 0);
    float line = 0;
    if (Context* ctx = context()) {
        const std::string_view family =
            s.fontFamily.empty() ? std::string_view{th.tokens().fontFamily} : std::string_view{s.fontFamily};
        const float scale = ctx->userScale() * (window() ? window()->dpiScale() : 1.0f);
        line = positiveOr0(ctx->fonts().metrics(family, s.fontSize, scale).lineHeight);
    }
    return std::max(line, kIconSize) + positiveOr0(s.padding.top) + positiveOr0(s.padding.bottom);
}

ItemView& ItemView::setDelegate(ItemDelegate d) {
    delegate_ = std::move(d);
    // Every item goes (its content is the old delegate's); the next layout builds new ones.
    pool_.clear();
    ++gen_;
    for (;;) {
        ViewItem* next = nullptr;
        for (const auto& c : children()) {
            auto* it = dynamic_cast<ViewItem*>(c.get());
            if (it && it->view_ == this) {
                next = it;
                break;
            }
        }
        if (!next) break;
        next->view_ = nullptr;
        next->remove();  // deferred while dispatching
    }
    invalidateLayout();
    return *this;
}

Rect ItemView::contentBoxNow() const {
    const Rect b = bounds();
    const Vec2 off = scrollOffset();
    const Size c = contentSize();
    return {b.x - off.x, b.y - off.y, c.w, c.h};
}

Rect ItemView::itemRect(std::size_t index) const { return itemBox(index, contentBoxNow()); }

std::optional<std::size_t> ItemView::indexAt(Vec2 p) const {
    if (!bounds().contains(p) || count_ == 0) return std::nullopt;
    const Rect cb = contentBoxNow();
    auto [first, last] = visibleRange(cb, {p.x, p.y, 0, 0});
    last = std::min(std::max(last, first + 1), count_);
    for (std::size_t i = first; i < last; ++i)
        if (itemBox(i, cb).contains(p)) return i;
    return std::nullopt;
}

ItemView& ItemView::scrollToIndex(std::size_t index) {
    stopFling();
    reveal_ = index;
    invalidateLayout();
    return *this;
}

ViewItem* ItemView::boundAt(std::size_t index) const {
    if (index >= count_) return nullptr;
    for (ViewItem* it : pool_)
        if (it->index_ == index) return it;
    return nullptr;
}

ViewItem* ItemView::itemAt(std::size_t index) const { return boundAt(index); }

bool ItemView::focusWithin(const ViewItem& item) const {
    if (Window* w = window())
        for (const Widget* x = w->focusedWidget(); x; x = x->parent())
            if (x == &item) return true;
    return false;
}

bool ItemView::pinned(const ViewItem& item) const { return focusWithin(item) || item.captureWithin(); }

Size ItemView::contentExtent(Size viewport) const {
    return {std::isfinite(viewport.w) ? std::max(viewport.w, 0.f) : 0.f, static_cast<float>(count_) * rh_};
}

Rect ItemView::itemBox(std::size_t index, Rect contentBox) const {
    return {contentBox.x, contentBox.y + static_cast<float>(index) * rh_, contentBox.w, rh_};
}

std::pair<std::size_t, std::size_t> ItemView::visibleRange(Rect contentBox, Rect viewport) const {
    if (!(rh_ > 0) || count_ == 0) return {0, 0};
    const double top = (static_cast<double>(viewport.y) - contentBox.y) / rh_;
    const double bottom = (static_cast<double>(viewport.y) + viewport.h - contentBox.y) / rh_;
    if (!std::isfinite(top) || !std::isfinite(bottom)) return {0, 0};
    const double n = static_cast<double>(count_);
    const auto first = static_cast<std::size_t>(std::clamp(std::floor(top), 0.0, n));
    const auto last = static_cast<std::size_t>(std::clamp(std::ceil(bottom), 0.0, n));
    return {first, std::max(first, last)};
}

std::pair<std::size_t, std::size_t> ItemView::wantedRange(Rect contentBox) const {
    auto [first, last] = visibleRange(contentBox, bounds());
    last = std::min(last, count_);
    first = std::min(first, last);
    if (first == last) return {0, 0};
    return {first - std::min(first, kOverscan), std::min(count_, last + kOverscan)};
}

Rect ItemView::outsideRect() const {
    const Rect b = bounds();
    const float h = rh_ > 0 ? rh_ : 1.f;
    return {b.x, b.y - h - 1, b.w, h};
}

Size ItemView::measureContent(Size available) {
    rh_ = rowHeight();
    return contentExtent({std::isfinite(available.w) ? available.w : 0.f, available.h});
}

void ItemView::arrange(Rect r) {
    if (reveal_) {
        const std::size_t index = *reveal_;
        reveal_.reset();
        if (index < count_) {
            const Rect v{finiteOr0(r.x), finiteOr0(r.y), positiveOr0(r.w), positiveOr0(r.h)};
            rh_ = rowHeight();
            const Size ext = contentExtent({v.w, kInf});
            Vec2 off = pendingScrollOffset();
            const Rect cb{v.x - off.x, v.y - off.y, std::max(ext.w, v.w), std::max(ext.h, v.h)};
            const Rect box = itemBox(index, cb);
            if (scrollsHorizontally()) off.x = detail::revealAxis(box.x, box.w, v.x, v.w, off.x);
            if (scrollsVertically()) off.y = detail::revealAxis(box.y, box.h, v.y, v.h, off.y);
            setArrangeOffset(off);  // clamped by ScrollArea::arrange
        }
    }
    ScrollArea::arrange(r);
}

// Runs inside arrange and on every offset change: places, never binds.
void ItemView::placeContent(Rect contentBox) {
    range_ = wantedRange(contentBox);
    const Rect outside = outsideRect();
    const std::size_t needed = range_.second - range_.first;
    std::size_t ready = 0, parked = 0;
    bool toPark = false;
    for (ViewItem* it : pool_) {
        const bool hasRow = it->index_ < count_;
        if (hasRow && it->index_ >= range_.first && it->index_ < range_.second) {
            it->arrangeCached(itemBox(it->index_, contentBox));
            // A pinned stale item keeps its old content until it lets go (never rebound).
            if (!it->stale_ || pinned(*it)) ++ready;
            continue;
        }
        it->arrangeCached(outside);
        if (!it->visible()) ++parked;
        else if (!hasRow || !pinned(*it)) toPark = true;  // left the range or lost its row
    }
    // Binding, parking and trimming wait for afterLayout().
    if (ready < needed || toPark || (parked > 0 && pool_.size() > 2 * needed)) requestAfterLayout();
}

void ItemView::afterLayout() {
    ScrollArea::afterLayout();  // the scrolled signal first (P21)
    if (interrupted(gen_)) return;
    bindRows();
}

bool ItemView::interrupted(std::uint64_t gen) const {
    return gen != gen_ || !window() || removalPendingFor(*this);
}

void ItemView::unbind(ViewItem& item) {
    item.index_ = npos;
    item.stale_ = false;
    item.current_ = false;
}

ViewItem& ItemView::createItem() {
    ViewItem& it = add<ViewItem>(ViewItem::Passkey{}, itemType_);
    it.view_ = this;
    pool_.push_back(&it);
    if (delegate_.create) {
        Widget& c = delegate_.create(it);  // user code
        if (c.parent() != &it)
            throw std::logic_error("wb::ItemDelegate::create must return a child it added to the item");
        it.content_ = &c;
        ViewItem* self = &it;
        it.contentGone_ = c.destroyed.connect([self] { self->content_ = nullptr; });
    }
    return it;
}

void ItemView::bindOne(ViewItem& item, std::size_t index) {
    item.index_ = index;
    item.key_ = keyAt(index);
    item.depth_ = depthAt(index);
    item.stale_ = false;
    if (!item.visible()) item.setVisible(true);
    const std::uint64_t gen = gen_;
    bindItem(item, index);  // user code
    if (interrupted(gen)) {
        // The model changed while it was read (a lazy model appending rows): the delegate has
        // not run, so the item binds again in the next pass.
        if (item.index_ != npos) item.stale_ = true;
        return;
    }
    if (delegate_.bind && item.content_) delegate_.bind(item, *item.content_);
}

// Runs from afterLayout() only (inside the layout's dispatch scope, so every removal user code
// asks for is deferred and every item stays alive throughout).
void ItemView::bindRows() {
    if (binding_) return;
    struct Reset {
        bool& b;
        ~Reset() { b = false; }
    } reset{binding_};
    binding_ = true;

    const std::uint64_t gen = gen_;
    const std::size_t hi = std::min(range_.second, count_);
    const std::size_t lo = std::min(range_.first, hi);
    // The rows already bound, and the items free to take: those that left the range (visible)
    // first, then the parked ones. Items keeping a row for focus or a capture are neither.
    std::unordered_map<std::size_t, ViewItem*> bound;
    // orphans: visible items whose row went while focus or a capture is inside them; parked,
    // never reused in this pass.
    std::vector<ViewItem*> spare, parked, orphans;
    for (ViewItem* it : pool_) {
        if (removalPendingFor(*it)) {
            unbind(*it);  // user code removed it: its row binds another item
            continue;
        }
        const bool hasRow = it->index_ < count_;
        if (hasRow && it->index_ >= lo && it->index_ < hi) {
            bound[it->index_] = it;
            continue;
        }
        if (pinned(*it)) {
            if (!hasRow) orphans.push_back(it);
            continue;
        }
        (it->visible() ? spare : parked).push_back(it);
    }
    // Reversed, so pop_back takes them in pool order.
    std::reverse(spare.begin(), spare.end());
    std::reverse(parked.begin(), parked.end());
    auto take = [&]() -> ViewItem& {
        std::vector<ViewItem*>& from = !spare.empty() ? spare : parked;
        if (from.empty()) return createItem();
        ViewItem* it = from.back();
        from.pop_back();
        return *it;
    };

    bool stopped = false;
    for (std::size_t i = lo; i < hi && !stopped; ++i) {
        auto found = bound.find(i);
        ViewItem* it = found != bound.end() ? found->second : nullptr;
        if (it && (!it->stale_ || pinned(*it))) continue;
        if (!it) {
            it = &take();  // may run the delegate's create
            if (interrupted(gen)) {
                stopped = true;
                break;
            }
        }
        bindOne(*it, i);
        stopped = interrupted(gen);
    }
    if (removalPendingFor(*this) || !window()) return;
    if (stopped) {
        // The books changed under the binds (a handler changed the model): bind again after the
        // next layout round, and place what is bound now.
        requestAfterLayout();
    } else {
        // Park what was not taken. Hiding may run user code (blurred), so stop if it changes
        // anything.
        for (auto* list : {&orphans, &spare, &parked}) {
            for (ViewItem* it : *list) {
                if (removalPendingFor(*it)) continue;
                unbind(*it);
                // A parked item that held focus hands it to the view (its row is gone), so the
                // keyboard stays in the list.
                if (it->visible() && focusWithin(*it)) {
                    focus();
                    if (interrupted(gen)) {
                        if (!removalPendingFor(*this) && window()) requestAfterLayout();
                        return;
                    }
                }
                if (it->visible()) it->setVisible(false);
                if (interrupted(gen)) {
                    if (!removalPendingFor(*this) && window()) requestAfterLayout();
                    return;
                }
            }
        }
        // Parked items beyond twice the rows needed go.
        const std::size_t limit = 2 * (hi - lo);
        for (std::size_t i = pool_.size(); i-- > 0 && pool_.size() > limit;) {
            ViewItem* it = pool_[i];
            if (it->visible() || it->index_ != npos) continue;
            pool_.erase(pool_.begin() + static_cast<std::ptrdiff_t>(i));
            it->view_ = nullptr;
            it->remove();  // deferred: runs no user code now
        }
        if (delegate_.create) orderItems();
    }
    // Shown in this update: placed at once, hover refreshed after the layout step.
    placeContent(contentBoxNow());
    if (!translateChildren({})) invalidateLayout();  // a popup anchored inside follows at layout
}

void ItemView::orderItems() {
    std::vector<ViewItem*> order;
    order.reserve(pool_.size());
    for (ViewItem* it : pool_)
        if (it->index_ != npos && !removalPendingFor(*it)) order.push_back(it);
    std::sort(order.begin(), order.end(), [](const ViewItem* a, const ViewItem* b) { return a->index_ < b->index_; });
    for (ViewItem* it : pool_)
        if (it->index_ == npos && !removalPendingFor(*it)) order.push_back(it);
    // A same-parent move is immediate and keeps focus, hover, captures and requests; only the
    // items out of place move (one per recycled row on a scroll step).
    for (std::size_t k = 0; k < order.size(); ++k) {
        const auto kids = children();
        if (k < kids.size() && kids[k].get() == order[k]) continue;
        order[k]->moveTo(*this, k);
    }
}

void ItemView::forget(ViewItem& item) { std::erase(pool_, &item); }

void ItemView::itemsInserted(std::size_t first, std::size_t n) {
    if (n == 0) return;
    first = std::min(first, count_);
    count_ += n;
    for (ViewItem* it : pool_) {
        if (it->index_ == npos || it->index_ < first) continue;
        it->index_ += n;
        it->key_ = keyAt(it->index_);
    }
    ++gen_;
    invalidateLayout();
}

void ItemView::itemsRemoved(std::size_t first, std::size_t n) {
    if (n == 0 || first >= count_) return;
    n = std::min(n, count_ - first);
    count_ -= n;
    for (ViewItem* it : pool_) {
        if (it->index_ == npos || it->index_ < first) continue;
        if (it->index_ < first + n) {
            unbind(*it);  // parked by the next afterLayout
        } else {
            it->index_ -= n;
            it->key_ = keyAt(it->index_);
        }
    }
    ++gen_;
    invalidateLayout();
}

void ItemView::itemsChanged(std::size_t first, std::size_t n) {
    bool any = false;
    for (ViewItem* it : pool_) {
        if (it->index_ == npos || it->index_ < first || it->index_ - first >= n) continue;
        it->stale_ = true;
        any = true;
    }
    if (!any) return;
    ++gen_;
    requestAfterLayout();
}

void ItemView::itemsReset(std::size_t newCount) {
    count_ = newCount;
    for (ViewItem* it : pool_) {
        if (it->index_ == npos) continue;
        if (it->index_ >= newCount) unbind(*it);
        else it->stale_ = true;
    }
    ++gen_;
    invalidateLayout();
}

}  // namespace wb
