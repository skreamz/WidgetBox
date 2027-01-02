// ItemView: pooled, virtualized rows (ViewItem) over a ScrollArea.
#include "widgetbox/item_view.hpp"

#include <algorithm>
#include <exception>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>

#include "block_move.hpp"
#include "icon_paint.hpp"
#include "layout_detail.hpp"
#include "row_heights.hpp"
#include "skin_paint.hpp"
#include "type_ahead.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/text_field.hpp"

namespace wb {

namespace {

constexpr std::array<std::string_view, 1> kItemParts{"branch"};
// "track" was appended in 3d: the indices of the earlier parts never change.
// "refresh" (batch 9) appended: ScrollArea's pull-to-refresh indicator.
constexpr std::array<std::string_view, 4> kViewParts{"thumb", "dropIndicator", "track", "refresh"};
constexpr float kDefaultIndicatorWidth = 2;  // a line's thickness without a borderWidth
constexpr float kIconGap = 6;  // between a row's icon and its text
constexpr float kInf = std::numeric_limits<float>::infinity();

float finiteOr0(float v) { return std::isfinite(v) ? v : 0.f; }
float positiveOr0(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

Rect outset(Rect r, float by) { return {r.x - by, r.y - by, r.w + 2 * by, r.h + 2 * by}; }

constexpr std::string_view kInactive = "inactive";

Rect unite(Rect a, Rect b) {
    const float x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
    const float x1 = std::max(a.x + a.w, b.x + b.w), y1 = std::max(a.y + a.h, b.y + b.h);
    return {x0, y0, x1 - x0, y1 - y0};
}

}  // namespace

// ---- ViewItem ----

// Created hidden and shown by bindOne without the appear trigger: a row the view adds while
// scrolling is not a new appearance (rows appear only with their view).
ViewItem::ViewItem(Passkey, std::string_view type) : type_(type) { setVisible(false, Transition::Immediate); }

ViewItem::~ViewItem() {
    if (view_) view_->forget(*this);
}

ViewItem& ViewItem::setText(std::string text) {
    if (text == text_) return *this;
    text_ = std::move(text);
    invalidatePaint();
    return *this;
}

ViewItem& ViewItem::setTextDirection(TextDirection d) {
    if (direction_ == d) return *this;
    direction_ = d;
    if (!binding_) invalidatePaint();  // bindOne asks once it knows what the row ends up with
    return *this;
}

ViewItem& ViewItem::setIcon(std::optional<Icon> icon) {
    if (icon == icon_) return *this;
    icon_ = std::move(icon);
    invalidatePaint();
    return *this;
}

ViewItem& ViewItem::setCells(std::vector<Cell> cells) {
    swapCells(cells);
    return *this;
}

void ViewItem::swapCells(std::vector<Cell>& cells) {
    auto same = [](const Cell& a, const Cell& b) {
        return a.text == b.text && a.icon == b.icon && a.x == b.x && a.w == b.w && a.align == b.align &&
               a.widget == b.widget;
    };
    const auto sameAsMine = [&](auto equal) {
        return cells.size() == cells_.size() && std::equal(cells.begin(), cells.end(), cells_.begin(), equal);
    };
    if (sameAsMine(same)) return;
    // The connections are by index: they hold while each cell keeps its widget.
    if (!sameAsMine([](const Cell& a, const Cell& b) { return a.widget == b.widget; })) {
        std::vector<ScopedConnection> gone;
        gone.reserve(cells.size());
        for (std::size_t i = 0; i < cells.size(); ++i) {
            if (!cells[i].widget) {
                gone.emplace_back();
                continue;
            }
            gone.push_back(cells[i].widget->destroyed.connect([this, i] {
                if (i < cells_.size()) cells_[i].widget = nullptr;
            }));
        }
        cellGone_ = std::move(gone);
    }
    cells_.swap(cells);
    invalidatePaint();
    arrangeCells(bounds());
}

bool ViewItem::cellsFromRight() const { return view_ ? view_->fromRight() : fromRight_; }

Rect ViewItem::cellBox(Rect r, const Cell& c) const {
    return detail::mirrorIf(cellsFromRight(), r, {r.x + finiteOr0(c.x), r.y, positiveOr0(c.w), r.h});
}

Rect ViewItem::cellInner(Rect r, const Cell& c) const {
    const Rect box = cellBox(r, c);
    const Rect in = box.inset(style().padding);  // left to right
    return detail::mirrorIf(cellsFromRight(), box, {in.x, in.y, std::max(0.f, in.w), std::max(0.f, in.h)});
}

void ViewItem::arrangeCells(Rect r) {
    if (content_) return;  // a row delegate's content takes precedence
    for (const Cell& c : cells_)
        if (c.widget && c.widget->visible()) c.widget->arrangeCached(cellInner(r, c));
}

std::span<const std::string_view> ViewItem::styleParts() const { return kItemParts; }

void ViewItem::focusWithinChanged(bool inside) {
    if (inside || !view_) return;
    // A row kept for focus (its content changed, or it scrolled out of range) is bound or
    // parked by the next afterLayout().
    const auto [first, last] = view_->range_;
    if (stale_ || index_ == npos || index_ < first || index_ >= last) {
        try {
            view_->requestAfterLayout();
        } catch (...) {
            // Out of memory: the row rebinds at the next layout instead (it must not throw).
        }
    }
}

Rect ViewItem::placed(Rect row, Rect r) const { return detail::mirrorIf(fromRight_, row, r); }

Rect ViewItem::innerBox(Rect r) const { return placed(r, innerFromLeft(r)); }

Rect ViewItem::innerFromLeft(Rect r) const {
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
    fromRight_ = detail::rtl(*this);
    if (content_ && content_->visible()) content_->arrangeCached(innerBox(r));
    arrangeCells(r);
}

bool ViewItem::ringShows() const {
    if (!current_ || !view_ || !view_->hasAnyFocus() || !window() || !window()->focusVisible()) return false;
    const Style& s = style();
    const FocusRing& fr = s.focusRing;
    return (fr.color.a > 0 || s.focusRingSkin) && fr.width > 0.f && std::isfinite(fr.width) &&
           std::isfinite(fr.offset);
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
    if (ringShows()) detail::paintFocusRing(p, *this, 0, bounds(), style().radius, style());
}

void ViewItem::paintContent(Painter& p) {
    if (branch_ != Branch::Leaf && view_) {
        // A chevron: pointing to the row's end while collapsed, down while expanded.
        const Rect r = view_->branchRect(*this);
        if (r.w > 0 && r.h > 0) {
            const float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, a = std::min(r.w, r.h) * 0.25f;
            // Part "branch"'s mark, over the square around the chevron (2a either way round).
            const Style& bs = partStyle(0);
            const Color c = bs.foreground;
            const Rect box{cx - a, cy - a, 2 * a, 2 * a};
            if (branch_ == Branch::Collapsed) {
                detail::paintEndArrow(p, *this, 1, box, bs, [&] {
                    const Vec2 pts[] = {{cx - a * 0.5f, cy - a}, {cx + a * 0.5f, cy}, {cx - a * 0.5f, cy + a}};
                    p.strokePolyline(pts, 1.5f, c);
                });
            } else {
                detail::paintMark(p, *this, 1, box, bs, [&] {
                    const Vec2 pts[] = {{cx - a, cy - a * 0.5f}, {cx, cy + a * 0.5f}, {cx + a, cy - a * 0.5f}};
                    p.strokePolyline(pts, 1.5f, c);
                });
            }
        }
    }
    if (content_) return;
    const Style& s = style();
    if (!cells_.empty()) {
        const Rect b = bounds();
        const bool right = cellsFromRight();
        // In a row that reads another way than its view, icons and texts turn as the view does.
        const Widget& reader = view_ && right != detail::rtl(*this) ? static_cast<const Widget&>(*view_) : *this;
        for (const Cell& c : cells_) {
            if (c.widget) continue;
            const Rect clip = cellBox(b, c);
            if (!(clip.w > 0) || !(clip.h > 0)) continue;
            const Rect in = cellInner(b, c);
            float x = in.x, w = in.w;  // left to right inside `in`
            p.pushClip(clip);
            if (c.icon) {
                const float size = ItemView::kIconSize;
                if (c.icon->texture != TextureId::Invalid) {
                    const Rect dst = detail::mirrorIf(right, in, {x, in.y + (in.h - size) * 0.5f, size, size});
                    detail::paintIcon(p, reader, *c.icon, dst, s.foreground);
                }
                x += size + kIconGap;
                w = std::max(0.f, in.x + in.w - x);
            }
            TextOptions opts;
            opts.maxWidth = w;
            opts.elide = true;
            opts.direction = direction_;
            detail::paintText(p, reader, s, c.text, detail::mirrorIf(right, in, {x, in.y, w, in.h}), s.foreground, opts,
                              c.align);
            p.popClip();
        }
        return;
    }
    if (itemLayout_ == Layout::Tile) {
        paintTile(p);
        return;
    }
    if (icon_ && icon_->texture != TextureId::Invalid) {
        const Rect box = innerFromLeft(bounds());
        const float size = ItemView::kIconSize;
        const Rect dst = placed(bounds(), {box.x, box.y + (box.h - size) * 0.5f, size, size});
        detail::paintIcon(p, *this, *icon_, dst, s.foreground);
    }
    const Rect box = textBox(bounds());
    TextOptions opts;
    opts.maxWidth = box.w;
    opts.elide = true;
    opts.direction = direction_;
    detail::paintText(p, *this, text_, box, s.foreground, opts);
}

Rect ViewItem::textBox(Rect r) const {
    if (itemLayout_ == Layout::Tile) {
        // One line below the top square (paintTile).
        const Rect in = tileBox(r);
        const float w = std::max(0.f, in.w), h = std::max(0.f, in.h);
        const float side = std::min(w, h);
        return {in.x, in.y + side, w, h - side};
    }
    const Rect box = innerFromLeft(r);
    const float x = icon_ ? box.x + ItemView::kIconSize + kIconGap : box.x;
    return placed(r, {x, box.y, std::max(0.f, box.x + box.w - x), box.h});
}

Rect ViewItem::tileBox(Rect r) const { return placed(r, r.inset(style().padding)); }

void ViewItem::paintTile(Painter& p) {
    const Style& s = style();
    const Rect b = bounds();
    const Rect in = tileBox(b);
    if (!(in.w > 0)) return;
    const float inH = std::max(0.f, in.h);
    // The top square: as wide as the content box (as tall, at most, as the box).
    const float side = std::min(in.w, inH);
    if (icon_ && icon_->texture != TextureId::Invalid && side > 0) {
        float w = side, h = side;
        const Size n = icon_->size;
        if (std::isfinite(n.w) && std::isfinite(n.h) && n.w > 0 && n.h > 0) {
            const float k = std::min(side / n.w, side / n.h);  // Contain
            w = n.w * k;
            h = n.h * k;
        }
        const Rect dst{in.x + (in.w - w) * 0.5f, in.y + (side - h) * 0.5f, w, h};
        detail::paintIcon(p, *this, *icon_, dst, s.foreground);
    }
    // The text on one line below the square, centred; it may run into the bottom padding.
    const Rect box = textBox(b);
    const Rect clip{box.x, box.y, box.w, std::max(0.f, b.y + b.h - box.y)};
    TextOptions opts;
    opts.maxWidth = in.w;
    opts.elide = true;
    opts.direction = direction_;
    detail::paintText(p, *this, text_, box, s.foreground, opts, Align::Center, clip);
}

std::optional<TooltipSpot> ViewItem::elidedTextAt(Vec2 p) const {
    if (content_) return std::nullopt;  // a delegate's content: nothing to tell
    const Rect b = bounds();
    if (!cells_.empty()) {
        for (std::size_t i = 0; i < cells_.size(); ++i) {
            const Cell& c = cells_[i];
            const Rect box = cellBox(b, c);
            if (!box.contains(p)) continue;
            if (c.widget) return std::nullopt;
            const Rect in = cellInner(b, c);
            float w = in.w;
            if (c.icon) w = std::max(0.f, in.w - ItemView::kIconSize - kIconGap);
            if (!textElided(i, c.text, w)) return std::nullopt;
            return TooltipSpot{c.text, box};
        }
        return std::nullopt;
    }
    float w = 0;
    if (itemLayout_ == Layout::Tile) {
        w = std::max(0.f, b.inset(style().padding).w);
    } else {
        const Rect box = innerBox(b);
        w = box.w;
        if (icon_) w = std::max(0.f, box.w - ItemView::kIconSize - kIconGap);
    }
    if (!textElided(npos, text_, w)) return std::nullopt;
    return TooltipSpot{text_, b};
}

bool ViewItem::textElided(std::size_t cell, const std::string& text, float width) const {
    if (text.empty()) return false;
    const Style& s = style();
    const std::uint64_t epoch = window() ? window()->layoutEpoch() : 0;
    if (const ElideMemo* m = elideMemo_ ? &*elideMemo_ : nullptr;
        m && m->cell == cell && m->width == width && m->fontSize == s.fontSize && m->epoch == epoch &&
        m->family == s.fontFamily && m->weight == s.fontWeight && m->italic == s.fontItalic &&
        std::bit_cast<std::uint32_t>(m->letterSpacing) == std::bit_cast<std::uint32_t>(s.letterSpacing) &&
        m->text == text)
        return m->elided;
    const bool elided = detail::measureText(*this, text, TextOptions{}).w > width;
    elideMemo_ =
        ElideMemo{cell, text, width, s.fontSize, s.fontFamily, epoch, elided, s.fontWeight, s.fontItalic, s.letterSpacing};
    return elided;
}

// ---- ItemView ----

ItemView::ItemView(std::string_view itemType) : itemType_(itemType) {}

ItemView::~ItemView() {
    // The items are destroyed after this destructor (by ~Widget) on a plain destruction.
    for (ViewItem* it : pool_) it->view_ = nullptr;
    releaseEditor();
}

ItemView& ItemView::setRowHeight(float h) {
    h = positiveOr0(h);
    if (h == fixedRowHeight_) return *this;
    fixedRowHeight_ = h;
    invalidateLayout();
    return *this;
}

ItemView& ItemView::setVisibleRows(float rows) {
    rows = positiveOr0(rows);
    if (rows == visibleRows_) return *this;
    visibleRows_ = rows;
    invalidateLayout();
    return *this;
}

float ItemView::rowHeight() const {
    if (fixedRowHeight_ > 0) return fixedRowHeight_;
    const Style s = resolveStyle(itemType_, "", {});
    float line = 0;
    float minRow = 0;
    if (Context* ctx = context()) {
        minRow = ctx->scalePreset().minTargetSize;
        const float scale = ctx->userScale() * (window() ? window()->dpiScale() : 1.0f);
        line = positiveOr0(ctx->fonts().metricsFor(detail::fontKeyOf(*this, s), s.fontSize, scale).lineHeight);
    }
    return std::max(std::max(line, kIconSize) + positiveOr0(s.padding.top) + positiveOr0(s.padding.bottom), minRow);
}

ItemView& ItemView::setDelegate(ItemDelegate d) {
    // Rows with a delegate's content are not edited in place.
    std::optional<Context::DispatchGuard> guard;
    if (edit_ && d.create) {
        if (Context* c = context()) guard.emplace(*c);
        cancelEditor();  // user code
    }
    // Content that holds focus goes with its item: the view takes focus first, so the keyboard
    // stays in the list (as when a focused row is parked). User code: focused and blurred.
    for (ViewItem* it : pool_)
        if (focusWithin(*it)) {
            focus();
            break;
        }
    delegate_ = std::move(d);
    // Every item goes (its content is the old delegate's); the next layout builds new ones.
    pool_.clear();
    if (measuresRows()) ++heights_->measure->gen;  // the heights were the old content's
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
        next->remove(Transition::Immediate);  // deferred while dispatching
    }
    invalidateLayout();
    return *this;
}

Rect ItemView::contentBoxNow() const {
    Rect cb = contentBox();
    // Rows of different heights have the places the next arrange gives them already: the ones on
    // screen stay under the pointer while rows above them change.
    if (heights_ && heights_->anchor)
        cb.y = contentViewport().y - (placementOffset().y - scrollOffset().y + anchoredOffset());
    return cb;
}

Rect ItemView::placed(Rect box, Rect r) const { return detail::mirrorIf(fromRight(), box, r); }

Rect ItemView::placedInRow(const ViewItem& item, Rect r) { return item.placed(item.bounds(), r); }

Rect ItemView::placedItem(std::size_t index, Rect contentBox) const {
    return placed(contentBox, itemBox(index, contentBox));
}

Rect ItemView::itemRect(std::size_t index) const { return placedItem(index, contentBoxNow()); }

std::optional<std::size_t> ItemView::indexAt(Vec2 p) const {
    if (!bounds().contains(p) || count_ == 0) return std::nullopt;
    const Rect cb = contentBoxNow();
    if (heights_) {
        const std::optional<std::size_t> i = rowAtHeight(p.y, cb);
        return i && p.x >= cb.x && p.x < cb.x + cb.w ? i : std::nullopt;
    }
    auto [first, last] = visibleRange(cb, {p.x, p.y, 0, 0});
    last = std::min(std::max(last, first + 1), count_);
    for (std::size_t i = first; i < last; ++i)
        if (placedItem(i, cb).contains(p)) return i;
    return std::nullopt;
}

ItemView& ItemView::scrollToIndex(std::size_t index, RevealAlign align) {
    requestReveal(index, align, true);
    return *this;
}

void ItemView::requestReveal(std::size_t index, RevealAlign align, bool animate) {
    stopFling();  // a running scroll animation too: the new reveal retargets it at the arrange
    reveal_ = Reveal{index, std::nullopt, align, animate};
    recordRevealKey();
    invalidateLayout();
}

void ItemView::recordRevealKey() {
    if (reveal_) reveal_->key = reveal_->index < count_ ? std::optional<ItemKey>{keyAt(reveal_->index)} : std::nullopt;
}

void ItemView::endReveal() {
    if (reveal_ && reveal_->placed) stopScrollAnimation();
    reveal_.reset();
}

ViewItem* ItemView::boundAt(std::size_t index) const {
    if (index >= count_) return nullptr;
    for (ViewItem* it : pool_)
        if (it->index_ == index) return it;
    return nullptr;
}

ViewItem* ItemView::itemAt(std::size_t index) const { return boundAt(index); }

std::optional<TooltipSpot> ItemView::tooltipAt(Vec2 p) const {
    if (overEditor(p)) return std::nullopt;  // the row's text is not what shows there
    const std::optional<std::size_t> index = indexAt(p);
    if (!index) return std::nullopt;
    const ViewItem* item = boundAt(*index);
    if (!item || !item->visible()) return std::nullopt;
    std::optional<TooltipSpot> spot = item->elidedTextAt(p);
    // The part of the row (cell) that shows: the viewport clips it.
    if (spot) spot->anchor = spot->anchor.intersect(item->visibleBounds());
    return spot;
}

bool ItemView::focusWithin(const ViewItem& item) const {
    if (Window* w = window())
        for (const Widget* x = w->focusedWidget(); x; x = x->parent())
            if (x == &item) return true;
    return false;
}

bool ItemView::itemEnabled(std::size_t index) const {
    if (index >= count_) return false;
    if (behindModel()) {  // the model may have another row there
        const ViewItem* item = boundAt(index);
        return !item || !item->off_;
    }
    return keyEnabled(keyAt(index));
}

bool ItemView::shownEnabled(std::size_t index) const {
    const ViewItem* item = boundAt(index);
    return item && !item->askEnabled_ ? !item->off_ : itemEnabled(index);
}

bool ItemView::usable(std::size_t index) const {
    const Window* const win = window();
    const std::uint64_t gen = gen_;
    return itemEnabled(index) && gen == gen_ && !gone(win);
}

std::optional<std::size_t> ItemView::nearestEnabled(std::size_t from, bool forward, std::size_t stride) const {
    const Window* const win = window();
    const std::uint64_t gen = gen_;
    const auto search = [&](bool down, std::size_t step) -> std::optional<std::size_t> {
        for (std::size_t i = from; i < count_ && gen == gen_; i = down ? i + step : i - step) {
            if (itemEnabled(i)) return gen == gen_ && !gone(win) ? std::optional<std::size_t>{i} : std::nullopt;
            if (!down && i < step) break;
        }
        return std::nullopt;
    };
    for (const bool down : {forward, !forward}) {
        if (stride > 1)
            if (const std::optional<std::size_t> i = search(down, stride)) return i;
        if (const std::optional<std::size_t> i = search(down, 1)) return i;
    }
    return std::nullopt;
}

Widget* ItemView::pressTarget(Widget* hit) {
    if (!hit || hit->enabled()) return hit;
    for (Widget* w = hit; w; w = w->parent()) {
        const auto* item = dynamic_cast<const ViewItem*>(w);
        if (item && item->off_ && item->view_ && item->view_->enabled()) return item->view_;
    }
    return nullptr;
}

void ItemView::setRowOff(ViewItem& item, bool off) {
    // Only when the model's answer changes: an app may have disabled the item itself.
    if (item.off_ == off) return;
    item.off_ = off;
    item.setEnabled(!off);
}

bool ItemView::askPinnedRows() {
    const std::uint64_t gen = gen_;
    for (std::size_t i = 0; i < pool_.size(); ++i) {
        ViewItem& item = *pool_[i];
        if (!item.askEnabled_ || item.index_ >= count_ || !pinned(item)) continue;
        const bool off = !keyEnabled(item.key_);  // user code
        if (interrupted(gen)) return false;
        item.askEnabled_ = false;
        if (off == item.off_) continue;
        if (off && focusWithin(item)) {
            focus();  // the keyboard stays in the view (user code)
            if (interrupted(gen)) {
                item.askEnabled_ = true;
                return false;
            }
        }
        setRowOff(item, off);  // user code
        if (interrupted(gen)) return false;
    }
    return true;
}

void ItemView::letGoOfDisabled() {
    if (!askHeld_ || behindModel() || (edit_ && edit_->committing)) return;
    askHeld_ = false;
    const std::uint64_t gen = gen_;
    if (editing() && !keyEnabled(edit_->key)) cancelEditor();  // user code
    if (interrupted(gen)) {
        askHeld_ = true;  // the drag is still to be looked at
        return;
    }
    for (const ItemKey k : draggedKeys()) {
        const std::optional<std::size_t> i = indexOfKey(k);
        const bool off = i && *i < count_ && !keyEnabled(k);  // user code
        if (interrupted(gen)) return;
        if (!off) continue;
        if (Context* c = context(); c && activeDraggedItems()) c->cancelDrag();  // user code
        return;
    }
}

bool ItemView::pinned(const ViewItem& item) const { return focusWithin(item) || item.captureWithin(); }

Size ItemView::contentExtent(Size viewport) const {
    return {std::isfinite(viewport.w) ? std::max(viewport.w, 0.f) : 0.f,
            heights_ ? static_cast<float>(heights_->index.total()) : static_cast<float>(count_) * rh_};
}

Rect ItemView::itemBox(std::size_t index, Rect contentBox) const {
    if (heights_)
        return {contentBox.x, static_cast<float>(static_cast<double>(contentBox.y) + heights_->index.offset(index)),
                contentBox.w, heightOf(index)};
    return {contentBox.x, contentBox.y + static_cast<float>(index) * rh_, contentBox.w, rh_};
}

std::pair<std::size_t, std::size_t> ItemView::visibleRange(Rect contentBox, Rect viewport) const {
    if (heights_) {
        const double from = static_cast<double>(viewport.y) - static_cast<double>(contentBox.y);
        const double to = from + static_cast<double>(viewport.h);
        if (!std::isfinite(from) || !std::isfinite(to)) return {0, 0};
        const std::size_t start = heights_->index.indexAt(from);
        std::size_t end = heights_->index.indexAt(to);
        if (end < count_ && heights_->index.offset(end) < to) ++end;
        return {start, std::max(start, end)};
    }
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

Rect ItemView::outsideRect(float h) const {
    const Rect b = bounds();
    if (!(h > 0)) h = rh_ > 0 ? rh_ : 1.f;
    return {b.x, b.y - h - 1, b.w, h};
}

float ItemView::visibleRowsExtent(float rows, float /*width*/) const { return rows * rh_; }

Size ItemView::measureContent(Size available) {
    useRowHeight();
    measuredWidth_ = std::isfinite(available.w) ? available.w : 0.f;
    return contentExtent({measuredWidth_, available.h});
}

Size ItemView::measure(Size available) {
    if (!(visibleRows_ > 0)) return ScrollArea::measure(available);
    // The view is as tall as its visible rows plus a gutter's room below them, the content
    // measured at the width it will be laid out at (the width less the room beside it).
    const auto measureWith = [&](Vec2 room) {
        const float w = scrollsHorizontally() ? kInf : (std::isfinite(available.w) ? std::max(available.w - room.x, 0.f) : available.w);
        const Size m = measureContent({w, kInf});
        // Along an unbounded width the rows are those of the width measureContent sized them for.
        return std::pair{m, visibleRowsExtent(visibleRows_, std::isfinite(w) ? w : measuredWidth_)};
    };
    Vec2 room = stableRoom();
    auto [m, rows] = measureWith(room);
    if (scrollbarGutter() == ScrollbarGutter::Auto) {
        // Auto keeps the vertical bar's room when the content has more than the visible rows (the
        // view will scroll), and the horizontal bar's when it is wider than the view, or wider than
        // what the vertical room leaves. The horizontal room goes below the rows, so it never
        // makes the view scroll vertically.
        const bool v = scrollsVertically() && m.h > rows;
        bool h = scrollsHorizontally() && m.w > available.w;
        if (v && !h) h = scrollsHorizontally() && m.w > available.w - kGutterSize;
        if (v || h) {
            room = {v ? kGutterSize : 0.f, h ? kGutterSize : 0.f};
            std::tie(m, rows) = measureWith(room);
        }
    }
    // Not capped at the available height: the rows are the view's natural (and, with
    // LayoutParams::minContent, its minimum) height; the layout decides what it gets.
    // std::min keeps the content's width when available.w is NaN.
    return {std::min(m.w + room.x, available.w), rows + room.y};
}

Rect ItemView::revealBox(const Reveal& rv, Rect contentBox) const {
    // Not reflected: the offsets it is for count from the side where the content starts.
    Rect box = itemBox(rv.index, contentBox);
    if (rv.column)
        if (const auto span = editorSpan(*rv.column)) {
            box.x += span->first;
            box.w = span->second;
        }
    return box;
}

Vec2 ItemView::revealOffsetOf(const Reveal& rv, Rect v, Size ext, RevealAlign alignY) const {
    Vec2 off = pendingScrollOffset();
    // Measured from an offset inside the content (a pending FLT_MAX would swallow the row's
    // position in float rounding).
    off = {std::clamp(off.x, 0.f, std::max(0.f, ext.w - v.w)), std::clamp(off.y, 0.f, std::max(0.f, ext.h - v.h))};
    const Rect box = revealBox(rv, {v.x - off.x, v.y - off.y, std::max(ext.w, v.w), std::max(ext.h, v.h)});
    if (scrollsHorizontally()) off.x = detail::revealAxis(off.x, v.x, v.w, box.x, box.w, rv.align);
    if (scrollsVertically()) off.y = detail::revealAxis(off.y, v.y, v.h, box.y, box.h, alignY);
    return off;
}

void ItemView::arrange(Rect r) {
    if (measuresRows()) measureForArrange(r);  // user code: may end the measuring
    if (measuresRows()) {
        if (!revealRow(r)) keepPlace(r);
        ScrollArea::arrange(r);
        if (measuresRows()) rowsArranged();
        return;
    }
    dropDoneReveal();
    if (heights_) {
        useRowHeight();
        applyAnchor();
    }
    const bool placed = revealKnownRow(r);
    ScrollArea::arrange(r);
    // Content that scrolls the view in its own arrange has ended this reveal, or asked for another
    // that has not started.
    if (placed && reveal_ && reveal_->started) {
        // Only an animation leaves something to follow the row for.
        reveal_->moving = scrollAnimating();
        if (!reveal_->moving) reveal_.reset();
    }
    if (heights_) settleAnchor();
}

bool ItemView::revealKnownRow(Rect r) {
    // It waits for heights still to be asked for: afterLayout() arranges again. And it is kept until
    // an arrange can carry it out: a viewport with a size, and the row there.
    if (!reveal_ || reveal_->index >= count_ || (heights_ && heights_->due > 0)) return false;
    // Placed in the content viewport (the viewport less a scrollbar gutter's room).
    const Rect v = contentViewportIn(r);
    if ((scrollsHorizontally() && !(v.w > 0)) || (scrollsVertically() && !(v.h > 0))) return false;
    useRowHeight();
    Reveal& rv = *reveal_;
    const Size ext = contentExtent({v.w, kInf});
    const std::array<Rect, 2> place{revealBox(rv, {0, 0, std::max(ext.w, v.w), std::max(ext.h, v.h)}),
                                    Rect{v.w, v.h, ext.w, ext.h}};
    // The offset is worked out again only when the row's place changed, so that the layouts a scroll
    // makes on its way do not move its end by rounding.
    if (!rv.started || place != rv.place) {
        RevealAlign align = rv.side.value_or(rv.align);
        if (align == RevealAlign::End && rv.side && place[0].h > v.h) align = RevealAlign::Start;
        const Vec2 off = revealOffsetOf(rv, v, ext, align);
        if (align == RevealAlign::Nearest) {
            // One of the ends, found from where the view was when it was asked.
            const float from = std::clamp(pendingScrollOffset().y, 0.f, std::max(0.f, ext.h - v.h));
            if (off.y != from) rv.side = off.y < from ? RevealAlign::Start : RevealAlign::End;
        }
        rv.heading = off;
        rv.place = place;
    }
    // Clamped by ScrollArea::arrange, which animates it under smooth scrolling.
    if (rv.started && scrollAnimating()) bendScrollAnimation(rv.heading);
    else if (rv.animate && !rv.started) setArrangeReveal(rv.heading);
    else setArrangeOffset(rv.heading);
    rv.started = rv.placed = true;
    rv.gen = gen_;
    return true;
}

void ItemView::settleReveal() {
    if (measuresRows() || !reveal_ || !reveal_->started || scrollAnimating()) return;
    if (behindModel() || (heights_ && heights_->due > 0)) return;  // another layout comes
    if (reveal_->gen == gen_) reveal_.reset();
    else invalidateLayout();  // the rows changed since: it lands once more, on its row
}

// Runs inside arrange and on every offset change: places, never binds.
void ItemView::placeContent(Rect contentBox) {
    if (heights_ && heights_->anchor) contentBox = contentBoxNow();  // a scroll before the arrange
    range_ = wantedRange(contentBox);
    const Rect outside = outsideRect();
    const std::size_t needed = range_.second - range_.first;
    std::size_t ready = 0, parked = 0;
    bool toPark = false;
    for (ViewItem* it : pool_) {
        const bool hasRow = it->index_ < count_;
        if (hasRow && it->index_ >= range_.first && it->index_ < range_.second) {
            it->arrangeCached(placedItem(it->index_, contentBox));
            // A pinned stale item keeps its old content until it lets go (never rebound).
            if (!it->stale_ || pinned(*it)) ++ready;
            continue;
        }
        it->arrangeCached(heights_ && hasRow ? outsideRect(heightOf(it->index_)) : outside);
        if (!it->visible()) ++parked;
        else if (!hasRow || !pinned(*it)) toPark = true;  // left the range or lost its row
    }
    placeEditor();
    if (dropAccepted_) requestAfterLayout();  // renewDropLine()
    // Only once no emission is running: until then there is nothing to do, and the end of one that
    // does not reach the view asks itself (emissionEnded).
    if (missedSignal() || (behindModel() && unheard(emissions_.size()) == 0)) requestAfterLayout();  // catchUp()
    if (heights_ && heights_->due > 0 && !behindModel()) requestAfterLayout();  // askHeights()
    // Binding, parking and trimming wait for afterLayout().
    if (ready < needed || toPark || (parked > 0 && pool_.size() > 2 * needed)) requestAfterLayout();
}

void ItemView::afterLayout() {
    catchUp();  // user code
    if (interrupted(gen_)) return;
    letGoOfDisabled();  // user code
    if (interrupted(gen_)) return;
    flushEdit();  // user code
    if (interrupted(gen_)) return;
    askHeights();  // user code
    if (interrupted(gen_)) return;
    settleReveal();
    ScrollArea::afterLayout();  // the scrolled signal before the rows bind (P21)
    if (interrupted(gen_)) return;
    bindRows();
    if (measuresRows()) measureBoundRows();  // user code: the contents' measure()
    if (!window() || removalPendingFor(*this)) return;
    raiseEditor();
    renewDropLine();
}

bool ItemView::interrupted(std::uint64_t gen) const {
    return gen != gen_ || !window() || removalPendingFor(*this);
}

void ItemView::unbind(ViewItem& item) {
    item.index_ = npos;
    item.stale_ = false;
    item.keyDropped_ = false;
    item.current_ = false;
}

ViewItem& ItemView::createItem() {
    ViewItem& it = add<ViewItem>(ViewItem::Passkey{}, itemType_);
    it.view_ = this;
    pool_.push_back(&it);
    if (!rowsActive()) it.setTag(std::string(kInactive));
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
    item.keyDropped_ = false;
    if (const std::size_t d = depthAt(index); d != item.depth_) {
        item.depth_ = d;
        item.invalidateLayout();  // the content moves with the leading inset
    }
    item.stale_ = item.askEnabled_ = false;
    syncRow(item);  // the looks before the delegate's bind, which may read them
    if (!item.visible()) item.setVisible(true, Transition::Immediate);  // a recycled row: no appear
    const std::uint64_t gen = gen_;
    // The row shown before may have set one: this one's bind starts from Auto, and repaints only when it ends elsewhere.
    struct DirectionReset {
        ViewItem& row;
        TextDirection before;
        explicit DirectionReset(ViewItem& r) : row(r), before(std::exchange(r.direction_, TextDirection::Auto)) {
            row.binding_ = true;
        }
        ~DirectionReset() {
            row.binding_ = false;
            if (row.direction_ != before) row.invalidatePaint();
        }
        DirectionReset(const DirectionReset&) = delete;
        DirectionReset& operator=(const DirectionReset&) = delete;
    } const directionReset(item);
    // The model changed while it was read (a lazy model appending rows): the delegate has not run,
    // so the item binds again in the next pass.
    const auto stopped = [&] {
        if (!interrupted(gen)) return false;
        if (item.index_ != npos) item.stale_ = item.askEnabled_ = true;
        return true;
    };
    try {
        setRowOff(item, !keyEnabled(item.key_));  // user code
        if (stopped()) return;
        bindItem(item, index);  // user code
    } catch (...) {
        // Nothing instead of what the item showed for another row. The row is read again when it
        // changes, or when the rows did meanwhile.
        showText(item, {});
        item.setIcon(std::nullopt);
        for (ViewItem::Cell& c : item.cells_) {
            c.text.clear();
            c.icon.reset();
        }
        if (interrupted(gen) && item.index_ != npos) item.stale_ = item.askEnabled_ = true;
        throw;
    }
    if (stopped()) return;
    if (delegate_.bind && item.content_) delegate_.bind(item, *item.content_);
}

void ItemView::showText(ViewItem& item, std::string_view text) {
    if (text == item.text_) return;
    item.text_.assign(text);
    item.invalidatePaint();
}

struct ItemView::BindLists {
    std::vector<ViewItem*> bound;  // by row, from the first one in range; null: none
    // orphans: visible items whose row went while focus or a capture is inside them; parked,
    // never reused in this pass.
    std::vector<ViewItem*> spare, parked, orphans, order;

    // Held by one pass, and given back however it ends.
    class Use {
    public:
        explicit Use(std::shared_ptr<BindLists>& home)
            : home_(home), lists_(home ? std::exchange(home, nullptr) : std::make_shared<BindLists>()) {
            for (auto* v : {&lists_->bound, &lists_->spare, &lists_->parked, &lists_->orphans, &lists_->order}) v->clear();
        }
        ~Use() { home_ = std::move(lists_); }
        Use(const Use&) = delete;
        Use& operator=(const Use&) = delete;
        BindLists& operator*() const { return *lists_; }

    private:
        std::shared_ptr<BindLists>& home_;
        std::shared_ptr<BindLists> lists_;
    };
};

// Runs from afterLayout() only (inside the layout's dispatch scope, so every removal user code
// asks for is deferred and every item stays alive throughout).
void ItemView::bindRows() {
    if (binding_) return;
    bindOwed_ = behindModel();
    if (bindOwed_) return;  // the rows shown stay as they are until the view has caught up
    struct Reset {
        bool& b;
        ~Reset() { b = false; }
    } reset{binding_};
    binding_ = true;
    rowsReset_ = false;
    if (!askPinnedRows()) {  // user code
        if (!removalPendingFor(*this) && window()) requestAfterLayout();
        return;
    }

    const std::uint64_t gen = gen_;
    const std::size_t hi = std::min(range_.second, count_);
    const std::size_t lo = std::min(range_.first, hi);
    // The rows already bound, and the items free to take: those that left the range (visible)
    // first, then the parked ones. Items keeping a row for focus or a capture are neither.
    const BindLists::Use lists(bindLists_);
    auto& [bound, spare, parked, orphans, order] = *lists;
    bound.assign(hi - lo, nullptr);
    for (ViewItem* it : pool_) {
        if (removalPendingFor(*it)) {
            unbind(*it);  // user code removed it: its row binds another item
            continue;
        }
        const bool hasRow = it->index_ < count_;
        if (hasRow && it->index_ >= lo && it->index_ < hi) {
            bound[it->index_ - lo] = it;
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
        ViewItem* it = bound[i - lo];
        if (it && (!it->stale_ || pinned(*it))) continue;
        if (!it) {
            it = &take();  // may run the delegate's create
            if (interrupted(gen)) {
                stopped = true;
                break;
            }
        }
        try {
            bindOne(*it, i);
        } catch (...) {
            requestAfterLayout();  // for the rows after it
            throw;
        }
        stopped = interrupted(gen) || behindModel();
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
                if (it->visible()) it->setVisible(false, Transition::Immediate);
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
            it->remove(Transition::Immediate);  // deferred: runs no user code now
        }
        if (itemsHoldWidgets()) orderItems(order);
    }
    // Shown in this update: placed at once, hover refreshed after the layout step.
    placeContent(contentBoxNow());
    if (!translateChildren({})) invalidateLayout();  // a popup anchored inside follows at layout
}

void ItemView::orderItems(std::vector<ViewItem*>& order) {
    order.clear();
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
    const std::size_t oldCount = count_;
    count_ += n;
    heightsInserted(first, n);
    for (ViewItem* it : pool_) {
        if (it->index_ == npos) continue;
        if (it->index_ >= first) it->index_ += n;
        it->key_ = keyAt(it->index_);
        it->keyDropped_ = false;
    }
    // List keys shift with their rows; so do the current row, the anchor and pending presses.
    bool selChanged = std::exchange(keysSelChanged_, false);
    if (keysShiftWithRows() && !selection_.empty()) {
        selChanged = selChanged || selection_.ranges().back().last >= first;
        selection_.shiftInserted(first, n);
    }
    auto shift = [&](std::size_t& i) {
        if (i < oldCount && i >= first) i += n;
    };
    shift(cur_);
    shift(anchor_);
    if (pending_) shift(pending_->index);
    if (touch_) shift(touch_->index);
    dragPress_.reset();  // its row may hold other data now: the press drags nothing
    if (keysShiftWithRows()) {
        dragKeysShifted(first, static_cast<std::int64_t>(n));
        shiftFollowed(first, n, true);
    }
    followCheck_ = true;
    ++partsChange_;
    // A current or anchor key shiftKeys dropped: the row stays where its index went.
    const bool curDropped = std::exchange(curKeyDropped_, false) && cur_ < count_;
    if (std::exchange(anchorKeyDropped_, false)) {
        anchor_ = cur_;
        anchorLost_ = true;
    }
    if (reveal_ && reveal_->placed) shift(reveal_->index);
    recordRevealKey();
    ++gen_;
    invalidateLayout();
    curLost_ = curLost_ || curDropped;
    announce(selChanged, curDropped);
}

bool ItemView::setItemCellGeometry(ViewItem& item, std::span<const float> xs, std::span<const float> ws) {
    bool changed = false;
    const std::size_t n = std::min({item.cells_.size(), xs.size(), ws.size()});
    for (std::size_t i = 0; i < n; ++i) {
        ViewItem::Cell& c = item.cells_[i];
        if (c.x == xs[i] && c.w == ws[i]) continue;
        c.x = xs[i];
        c.w = ws[i];
        changed = true;
    }
    if (!changed) return false;
    item.invalidatePaint();
    item.arrangeCells(item.bounds());
    return true;
}

void ItemView::setItemLayout(ViewItem& item, ViewItem::Layout layout) {
    if (item.itemLayout_ == layout) return;
    item.itemLayout_ = layout;
    item.invalidatePaint();
}

void ItemView::setItemBranch(ViewItem& item, ViewItem::Branch b) {
    if (item.branch_ == b) return;
    item.branch_ = b;
    item.invalidatePaint();
}

void ItemView::itemsRemoved(std::size_t first, std::size_t n) { itemsRemoved(first, n, {}, std::nullopt); }

void ItemView::itemsRemoved(std::size_t first, std::size_t n, std::span<const ItemKey> removedKeys,
                            std::optional<std::size_t> currentTo) {
    if (n == 0 || first >= count_) return;
    n = std::min(n, count_ - first);
    const std::size_t oldCount = count_;
    count_ -= n;
    heightsRemoved(first, n);
    for (ViewItem* it : pool_) {
        if (it->index_ == npos) continue;
        if (it->index_ >= first && it->index_ < first + n) {
            unbind(*it);  // parked by the next afterLayout
            continue;
        }
        if (it->index_ >= first) it->index_ -= n;
        it->key_ = keyAt(it->index_);
        it->keyDropped_ = false;
    }
    bool selChanged = std::exchange(keysSelChanged_, false);
    if (keysShiftWithRows() && !selection_.empty()) {
        selChanged = selChanged || selection_.ranges().back().last >= first;
        selection_.shiftRemoved(first, n);
    }
    if (!keysShiftWithRows() && !selection_.empty() && !removedKeys.empty()) {
        // Stable keys: the removed ones leave, as runs of consecutive keys (ids handed out in
        // order are mostly consecutive), each O(log ranges) to test.
        std::vector<ItemKey> keys(removedKeys.begin(), removedKeys.end());
        std::sort(keys.begin(), keys.end());
        for (std::size_t i = 0; i < keys.size();) {
            std::size_t j = i;
            while (j + 1 < keys.size() && keys[j + 1] - keys[j] <= 1) ++j;
            const ItemKey a = keys[i], b = keys[j];
            const auto r = selection_.ranges();
            auto it = std::lower_bound(r.begin(), r.end(), a,
                                       [](const ItemSelection::Range& x, ItemKey k) { return x.last < k; });
            if (it != r.end() && it->first <= b) {
                selection_.remove(a, b);
                selChanged = true;
            }
            i = j + 1;
        }
    }
    // A removed current row moves to `currentTo`, else the row now at its index, else the last
    // row; announce() goes on from there to an enabled one. A current key shiftKeys dropped counts as
    // removed.
    bool moved = std::exchange(curKeyDropped_, false) && cur_ < oldCount;
    curLost_ = curLost_ || moved;
    if (cur_ < oldCount && cur_ >= first) {
        if (cur_ >= first + n) {
            cur_ -= n;
        } else {
            moved = true;
            curLost_ = !(currentTo && *currentTo < count_);
            if (!curLost_) cur_ = *currentTo;
            else cur_ = count_ == 0 ? npos : std::min(cur_, count_ - 1);
        }
    }
    if (anchor_ < oldCount && anchor_ >= first) {
        anchorLost_ = anchorLost_ || anchor_ < first + n;
        anchor_ = anchor_ >= first + n ? anchor_ - n : cur_;
    }
    if (std::exchange(anchorKeyDropped_, false)) {
        anchor_ = cur_;
        anchorLost_ = true;
    }
    auto fix = [&](auto& press) {
        if (!press || press->index < first) return;
        if (press->index < first + n) press.reset();
        else press->index -= n;
    };
    fix(pending_);
    fix(touch_);
    dragPress_.reset();
    if (keysShiftWithRows()) {
        dragKeysShifted(first, -static_cast<std::int64_t>(n));
        shiftFollowed(first, n, false);
    }
    followCheck_ = true;
    ++partsChange_;
    if (reveal_ && reveal_->placed && reveal_->index >= first) {
        if (reveal_->index < first + n) endReveal();
        else reveal_->index -= n;
    }
    recordRevealKey();
    ++gen_;
    invalidateLayout();
    announce(selChanged, moved);
}

void ItemView::itemsChanged(std::size_t first, std::size_t n) {
    if (edit_ || activeDraggedItems()) {
        askHeld_ = true;
        requestAfterLayout();
    }
    bool any = false;
    for (ViewItem* it : pool_) {
        if (it->index_ == npos || it->index_ < first || it->index_ - first >= n) continue;
        it->stale_ = it->askEnabled_ = true;
        any = true;
    }
    if (!any) return;
    ++gen_;
    requestAfterLayout();
}

void ItemView::itemsReset(std::size_t newCount) {
    count_ = newCount;
    heightsReset();
    for (ViewItem* it : pool_) {
        if (it->index_ == npos) continue;
        if (it->index_ >= newCount) {
            unbind(*it);
            continue;
        }
        it->key_ = keyAt(it->index_);
        it->keyDropped_ = false;
        it->stale_ = it->askEnabled_ = true;
    }
    rowsReset_ = true;
    // Every row may be another: no selection, no current row.
    const bool selChanged = !selection_.empty();
    selection_.clear();
    cur_ = anchor_ = npos;
    curLost_ = anchorLost_ = false;
    pending_.reset();
    touch_.reset();
    touchDrag_.reset();
    dragPress_.reset();
    lastPress_.reset();
    keysSelChanged_ = curKeyDropped_ = anchorKeyDropped_ = false;
    typed_.clear();
    // A pending reveal's row may hold other data now. One that is under way goes on to its key,
    // while the model has it.
    std::optional<std::size_t> to;
    if (reveal_ && reveal_->placed && reveal_->key) to = indexOfKey(*reveal_->key);
    if (to && *to < newCount) reveal_->index = *to;
    else endReveal();
    eachFollowed([](ItemKey&, bool& gone) { gone = true; });  // so may an edit's
    followCheck_ = true;
    ++partsChange_;
    ++gen_;
    invalidateLayout();
    // Every key may name other data now: a drag of these rows is cancelled (user code).
    const bool dragging = activeDraggedItems() != nullptr;
    Window* const win = window();
    announce(selChanged);
    if (dragging && !gone(win))
        if (Context* c = context(); c && activeDraggedItems()) c->cancelDrag();
}

void ItemView::shiftKeys(ItemKey first, std::int64_t delta) {
    if (delta == 0) return;
    constexpr ItemKey kMax = std::numeric_limits<ItemKey>::max();
    // The magnitude, without negating INT64_MIN.
    const std::uint64_t n = delta > 0 ? static_cast<std::uint64_t>(delta)
                                      : static_cast<std::uint64_t>(-(delta + 1)) + 1;
    if (!selection_.empty() && selection_.ranges().back().last >= first) {
        keysSelChanged_ = true;
        if (delta > 0) selection_.shiftInserted(first, n);
        else selection_.shiftRemoved(first, n);
    }
    // Shifts one key; false when it is dropped (removed, or pushed past the key space).
    auto shift = [&](ItemKey& k) {
        if (k < first) return true;
        if (delta > 0) {
            if (kMax - k < n) return false;
            k += n;
            return true;
        }
        if (k - first < n) return false;
        k -= n;
        return true;
    };
    if (cur_ < count_ && !curKeyDropped_ && !shift(curKey_)) curKeyDropped_ = true;
    if (anchor_ < count_ && !anchorKeyDropped_ && !shift(anchorKey_)) anchorKeyDropped_ = true;
    if (pending_ && !shift(pending_->key)) pending_.reset();
    if (touch_ && !shift(touch_->key)) touch_.reset();
    if (dragPress_ && !shift(dragPress_->key)) dragPress_.reset();  // its row went: no drag
    if (lastPress_ && !shift(lastPress_->key)) lastPress_.reset();
    // A dropped reveal key leaves the reveal on its index, and ends one that is under way.
    if (reveal_ && reveal_->key && !shift(*reveal_->key)) {
        if (reveal_->placed) endReveal();
        else reveal_->key.reset();
    }
    for (ViewItem* it : pool_)
        if (it->index_ != npos && !it->keyDropped_ && !shift(it->key_)) it->keyDropped_ = true;
    if (heights_)
        for (detail::ItemHeights::Row& r : heights_->rows)
            if (!r.gone && !shift(r.key)) r.gone = true;
    dragKeysShifted(first, delta);
    shiftFollowed(first, n, delta > 0);
    ++partsChange_;  // the subclass books its rows now, and announces them later
}

void ItemView::moveKeys(ItemKey first, std::uint64_t count, ItemKey to) {
    const detail::BlockMove move(first, count, to);
    if (move.changesNothing()) return;
    if (!selection_.empty()) {
        ItemSelection next = selection_;
        next.moveKeys(first, count, to);
        if (next != selection_) {
            selection_ = std::move(next);
            keysSelChanged_ = true;
        }
    }
    if (cur_ < count_ && !curKeyDropped_) curKey_ = move(curKey_);
    if (anchor_ < count_ && !anchorKeyDropped_) anchorKey_ = move(anchorKey_);
    if (pending_) pending_->key = move(pending_->key);
    if (touch_) touch_->key = move(touch_->key);
    if (dragPress_) dragPress_->key = move(dragPress_->key);
    if (lastPress_) lastPress_->key = move(lastPress_->key);
    if (reveal_ && reveal_->key) reveal_->key = move(*reveal_->key);
    for (ViewItem* it : pool_)
        if (it->index_ != npos && !it->keyDropped_) it->key_ = move(it->key_);
    if (heights_)
        for (detail::ItemHeights::Row& r : heights_->rows) r.key = move(r.key);
    if (DraggedItems* items = activeDraggedItems())
        for (ItemKey& k : items->keys) k = move(k);
    eachFollowed([&](ItemKey& k, bool&) { k = move(k); });
    ++partsChange_;
}

void ItemView::itemsMoved(std::size_t first, std::size_t n, std::size_t to) {
    if (n == 0 || first >= count_) return;
    n = std::min(n, count_ - first);
    to = std::min(to, count_ - n);
    if (to == first) return;
    rowsWillMove(first, n);
    moveKeys(first, n, to);
    itemsReordered(count_);
}

void ItemView::followPinned(std::size_t newCount) {
    if (std::exchange(rowsReset_, false)) return;  // nothing says where their data went
    std::vector<ViewItem*> kept;     // the pinned items that have a row: a few at most
    std::vector<std::size_t> freed;  // the indices they had
    auto holds = [&](std::size_t index) {
        return std::any_of(kept.begin(), kept.end(), [&](const ViewItem* it) { return it->index_ == index; });
    };
    for (ViewItem* it : pool_) {
        if (it->index_ == npos || !pinned(*it)) continue;
        const std::optional<std::size_t> to = it->keyDropped_ ? std::nullopt : indexOfKey(it->key_);
        if (!to || *to >= newCount || holds(*to)) {
            unbind(*it);
            continue;
        }
        freed.push_back(it->index_);
        it->index_ = *to;
        if (const std::size_t d = depthAt(*to); d != it->depth_) {
            it->depth_ = d;  // it is not bound again while pinned
            it->invalidateLayout();
        }
        kept.push_back(it);
    }
    if (kept.empty()) return;
    std::erase_if(freed, holds);
    for (ViewItem* it : pool_) {
        if (it->index_ == npos || !holds(it->index_) || std::find(kept.begin(), kept.end(), it) != kept.end())
            continue;
        if (freed.empty()) {
            unbind(*it);
        } else {
            it->index_ = freed.back();
            freed.pop_back();
        }
    }
    requestAfterLayout();  // the rows' order among the children (orderItems), whatever is stale
}

void ItemView::itemsReordered(std::size_t newCount) {
    const std::size_t oldCount = count_;
    count_ = newCount;
    heightsReordered();
    followPinned(newCount);
    for (ViewItem* it : pool_) {
        if (it->index_ == npos) continue;
        if (it->index_ >= newCount) {
            unbind(*it);  // parked by the next afterLayout
        } else {
            it->key_ = keyAt(it->index_);
            it->keyDropped_ = false;
            it->stale_ = it->askEnabled_ = true;
        }
    }
    // The index of a recorded key, when it still has a row.
    auto find = [&](ItemKey key) -> std::optional<std::size_t> {
        const std::optional<std::size_t> i = indexOfKey(key);
        return i && *i < newCount ? i : std::nullopt;
    };
    // The current row follows its key; a dropped key moves it as a removal does: to the row now
    // at its old index, clamped, and on to an enabled one (announce).
    bool moved = false;
    const bool curDropped = std::exchange(curKeyDropped_, false);
    if (cur_ < oldCount) {
        const std::optional<std::size_t> i = curDropped ? std::nullopt : find(curKey_);
        if (i) {
            cur_ = *i;
        } else {
            moved = curLost_ = true;
            cur_ = newCount == 0 ? npos : std::min(cur_, newCount - 1);
        }
    } else {
        cur_ = npos;
    }
    const bool anchorDropped = std::exchange(anchorKeyDropped_, false);
    if (anchor_ < oldCount) {
        const std::optional<std::size_t> i = anchorDropped ? std::nullopt : find(anchorKey_);
        anchor_ = i ? *i : cur_;
        anchorLost_ = anchorLost_ || !i;
    } else {
        anchor_ = npos;
    }
    auto refind = [&](auto& press) {
        if (!press) return;
        if (const std::optional<std::size_t> i = find(press->key)) press->index = *i;
        else press.reset();
    };
    refind(pending_);
    refind(touch_);
    // A pending reveal follows its key (else it keeps its index, or ends when it is under way).
    if (reveal_ && reveal_->key) {
        if (const std::optional<std::size_t> i = find(*reveal_->key)) reveal_->index = *i;
        else if (reveal_->placed) endReveal();
    }
    recordRevealKey();
    followCheck_ = true;
    askHeld_ = askHeld_ || edit_ || activeDraggedItems();  // a sorted table sorts for a changed row
    ++partsChange_;
    ++gen_;
    invalidateLayout();
    announce(std::exchange(keysSelChanged_, false), moved);
}

std::optional<ItemKey> ItemView::keyOfIndex(std::size_t index) const {
    if (index >= count_) return std::nullopt;
    return keyAt(index);
}

// ---- Selection and the current row ----

bool ItemView::gone(const Window* win) const { return window() != win || removalPendingFor(*this); }

void ItemView::syncRow(ViewItem& item) const {
    const bool row = item.index_ < count_;
    item.setCheckedState(row && isSelected(item.key_));
    const bool cur = row && item.index_ == cur_;
    if (cur != item.current_) {
        item.current_ = cur;
        item.invalidatePaint();
    }
}

void ItemView::syncRows() const {
    for (ViewItem* it : pool_) syncRow(*it);
}

void ItemView::recordKeys() {
    if (cur_ < count_) curKey_ = keyAt(cur_);
    if (anchor_ < count_) anchorKey_ = keyAt(anchor_);
    if (pending_ && pending_->index < count_) pending_->key = keyAt(pending_->index);
    if (touch_ && touch_->index < count_) touch_->key = keyAt(touch_->index);
}

void ItemView::leaveDisabled() {
    if (!std::exchange(curLost_, false)) return;
    const bool withAnchor = std::exchange(anchorLost_, false) && anchor_ == cur_;
    if (cur_ >= count_) return;
    const std::optional<std::size_t> to = nearestEnabled(cur_, true);  // user code
    if (!to || *to == cur_) return;
    cur_ = *to;
    if (withAnchor) anchor_ = cur_;
    heldCurrentMoved_ = true;
}

void ItemView::announce(bool selChanged, bool currentMoved) {
    // The view outlives a removal that the model asks for in here.
    std::optional<Context::DispatchGuard> asking;
    if (curLost_ && holds_ == 0 && !behindModel()) {
        recordKeys();
        // Kept for the next announcement if the model throws or changes its rows.
        heldSelChanged_ = heldSelChanged_ || selChanged;
        heldCurrentMoved_ = heldCurrentMoved_ || currentMoved;
        selChanged = currentMoved = false;
        if (Context* c = context()) asking.emplace(*c);
        leaveDisabled();  // user code
    } else if (!curLost_ && holds_ == 0) {
        anchorLost_ = false;  // it stands at the current row, which was not removed
    }
    recordKeys();
    syncRows();
    selChanged = std::exchange(heldSelChanged_, false) || selChanged;
    currentMoved = std::exchange(heldCurrentMoved_, false) || currentMoved;
    if (holds_ > 0) {
        heldSelChanged_ = selChanged;
        heldCurrentMoved_ = currentMoved;
        return;
    }
    std::optional<Context::DispatchGuard> guard;
    if (std::exchange(followCheck_, false)) {
        checkFollowed();
        // An edit whose row went ends after the signals (one inside commitItemEdit, when that
        // returns). The view outlives a removal their handlers ask for.
        if (edit_ && edit_->gone && !edit_->committing)
            if (Context* c = context()) guard.emplace(*c);
    }
    emitChanges(selChanged, currentMoved);
    if (guard && edit_ && edit_->gone && !edit_->committing) endEdit(false, true);
}

void ItemView::emitChanges(bool selChanged, bool currentMoved) {
    const std::optional<ItemKey> now = current();
    const bool curChanged = now != announcedCurrent_ || (now && currentMoved);
    announcedCurrent_ = now;
    if (!selChanged && !curChanged) return;
    // Removals the handlers ask for wait until both signals ran.
    Window* const win = window();
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    std::exception_ptr thrown;
    if (selChanged) {
        try {
            selectionChanged.emit();
        } catch (...) {
            thrown = std::current_exception();  // rethrown below: currentChanged is still owed
        }
    }
    // A selectionChanged handler may have moved it (and announced it) already.
    if (const std::optional<ItemKey> after = current();
        curChanged && !(selChanged && gone(win)) && (after == now || after != announcedCurrent_)) {
        announcedCurrent_ = after;
        if (!thrown) {
            currentChanged.emit(after);
            return;
        }
        try {
            currentChanged.emit(after);
        } catch (...) {
            if (Context* c = context()) c->deferError(std::current_exception());  // the first one is thrown here
        }
    }
    if (thrown) std::rethrow_exception(thrown);
}

void ItemView::AnnounceHold::announce() {
    ItemView* const v = std::exchange(view_, nullptr);
    if (!v) return;
    --v->holds_;
    v->announce(false);
}

ItemView& ItemView::setSelectionMode(SelectionMode mode) {
    // The rows' accessible "selectable" follows the mode; nothing is repainted for it.
    if (mode_ != mode) notifyAccessibilityChanged();
    mode_ = mode;
    bool changed = false;
    const auto r = selection_.ranges();
    if (mode == SelectionMode::NoSelection) {
        changed = !r.empty();
        selection_.clear();
    } else if (mode == SelectionMode::Single && (r.size() > 1 || (r.size() == 1 && r[0].first != r[0].last))) {
        ItemKey keep = r.front().first;
        if (const auto c = current(); c && selection_.contains(*c)) keep = *c;
        selection_.clear();
        selection_.add(keep, keep);
        changed = true;
    }
    pending_.reset();
    announce(changed);
    return *this;
}

ItemView& ItemView::setSelection(ItemSelection s) {
    if (mode_ == SelectionMode::NoSelection) s.clear();
    if (mode_ == SelectionMode::Single && s.count() > 1) {
        const ItemKey keep = s.ranges().front().first;
        s.clear();
        s.add(keep, keep);
    }
    pending_.reset();
    const bool changed = s != selection_;
    selection_ = std::move(s);
    announce(changed);
    return *this;
}

ItemView& ItemView::clearSelection() {
    const bool changed = !selection_.empty();
    selection_.clear();
    pending_.reset();
    announce(changed);
    return *this;
}

bool ItemView::isSelected(ItemKey key) const {
    return mode_ != SelectionMode::NoSelection && selection_.contains(key);
}

std::optional<ItemKey> ItemView::current() const {
    if (cur_ >= count_) return std::nullopt;
    return keyAt(cur_);
}

std::optional<std::size_t> ItemView::currentIndex() const {
    if (cur_ >= count_) return std::nullopt;
    return cur_;
}

bool ItemView::setCurrent(ItemKey key) {
    const std::optional<std::size_t> index = indexOfKey(key);
    if (!index || *index >= count_) return false;
    cur_ = anchor_ = *index;
    curLost_ = anchorLost_ = false;
    announce(false);
    return true;
}

bool ItemView::covers(ItemKey a, ItemKey b) const {
    const auto r = selection_.ranges();
    // The last range starting at or before a.
    auto it = std::upper_bound(r.begin(), r.end(), a,
                               [](ItemKey k, const ItemSelection::Range& x) { return k < x.first; });
    if (it == r.begin()) return false;
    --it;
    return it->last >= b;
}

bool ItemView::selectOnly(std::size_t index) {
    const ItemKey k = keyAt(index);
    const auto r = selection_.ranges();
    if (r.size() == 1 && r[0].first == k && r[0].last == k) return false;
    selection_.clear();
    selection_.add(k, k);
    return true;
}

bool ItemView::selectRows(std::size_t a, std::size_t b, bool add) {
    if (a > b) std::swap(a, b);
    // The first disabled row: mostly there is none.
    const std::uint64_t gen = gen_;
    // Contiguous keys are counted from the first, not read for each row.
    const bool run = contiguousKeys();
    const ItemKey from = run ? keyAt(a) : ItemKey{0};
    const auto on = [&](std::size_t i) {  // user code
        return run && !behindModel() ? i < count_ && keyEnabled(from + (i - a)) : itemEnabled(i);
    };
    std::size_t off = a;
    while (off <= b && on(off)) ++off;
    if (gen != gen_) return false;  // it changed the rows
    if (off <= b) {
        ItemSelection next;
        std::vector<ItemKey> keys;
        if (run) {
            if (off > a) next.add(keyAt(a), keyAt(off - 1));
            for (std::size_t i = off + 1; i <= b; ++i) {
                if (!on(i)) continue;
                std::size_t end = i;
                while (end < b && on(end + 1)) ++end;
                if (gen != gen_) return false;
                next.add(keyAt(i), keyAt(end));
                i = end + 1;  // disabled, or past b
            }
        } else {
            for (std::size_t i = a; i <= b; ++i) {
                if (i == off || (i > off && !on(i))) continue;
                if (gen != gen_) return false;
                keys.push_back(keyAt(i));
            }
            next.add(std::span<const ItemKey>(keys));
        }
        if (gen != gen_ || next.empty()) return false;
        if (add) {
            const std::uint64_t n = selection_.count();
            if (run)
                for (const ItemSelection::Range& r : next.ranges()) selection_.add(r.first, r.last);
            else
                selection_.add(std::span<const ItemKey>(keys));  // merged once: they may be scattered
            return selection_.count() != n;
        }
        if (next == selection_) return false;
        selection_ = std::move(next);
        return true;
    }
    if (contiguousKeys()) {
        const ItemKey ka = keyAt(a), kb = keyAt(b);
        if (add) {
            if (covers(ka, kb)) return false;
        } else {
            const auto r = selection_.ranges();
            if (r.size() == 1 && r[0].first == ka && r[0].last == kb) return false;
            selection_.clear();
        }
        selection_.add(ka, kb);  // one range, O(log ranges)
        return true;
    }
    std::vector<ItemKey> keys;
    keys.reserve(b - a + 1);
    for (std::size_t i = a; i <= b; ++i) keys.push_back(keyAt(i));
    if (add) {
        const std::uint64_t n = selection_.count();
        selection_.add(std::span<const ItemKey>(keys));  // sorted and merged, O(n log n)
        return selection_.count() != n;
    }
    ItemSelection next;
    next.add(std::span<const ItemKey>(keys));
    if (next == selection_) return false;
    selection_ = std::move(next);
    return true;
}

void ItemView::moveCurrent(std::size_t index, bool shift, bool primary, bool animate) {
    // Only the first move of a key or button counts as the user's (a handler's is code).
    const bool byKey = std::exchange(keyMove_, false);
    if (count_ == 0) return;
    index = std::min(index, count_ - 1);
    const bool moved = byKey && index != cur_;
    const std::uint64_t gen = gen_;
    bool changed = false;
    const bool multi = mode_ == SelectionMode::Multi;
    if (mode_ == SelectionMode::NoSelection) {
        anchor_ = index;
    } else if (multi && shift) {
        if (anchor_ >= count_) anchor_ = cur_ < count_ ? cur_ : index;
        changed = selectRows(anchor_, index, primary);
        if (gen != gen_) return;  // the model's `enabled` changed the rows: index is another one now
    } else if (!(multi && primary)) {  // Primary moves the current row only (Multi)
        changed = selectOnly(index);
        anchor_ = index;
    }
    cur_ = index;
    curLost_ = anchorLost_ = false;
    requestReveal(index, RevealAlign::Nearest, animate);
    announce(changed);
    // Last (the event's dispatch scope keeps this alive through announce's handlers).
    if (moved)
        if (Context* c = context()) c->emitFeedback(UiFeedback::FocusMove, this);
}

void ItemView::pointerSelect(std::size_t index, const PointerEvent& e) {
    bool changed = false;
    const bool primary = e.mods.primary;
    switch (mode_) {
    case SelectionMode::NoSelection: anchor_ = index; break;
    case SelectionMode::Single:
        changed = selectOnly(index);
        anchor_ = index;
        break;
    case SelectionMode::Multi:
        if (e.mods.shift) {
            if (anchor_ >= count_) anchor_ = index;
            const std::uint64_t gen = gen_;
            changed = selectRows(anchor_, index, primary);
            if (gen != gen_) return;  // as in moveCurrent
        } else if (primary) {
            selection_.toggle(keyAt(index));
            changed = true;
            anchor_ = index;
        } else {
            changed = selectOnly(index);
            anchor_ = index;
        }
        break;
    }
    cur_ = index;
    curLost_ = anchorLost_ = false;
    announce(changed);
}

void ItemView::itemDoubleClicked(std::size_t index) {
    if (index < count_) emitActivated(keyAt(index));
}

void ItemView::activateCurrent() {
    if (cur_ >= count_) return;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    if (usable(cur_)) emitActivated(keyAt(cur_));
}

void ItemView::emitActivated(ItemKey key) {
    if (keysBehind()) return;
    // The key is taken first: a feedback handler may change the model. Its removal of the view
    // waits for `activated`.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) {
        guard.emplace(*c);
        c->emitFeedback(UiFeedback::Activate, this);
    }
    activated.emit(key);
}

void ItemView::focusChanged(bool gained) {
    ScrollArea::focusChanged(gained);
    typed_.clear();
}

void ItemView::focusWithinChanged(bool inside) {
    ScrollArea::focusWithinChanged(inside);
    focusWithin_ = inside;
    try {
        const bool active = rowsActive();
        for (ViewItem* it : pool_) it->setTag(active ? std::string() : std::string(kInactive));
    } catch (...) {
        // Out of memory while restyling: cosmetic, and this hook must not throw.
    }
}

// ---- Input ----

bool ItemView::handleEvent(const Event& e) {
    if (auto* p = std::get_if<PointerEvent>(&e)) return handleItemPointer(e, *p);
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        // Only while the view itself has focus: keys bubbling from a delegate's field are the
        // field's, then ScrollArea's.
        if (k->down && hasFocus()) {
            const KeyMove nav(*this);
            if (handleKeyDown(*k)) return true;
        }
        return ScrollArea::handleEvent(e);
    }
    if (auto* g = std::get_if<GamepadEvent>(&e); g && g->down && hasInputFocus() && count_ > 0) {
        const KeyMove nav(*this);
        const bool has = cur_ < count_;
        switch (g->button) {
        case GamepadButton::A:
            if (!has) break;
            if (!g->repeat) activateCurrent();
            return true;
        case GamepadButton::DPadUp:
            if (const auto to = nearestEnabled(has && cur_ > 0 ? cur_ - 1 : 0, false)) moveCurrent(*to, false, false);
            return true;
        case GamepadButton::DPadDown:
            if (const auto to = nearestEnabled(has ? std::min(cur_ + 1, count_ - 1) : 0, true))
                moveCurrent(*to, false, false);
            return true;
        default: break;
        }
    }
    return ScrollArea::handleEvent(e);
}

void ItemView::contextSelect(std::size_t index) {
    lastPress_.reset();
    // A context press: an unselected row becomes the selection, a selected one keeps it.
    const bool changed = mode_ != SelectionMode::NoSelection && !isSelected(keyAt(index));
    if (changed) selectOnly(index);
    cur_ = anchor_ = index;
    curLost_ = anchorLost_ = false;
    announce(changed);
}

void ItemView::touchContextPress(Vec2 point) {
    // As a secondary press on a row: focus (user code), then the row's context selection.
    const std::optional<std::size_t> hit = indexAt(point);
    if (!hit || claimsPointerAt(point, PointerType::Touch)) return;
    Window* const win = window();
    const std::uint64_t gen = gen_;
    if (!hasFocus() && focusOnPress()) {
        focus();
        if (gone(win) || gen != gen_) return;
    }
    if (*hit < count_ && usable(*hit)) contextSelect(*hit);
}

bool ItemView::handleItemPointer(const Event& e, const PointerEvent& p) {
    const bool touch = p.type == PointerType::Touch;
    Window* const win = window();
    switch (p.action) {
    case PointerAction::Down: {
        if (touch) {
            // ScrollArea first (it tracks the pan, and a Down stops a fling); the tap that stops
            // a fling selects nothing (P7).
            const bool wasFlinging = flinging();
            const bool used = ScrollArea::handleEvent(e);
            touch_.reset();
            const std::optional<std::size_t> i =
                !wasFlinging && !used && p.button == 0 && !overEditor(p.pos) ? indexAt(p.pos) : std::nullopt;
            touchDrag_.reset();
            if (i && *i < count_) {
                touch_ = TouchPress{p.pointerId, *i, countPress(*i, p.clicks), keyAt(*i)};
                if (dragEnabled_ && usable(*i))
                    if (const Context* c = context()) touchDrag_ = TouchDrag{p.pointerId, p.pos, c->time()};
            } else {
                lastPress_.reset();
            }
            return used;  // unconsumed: an enclosing ScrollArea may still pan
        }
        const std::optional<std::size_t> hit = indexAt(p.pos);
        if (!hit || (p.button != 0 && p.button != 2) || claimsPointerAt(p.pos, p.type) || overEditor(p.pos)) {
            lastPress_.reset();
            return ScrollArea::handleEvent(e);  // the bars, the space below the rows
        }
        stopFling();
        pending_.reset();
        dragPress_.reset();
        const std::uint64_t gen = gen_;
        if (!hasFocus() && focusOnPress()) {
            focus();  // user code: focused and blurred handlers
            // A handler that changed the rows makes the hit row stale: the press selects nothing.
            if (gone(win) || gen != gen_) return true;
        }
        const std::size_t index = *hit;
        if (index >= count_) return true;
        const bool on = itemEnabled(index);  // user code
        if (gone(win) || gen != gen_) return true;
        if (!on) {
            lastPress_.reset();
            if (p.button == 2) return ScrollArea::handleEvent(e);  // as the space below the rows
            if (onBranch(index, p.pos)) handleItemPress(index, p);  // user code
            return true;
        }
        if (p.button == 2) {
            contextSelect(index);
            return true;  // the window opens the context menu after the Down
        }
        const int clicks = countPress(index, p.clicks);
        if (handleItemPress(index, p) || gone(win) || gen != gen_) return true;
        const bool plain = !p.mods.shift && !p.mods.primary;
        const auto r = selection_.ranges();
        const bool several = r.size() > 1 || (r.size() == 1 && r[0].first != r[0].last);
        if (plain && mode_ == SelectionMode::Multi && several && isSelected(keyAt(index))) {
            // Kept until the release (a drag of the selection may start from here).
            // (A focused handler may have taken the press away.)
            if (captureWithin(p)) pending_ = PendingPress{p.type, p.pointerId, index, keyAt(index)};
            cur_ = anchor_ = index;
            curLost_ = anchorLost_ = false;
            announce(false);
        } else {
            pointerSelect(index, p);
        }
        // A press on a selected row may start a drag (any row's without a selection).
        if (dragEnabled_ && p.button == 0 && captureWithin(p) && !gone(win) && gen == gen_ && index < count_ &&
            (mode_ == SelectionMode::NoSelection || isSelected(keyAt(index))))
            dragPress_ = DragPress{p.type, p.pointerId, p.pos, keyAt(index)};
        // A handler that changed the rows makes `index` name another row: no activation (I1).
        if (clicks == 2 && !gone(win) && gen == gen_ && index < count_) rowDoubleClicked(index, p.pos);
        return true;
    }
    case PointerAction::Up: {
        if (touch && touchDrag_ && touchDrag_->id == p.pointerId) touchDrag_.reset();
        if (!touch && dragPress_ && dragPress_->type == p.type && dragPress_->id == p.pointerId && p.button == 0)
            dragPress_.reset();
        if (touch) {
            if (ScrollArea::handleEvent(e)) {  // a pan ended: nothing is selected
                touch_.reset();
                return true;
            }
            const std::optional<TouchPress> t = std::exchange(touch_, std::nullopt);
            if (!t || t->id != p.pointerId || !captureWithin(p)) return false;
            const std::optional<std::size_t> hit = indexAt(p.pos);
            if (!hit || *hit != t->index || t->index >= count_) return false;
            const std::size_t index = t->index;
            // A tap focuses the view as a click does (no ring: pointer focus hides it), so the
            // selection it makes looks active.
            const std::uint64_t gen = gen_;
            if (!hasFocus() && focusOnPress()) {
                focus();  // user code
                if (gone(win) || gen != gen_) return true;
            }
            const bool on = itemEnabled(index);  // user code
            if (gone(win) || gen != gen_) return true;
            if (!on) {
                lastPress_.reset();
                if (onBranch(index, p.pos)) handleItemPress(index, p);  // user code
                return true;
            }
            if (handleItemPress(index, p) || gone(win) || gen != gen_) return true;
            pointerSelect(index, p);
            if (t->clicks == 2 && !gone(win) && gen == gen_ && index < count_) rowDoubleClicked(index, p.pos);
            return true;
        }
        if (pending_ && pending_->type == p.type && pending_->id == p.pointerId && p.button == 0) {
            const PendingPress press = *pending_;
            pending_.reset();
            if (captureWithin(p) && press.index < count_ && usable(press.index)) {
                const bool changed = selectOnly(press.index);
                anchor_ = press.index;
                announce(changed);
                return true;
            }
        }
        return ScrollArea::handleEvent(e);
    }
    case PointerAction::Cancel:
        forgetPress(p.type, p.pointerId);
        return ScrollArea::handleEvent(e);
    case PointerAction::Move:
        if (!touch && dragPress_ && dragPress_->type == p.type && dragPress_->id == p.pointerId) {
            const float dist = std::hypot(p.pos.x - dragPress_->pos.x, p.pos.y - dragPress_->pos.y);
            if (dist > kDragThreshold) {
                const ItemKey key = std::exchange(dragPress_, std::nullopt)->key;
                const std::optional<std::size_t> i = indexOfKey(key);
                if (dragEnabled_ && i && *i < count_ && captureWithin(p) && usable(*i) && beginItemDrag(p, *i))
                    return true;
            }
        } else if (touch && touchDrag_ && touchDrag_->id == p.pointerId) {
            // Judged at the first Move past the slop (no timer), before ScrollArea may pan.
            const float dist = std::hypot(p.pos.x - touchDrag_->pos.x, p.pos.y - touchDrag_->pos.y);
            if (dist > kLongPressSlop) {
                const bool starts = rowDragWouldStart(p);
                touchDrag_.reset();
                if (starts) {
                    const std::size_t index = touch_->index;
                    const std::uint64_t gen = gen_;
                    if (mode_ != SelectionMode::NoSelection && !isSelected(keyAt(index))) {
                        // The long-pressed row becomes the selection, as a tap would make it.
                        if (!hasFocus() && focusOnPress()) {
                            focus();  // user code
                            if (gone(win) || gen != gen_) return true;
                        }
                        PointerEvent plain = p;
                        plain.mods = {};
                        pointerSelect(index, plain);  // user code
                        if (gone(win) || gen != gen_ || index >= count_) return true;
                    }
                    if (beginItemDrag(p, index)) return true;
                }
            }
        }
        break;
    case PointerAction::Leave: break;
    }
    return ScrollArea::handleEvent(e);
}

int ItemView::countPress(std::size_t index, int clicks) {
    // A press continues the platform's or the window's count only on the row of the previous
    // press, so two quick presses on neighbouring rows are two single clicks.
    const ItemKey key = keyAt(index);
    const int n = clicks >= 2 && lastPress_ && lastPress_->key == key
                      ? std::min(clicks, lastPress_->clicks + 1)
                      : 1;
    lastPress_ = LastPress{key, n};
    return n;
}

bool ItemView::handleKeyDown(const KeyEvent& k) {
    if (handleItemKey(k)) return true;
    const Modifiers& m = k.mods;
    const Context* ctx = context();
    const bool apple = ctx && ctx->appleModifiers();
    const bool primary = m.primary;
    // A command modifier that is not Primary (Alt, and Ctrl on Apple or Super elsewhere).
    const bool other = m.alt || (apple ? m.ctrl : m.super);
    const bool anyCommand = m.ctrl || m.alt || m.super;
    const bool has = cur_ < count_;

    // The context-menu keys, at the current row (the window's fallback has none).
    if (!anyCommand && (k.key == Key::Menu || (k.key == Key::F10 && m.shift))) {
        if (!has) return false;
        const Rect r = itemRect(cur_);
        const Rect b = bounds();
        const Vec2 at{std::clamp(fromRight() ? r.x + r.w : r.x, b.x, b.x + std::max(0.f, b.w)),
                      std::clamp(r.y + r.h, b.y, b.y + std::max(0.f, b.h))};
        return showContextMenuAt(mapToWindow(at));  // the drawn point
    }
    if (count_ == 0 || other) return false;
    const std::size_t last = count_ - 1;
    const float rows = rh_ > 0 ? std::floor(contentViewportSize().h / rh_) : 0.f;
    const std::size_t page = rows > 1 ? static_cast<std::size_t>(rows) - 1 : 1;
    std::optional<std::size_t> to;
    switch (k.key) {
    case Key::Up: to = has && cur_ > 0 ? cur_ - 1 : 0; break;
    case Key::Down: to = has ? std::min(cur_ + 1, last) : 0; break;
    case Key::Home: to = 0; break;
    case Key::End: to = last; break;
    case Key::PageUp: to = has && heights_ ? pageTarget(false) : has ? cur_ - std::min(cur_, page) : 0; break;
    case Key::PageDown: to = has && heights_ ? pageTarget(true) : has ? cur_ + std::min(last - cur_, page) : 0; break;
    default: break;
    }
    if (to) {
        const bool jump = k.key == Key::Home || k.key == Key::End || k.key == Key::PageUp || k.key == Key::PageDown;
        const bool forward = k.key == Key::Down || k.key == Key::End || k.key == Key::PageDown;
        to = nearestEnabled(*to, forward);
        if (to) moveCurrent(*to, m.shift, primary, jump);
        return true;
    }
    switch (k.key) {
    case Key::Space: {
        if (!has) return false;
        if (!usable(cur_)) return true;
        bool changed = false;
        if (mode_ == SelectionMode::Multi && m.shift) {
            if (anchor_ >= count_) anchor_ = cur_;
            changed = selectRows(anchor_, cur_, primary);
        } else if (mode_ == SelectionMode::Multi && primary) {
            selection_.toggle(keyAt(cur_));
            changed = true;
            anchor_ = cur_;
        } else if (mode_ != SelectionMode::NoSelection) {
            changed = selectOnly(cur_);
            anchor_ = cur_;
        }
        announce(changed);
        return true;
    }
    case Key::Enter:
        if (!has || primary) return false;
        if (!k.repeat) activateCurrent();
        return true;
    case Key::A:
        if (primary) return !m.shift && ItemView::performEditAction(EditAction::SelectAll);
        break;
    default: break;
    }
    if (anyCommand) return false;
    if (const char c = detail::typeAheadChar(k)) return typeAhead(c);
    return false;
}

bool ItemView::canPerformEditAction(EditAction action) const {
    return action == EditAction::SelectAll && mode_ == SelectionMode::Multi && count_ > 0;
}

bool ItemView::performEditAction(EditAction action) {
    if (!ItemView::canPerformEditAction(action)) return false;
    announce(selectRows(0, count_ - 1, false));
    return true;
}

bool ItemView::typeAhead(char c) {
    if (behindModel()) return true;  // the rows' texts cannot be told now
    const Context* ctx = context();
    const auto [prefix, start] =
        detail::typeAhead(typed_, typedAt_, c, ctx ? ctx->time() : 0, kTypeAheadSeconds, cur_, count_);
    Window* const win = window();
    const std::uint64_t gen = gen_;
    for (std::size_t n = 0; n < count_; ++n) {
        const std::size_t i = (start + n) % count_;
        const std::string text = itemText(i);  // user code
        if (gone(win) || gen != gen_ || behindModel()) return true;
        if (detail::typeAheadMatches(text, prefix)) {
            const bool on = itemEnabled(i);  // user code
            if (gone(win) || gen != gen_) return true;
            if (!on) continue;
            moveCurrent(i, false, false);
            return true;
        }
    }
    return true;
}

// ---- Drag and drop ----

std::span<const std::string_view> ItemView::styleParts() const { return kViewParts; }

ItemView& ItemView::setDragEnabled(bool on) {
    dragEnabled_ = on;
    if (!on) {
        dragPress_.reset();
        touchDrag_.reset();
    }
    return *this;
}

ItemView& ItemView::setDropEnabled(bool on) {
    dropEnabled_ = on;
    if (!on) endDropLine();
    return *this;
}

ItemView& ItemView::setDropOnItems(bool on) {
    dropOnItems_ = on;
    if (dropAccepted_) requestAfterLayout();  // a drag at rest may be over another place now
    return *this;
}

ItemView& ItemView::setDropFilter(std::function<DropAction(const DragEvent&, const DropPosition&)> filter) {
    dropFilter_ = std::move(filter);
    return *this;
}

std::optional<DropPosition> ItemView::dropIndicator() const {
    if (!indicator_) return std::nullopt;
    return indicator_->position;
}

void ItemView::setIndicator(std::optional<DropPlace> place) {
    if (place) {
        const Rect cb = contentBoxNow();
        place->box.x -= cb.x;
        place->box.y -= cb.y;
    }
    auto samePlace = [](const DropPlace& a, const DropPlace& b) {
        return a.position.kind == b.position.kind && a.position.parent == b.position.parent &&
               a.position.index == b.position.index && a.position.item == b.position.item && a.box == b.box;
    };
    if (!place && !indicator_) return;
    if (place && indicator_ && samePlace(*place, *indicator_)) return;
    indicator_ = place;
    invalidatePaint();
}

void ItemView::endDropLine() {
    dropAccepted_ = false;
    setIndicator(std::nullopt);
}

void ItemView::renewDropLine() {
    if (!dropAccepted_) return;
    const Context* c = context();
    if (!c) return;
    // As the drop reads it: the place and the refusal, not the filter.
    c->askRestingDrag(*this, [this](const DragEvent& e) {
        std::optional<DropPlace> place = dropPlaceAt(e.pos);
        if (place && dropRefused(e, place->position)) place.reset();
        setIndicator(place);
    });
}

std::optional<ItemView::DropHit> ItemView::dropHitAt(Vec2 p) const {
    if (!bounds().contains(p)) return std::nullopt;
    if (count_ == 0) return DropHit{0, DropSide::Before};
    // The row by y alone: a point beside the rows (a padding, a row narrower than the view)
    // is on the row at its height.
    const Rect cb = contentBoxNow();
    std::optional<std::size_t> i;
    if (heights_) {
        i = rowAtHeight(p.y, cb);
    } else {
        auto [first, last] = visibleRange(cb, {p.x, p.y, 0, 0});
        last = std::min(std::max(last, first + 1), count_);
        for (std::size_t j = first; j < last && !i; ++j) {
            const Rect b = itemBox(j, cb);
            if (p.y >= b.y && p.y < b.y + b.h) i = j;
        }
    }
    if (!i) {
        // Past the last row (above the first one only while the content is shorter: never).
        if (p.y < itemBox(0, cb).y) return DropHit{0, DropSide::Before};
        return DropHit{count_, DropSide::Before};
    }
    const Rect box = itemBox(*i, cb);
    const float f = box.h > 0 ? (p.y - box.y) / box.h : 0.f;
    DropSide side = f < 0.5f ? DropSide::Before : DropSide::After;
    if (dropOnItems_) side = f < 0.25f ? DropSide::Before : f >= 0.75f ? DropSide::After : DropSide::On;
    return DropHit{*i, side};
}

std::optional<ItemView::DropPlace> ItemView::dropPlaceAt(Vec2 p) const {
    const std::optional<DropHit> hit = dropHitAt(p);
    if (!hit) return std::nullopt;
    const Rect cb = contentBoxNow();
    // The line on the top edge of row i (i == count(): below the last row).
    auto line = [&](std::size_t i) {
        const float y = count_ == 0 ? cb.y : i < count_ ? itemRect(i).y : itemRect(count_ - 1).y + itemRect(count_ - 1).h;
        return Rect{cb.x, y, cb.w, 0};
    };
    DropPlace place;
    if (hit->index >= count_) {
        place.position.index = count_;
        place.box = line(count_);
        return place;
    }
    switch (hit->side) {
    case DropSide::Before:
        place.position.index = hit->index;
        place.box = line(hit->index);
        break;
    case DropSide::After:
        place.position.index = hit->index + 1;
        place.box = line(hit->index + 1);
        break;
    case DropSide::On:
        place.position.kind = DropPosition::Kind::OnItem;
        place.position.index = hit->index;
        place.position.item = keyAt(hit->index);
        place.box = itemRect(hit->index);
        break;
    }
    return place;
}

bool ItemView::dropRefused(const DragEvent& e, const DropPosition& position) const {
    if (position.kind == DropPosition::Kind::OnItem) {
        const std::uint64_t gen = gen_;
        const std::optional<std::size_t> i = indexOfKey(position.item);
        // User code (the model) for a row that changed since it was shown.
        if (i && *i < count_ && (!shownEnabled(*i) || gen != gen_)) return true;
    }
    return refusesDrop(e, position);
}

DropAction ItemView::dragOver(const DragEvent& e) {
    if (!dropEnabled_) {
        endDropLine();
        const bool was = handlerTarget_;
        const DropAction a = Widget::dragOver(e);  // the DropHandler's over
        handlerTarget_ = allowsAction(e.allowed, a);
        // An over that accepted and now refuses hears leave here: the session's dragLeave that
        // follows finds the flag down and does not repeat it.
        if (was && !handlerTarget_) Widget::dragLeave();
        return a;
    }
    handlerTarget_ = false;
    std::optional<DropPlace> place = dropPlaceAt(e.pos);
    DropAction act = DropAction::Ignore;
    if (place && !dropRefused(e, place->position)) {
        if (dropFilter_) {
            auto filter = dropFilter_;  // a copy: the filter may replace it
            act = filter(e, place->position);
        } else {
            // This view's own items only (P20: the source, not the value, says whose they are).
            const auto* items = e.data.value<DraggedItems>(kItemsFormat);
            if (e.source == this && items && items->view == this) act = DropAction::Move;
        }
    }
    if (!dropEnabled_ || !allowsAction(e.allowed, act)) {
        endDropLine();
        return DropAction::Ignore;
    }
    dropAccepted_ = true;
    setIndicator(place);
    return act;
}

void ItemView::dragLeave() {
    endDropLine();
    // The DropHandler hears leave only when its over made this view the target.
    if (std::exchange(handlerTarget_, false)) Widget::dragLeave();
}

bool ItemView::drop(const DragEvent& e, DropAction action) {
    endDropLine();
    if (std::exchange(handlerTarget_, false)) return Widget::drop(e, action);
    if (!dropEnabled_) return false;
    // Read again at the release: the session re-asks only when the pointer or the modifiers moved,
    // and the rows may have changed since the last Move. The filter is not asked again; the model is,
    // whether the row is enabled, when that row changed since it was shown (user code).
    const std::optional<DropPlace> place = dropPlaceAt(e.pos);
    if (!place || dropRefused(e, place->position)) return false;
    dropped.emit(e, place->position, action);  // user code, inside the drop's dispatch scope
    return true;
}

void ItemView::paintOverChildren(Painter& p) {
    ScrollArea::paintOverChildren(p);
    if (!indicator_) return;
    const auto parts = styleParts();
    std::size_t part = parts.size();
    for (std::size_t i = 0; i < parts.size(); ++i)
        if (parts[i] == "dropIndicator") part = i;
    if (part == parts.size()) return;
    const Style& s = partStyle(part);
    const Rect cb = contentBoxNow();
    Rect box = indicator_->box;
    box.x += cb.x;
    box.y += cb.y;
    const float t = std::isfinite(s.borderWidth) && s.borderWidth > 0 ? s.borderWidth : kDefaultIndicatorWidth;
    const auto slot = static_cast<detail::PartSlot>(part + 1);
    p.pushClip(bounds());
    if (indicator_->position.kind == DropPosition::Kind::OnItem) {
        // A skin covers the item (the fill alone never does: the outline is the indicator, so a
        // skin to none transition fades the skin out).
        if (s.skin || s.skinFrom) {
            detail::PartEffects fx(p, *this, slot, box, s);
            detail::paintSkinOr(p, *this, slot, box, s, false, [] {});
        }
        if (s.border.a > 0) p.strokeRoundedRect(box, s.radius, t, s.border);
    } else {
        const Rect r = box.h == 0 ? Rect{box.x, box.y - t * 0.5f, box.w, t} : Rect{box.x - t * 0.5f, box.y, t, box.h};
        detail::PartEffects fx(p, *this, slot, r, s);
        detail::paintSkinOrFill(p, *this, slot, r, s, s.radius);
    }
    p.popClip();
}

bool ItemView::rowDragPending(PointerType type, std::uint64_t id) const {
    return dragEnabled_ && type == PointerType::Touch && touchDrag_ && touchDrag_->id == id;
}

void ItemView::dropTouchDrag(PointerType type, std::uint64_t id) {
    if (type == PointerType::Touch && touchDrag_ && touchDrag_->id == id) touchDrag_.reset();
}

bool ItemView::rowDragWouldStart(const PointerEvent& p) const {
    if (p.action != PointerAction::Move || !rowDragPending(p.type, p.pointerId)) return false;
    const float dist = std::hypot(p.pos.x - touchDrag_->pos.x, p.pos.y - touchDrag_->pos.y);
    const Context* c = context();
    return dist > kLongPressSlop && c && c->time() - touchDrag_->time >= c->gestureSettings().longPressSeconds &&
           touch_ && touch_->id == p.pointerId && touch_->index < count_ && captureWithin(p) && usable(touch_->index);
}

void ItemView::captureDropped(PointerType type, std::uint64_t pointerId) {
    ScrollArea::captureDropped(type, pointerId);
    forgetPress(type, pointerId);
}

void ItemView::forgetPress(PointerType type, std::uint64_t id) {
    if (pending_ && pending_->type == type && pending_->id == id) pending_.reset();
    if (dragPress_ && dragPress_->type == type && dragPress_->id == id) dragPress_.reset();
    if (type != PointerType::Touch) return;
    if (touch_ && touch_->id == id) touch_.reset();
    if (touchDrag_ && touchDrag_->id == id) touchDrag_.reset();
}

std::vector<ItemKey> ItemView::draggedKeys(std::size_t pressed) const {
    if (mode_ == SelectionMode::NoSelection) return {keyAt(pressed)};
    // (view index, key) of every selected key that has a row.
    std::vector<std::pair<std::size_t, ItemKey>> rows;
    if (selection_.count() <= count_) {
        for (const auto& r : selection_.ranges())
            for (ItemKey k = r.first;; ++k) {
                if (const std::optional<std::size_t> i = indexOfKey(k); i && *i < count_) rows.emplace_back(*i, k);
                if (k == r.last) break;
            }
    } else {
        for (std::size_t i = 0; i < count_; ++i)
            if (const ItemKey k = keyAt(i); selection_.contains(k)) rows.emplace_back(i, k);
    }
    std::sort(rows.begin(), rows.end());
    std::vector<ItemKey> keys;
    keys.reserve(rows.size());
    for (const auto& r : rows) keys.push_back(r.second);
    return keys;
}

bool ItemView::beginItemDrag(const PointerEvent& p, std::size_t index) {
    if (behindModel()) return false;  // keys and texts may be other rows'
    std::vector<ItemKey> keys = draggedKeys(index);
    Window* const win = window();
    const std::uint64_t gen = gen_;
    // App code may have selected disabled rows, which stay (user code: the model).
    std::erase_if(keys, [&](ItemKey k) { return gen == gen_ && !keyEnabled(k); });
    if (gone(win) || gen != gen_ || behindModel() || keys.empty()) return false;
    // The indices first (no user code), then the texts (user code: the model).
    std::vector<std::size_t> rows;
    rows.reserve(keys.size());
    for (ItemKey k : keys) rows.push_back(indexOfKey(k).value_or(npos));
    std::string text, first;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        std::string t = rows[i] < count_ ? itemText(rows[i]) : std::string();
        if (gone(win) || gen != gen_ || behindModel()) return false;
        if (i == 0) first = t;
        else text += '\n';
        text += t;
    }
    DragData data;
    data.setText(std::string(kTextFormat), std::move(text));
    data.setValue(std::string(kItemsFormat), DraggedItems{this, keys});
    DragOptions options;
    options.label = keys.size() > 1 ? first + " (+" + std::to_string(keys.size() - 1) + ")" : first;
    dragStarting.emit(keys, data, options);  // user code
    // A handler that removed the view, turned dragging off or changed the rows (the keys and
    // texts may name other data now) aborts the start: the press acts as a plain press.
    if (gone(win) || !dragEnabled_ || gen != gen_) return false;
    if (!startDrag(p, std::move(data), std::move(options))) return false;
    // The drag owns the pointer. No Cancel reaches the view (its row holds the capture, and a
    // Cancel does not bubble), so the presses of that pointer go here: the release must not
    // collapse the selection, a touch press is no tap, and the next press is no double click.
    lastPress_.reset();
    forgetPress(p.type, p.pointerId);
    itemDragStarted(p);
    return true;
}

DraggedItems* ItemView::activeDraggedItems() {
    DragData* d = sourceDragData();
    if (!d) return nullptr;
    // The session's own (non-const) data: the const accessor's value may be written.
    auto* items = const_cast<DraggedItems*>(d->value<DraggedItems>(kItemsFormat));
    return items && items->view == this ? items : nullptr;
}

void ItemView::dragKeysShifted(ItemKey first, std::int64_t delta) {
    DraggedItems* items = delta != 0 ? activeDraggedItems() : nullptr;
    if (!items) return;
    constexpr ItemKey kMax = std::numeric_limits<ItemKey>::max();
    const std::uint64_t n = delta > 0 ? static_cast<std::uint64_t>(delta)
                                      : static_cast<std::uint64_t>(-(delta + 1)) + 1;
    std::erase_if(items->keys, [&](ItemKey& k) {
        if (k < first) return false;
        if (delta > 0) {
            if (kMax - k < n) return true;
            k += n;
            return false;
        }
        if (k - first < n) return true;
        k -= n;
        return false;
    });
}

std::vector<ItemKey> ItemView::draggedKeys() {
    const DraggedItems* items = activeDraggedItems();
    return items ? items->keys : std::vector<ItemKey>{};
}

void ItemView::dragKeysRemoved(std::span<const ItemKey> removed) {
    DraggedItems* items = removed.empty() ? nullptr : activeDraggedItems();
    if (!items) return;
    std::vector<ItemKey> gone(removed.begin(), removed.end());
    std::sort(gone.begin(), gone.end());
    std::erase_if(items->keys, [&](ItemKey k) { return std::binary_search(gone.begin(), gone.end(), k); });
}

// ---- Accessibility ----

namespace {

// A part count or index as an int, saturating (the tree's part ids are 32-bit).
int partInt(std::size_t v) {
    return static_cast<int>(std::min<std::size_t>(v, static_cast<std::size_t>(std::numeric_limits<int>::max())));
}

}  // namespace

std::pair<std::size_t, std::size_t> ItemView::realisedRows() const {
    const std::size_t end = std::min(range_.second, count_);
    return {std::min(range_.first, end), end};
}

void ItemView::describeAccessibility(AccessInfo& out) const {
    ScrollArea::describeAccessibility(out);
    out.rowCount = partInt(count_);
}

int ItemView::accessibilityPartLimit() const {
    const std::size_t per = partsPerRow();
    return count_ > static_cast<std::size_t>(std::numeric_limits<int>::max()) / per ? std::numeric_limits<int>::max()
                                                                                     : partInt(count_ * per);
}

int ItemView::accessibilityFirstPart() const {
    const std::size_t first = realisedRows().first;
    const std::size_t per = partsPerRow();
    return first > static_cast<std::size_t>(std::numeric_limits<int>::max()) / per ? std::numeric_limits<int>::max()
                                                                                   : partInt(first * per);
}

int ItemView::accessibilityPartCount() const {
    const auto [first, end] = realisedRows();
    return partInt((end - first) * partsPerRow());  // the realised rows: a few screens at most
}

int ItemView::accessibilityPartParent(int index) const {
    // A cell's parent is its row; a row's is the view.
    const std::size_t sub = static_cast<std::size_t>(index) % partsPerRow();
    return sub == 0 ? -1 : index - static_cast<int>(sub);
}

int ItemView::accessibilityPartOfChild(const Widget& descendant) const {
    if (const Widget* field = editorField(); field && &descendant == field) {
        const std::optional<std::size_t> row = indexOfKey(edit_->key);
        return row && *row < count_ ? partInt(*row * partsPerRow()) : -1;
    }
    const auto* item = dynamic_cast<const ViewItem*>(descendant.parent());
    if (!item || item->view_ != this || item->index_ >= count_) return -1;
    const std::size_t per = partsPerRow();
    if (item->index_ > static_cast<std::size_t>(std::numeric_limits<int>::max()) / per - 1) return -1;
    const std::size_t rowPart = item->index_ * per;
    if (item->content() == &descendant) return partInt(rowPart);
    const std::span<const ViewItem::Cell> cells = item->cells();
    for (std::size_t c = 0; c < cells.size() && c + 1 < per; ++c)
        if (cells[c].widget == &descendant) return partInt(rowPart + 1 + c);
    return -1;
}

void ItemView::describeAccessibilityPart(int index, AccessInfo& out) const {
    const std::size_t per = partsPerRow();
    const std::size_t row = static_cast<std::size_t>(index) / per;
    const std::size_t sub = static_cast<std::size_t>(index) % per;
    if (row >= count_) return;
    if (sub == 0) describeAccessibilityRow(row, out);
    else describeAccessibilityCell(row, sub - 1, out);
}

Rect ItemView::accessibilityPartRect(int index) const {
    const std::size_t per = partsPerRow();
    const std::size_t row = static_cast<std::size_t>(index) / per;
    const std::size_t sub = static_cast<std::size_t>(index) % per;
    if (row >= count_) return {};
    // itemRect is in the frame of bounds() (window layout units at the current offset).
    const Rect r = sub == 0 ? itemRect(row) : accessibilityCellRect(row, sub - 1);
    const Rect clipped = r.intersect(bounds());
    return clipped.empty() ? Rect{} : clipped;
}

bool ItemView::accessibilityPartTakesPress(int index, Vec2 p, PointerType type) const {
    if (claimsPointerAt(p, type)) return false;
    return !onBranch(static_cast<std::size_t>(index) / partsPerRow(), p);
}

bool ItemView::onBranch(std::size_t index, Vec2 p) const {
    const ViewItem* const item = itemAt(index);
    return item && item->branch() != ViewItem::Branch::Leaf && branchRect(*item).contains(p);
}

bool ItemView::performAccessibilityPartAction(int index, AccessAction action, const AccessArgs& args) {
    const std::size_t per = partsPerRow();
    const std::size_t row = static_cast<std::size_t>(index) / per;
    const std::size_t sub = static_cast<std::size_t>(index) % per;
    if (row >= count_) return false;
    return sub == 0 ? performAccessibilityRowAction(row, action, args)
                    : performAccessibilityCellAction(row, sub - 1, action, args);
}

std::shared_ptr<detail::AccessPartTarget> ItemView::accessibilityPartTarget(int index) {
    const std::size_t per = partsPerRow();
    const std::size_t row = static_cast<std::size_t>(index) / per;
    const std::size_t sub = static_cast<std::size_t>(index) % per;
    auto target = std::make_shared<detail::AccessPartTarget>();
    target->cell = sub > 0;
    const std::optional<std::size_t> column = target->cell ? accessibilityCellColumn(sub - 1) : std::nullopt;
    if (row >= count_ || (target->cell && !column)) {
        target->gone = true;
        return target;
    }
    target->key = keyAt(row);
    target->second = column.value_or(0);
    // An element of the reader may hold its target for long, and many are bound at once: the released
    // ones are dropped when the list has doubled.
    if (targets_.size() >= targetsSweep_) {
        std::erase_if(targets_, [](const auto& t) { return t.expired(); });
        targetsSweep_ = std::max<std::size_t>(16, 2 * targets_.size());
    }
    targets_.push_back(target);
    return target;
}

int ItemView::accessibilityPartOfTarget(const detail::AccessPartTarget& target) const {
    const std::optional<std::size_t> row = target.gone ? std::nullopt : indexOfKey(target.key);
    if (!row || *row >= count_) return -1;
    const std::size_t per = partsPerRow();
    std::size_t sub = 0;
    if (target.cell) {
        const std::optional<std::size_t> cell = accessibilityColumnCell(static_cast<std::size_t>(target.second));
        if (!cell || *cell + 1 >= per) return -1;
        sub = *cell + 1;
    }
    if (*row > (static_cast<std::size_t>(std::numeric_limits<int>::max()) - sub) / per) return -1;
    return static_cast<int>(*row * per + sub);
}

void ItemView::describeAccessibilityRow(std::size_t index, AccessInfo& out) const {
    out.role = AccessRole::ListItem;
    if (behindModel()) {
        // As shown: the model may have another row there.
        const ViewItem* item = itemAt(index);
        out.name = item ? item->text() : std::string_view{};
    } else {
        // itemTextInto reads the model (user code) and is not const; it changes nothing in the view.
        const_cast<ItemView*>(this)->itemTextInto(index, out.name);
    }
    out.rowIndex = partInt(index);
    const ItemKey key = keyAt(index);
    const bool on = enabled() && shownEnabled(index);
    out.states.disabled = !on;
    out.states.selectable = mode_ != SelectionMode::NoSelection;
    out.states.selected = isSelected(key);
    out.states.focused = cur_ == index;
    if (!on) return;
    out.actions.add(AccessAction::Activate);
    out.actions.add(AccessAction::Focus);
    if (accessibilityCells() == 0) describeEditable(key, 0, out);
    // No ScrollForward: TalkBack's and VoiceOver's scroll gestures then reach the view, which
    // pages (a row's scroll would only reveal that row, and the list would never page).
}

void ItemView::describeEditable(ItemKey key, std::size_t column, AccessInfo& out) const {
    if (!mayEdit(key, column)) return;
    out.actions.add(AccessAction::SetText);
    out.actions.add(AccessAction::Edit);
    if (std::optional<std::string> text = modelEditText(key, column); text && *text != out.name)
        out.editText = std::move(text);
}

bool ItemView::performAccessibilityRowAction(std::size_t index, AccessAction action, const AccessArgs& args) {
    if (!enabled() || index >= count_ || !usable(index)) return false;
    switch (action) {
    case AccessAction::Activate:
        if (keysBehind()) return false;
        // Enter's emission (activateCurrent), for this row; the caller holds a DispatchGuard.
        emitActivated(keyAt(index));
        return true;
    case AccessAction::Focus: return setCurrent(keyAt(index));
    case AccessAction::SetText: return accessibilityCells() == 0 && setItemText(keyAt(index), 0, args.text);
    case AccessAction::Edit: return accessibilityCells() == 0 && !keysBehind() && beginEdit(keyAt(index), 0);
    default: return false;
    }
}

}  // namespace wb
