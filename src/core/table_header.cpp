// TableHeader: a TableView's sticky header (sections, resize edges).
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <type_traits>

#include "hold_hook.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/table_view.hpp"

namespace wb {

namespace {

constexpr std::array<std::string_view, 2> kHeaderParts{"section", "sortArrow"};
// The sort chevron: width, height, stroke and its gap before the title.
constexpr float kArrowW = 8, kArrowH = 4, kArrowStroke = 1.5f, kArrowGap = 4;

float positiveOr0(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

}  // namespace

TableHeader::TableHeader(Passkey, TableView& table) : table_(&table) {}

TableHeader::~TableHeader() { stopAutoScroll(); }

std::span<const std::string_view> TableHeader::styleParts() const { return kHeaderParts; }

const Style& TableHeader::sectionStyle(WidgetStates state) const {
    // The cache holds the states this widget uses; any other bit (ReadOnly, a future one) is
    // dropped first, so no state can index past the cache.
    constexpr WidgetStates kCached = WidgetState::Hovered | WidgetState::Pressed | WidgetState::Focused |
                                     WidgetState::Disabled | WidgetState::Checked;
    static_assert(kCached.bits() < std::tuple_size_v<decltype(cache_.styles)>);
    state &= kCached;
    const Theme& th = theme();
    if (cache_.theme != &th || cache_.generation != th.generation() || cache_.skins != codeSkinVersion() ||
        cache_.tag != tag()) {
        cache_.theme = &th;
        cache_.generation = th.generation();
        cache_.skins = codeSkinVersion();
        cache_.tag = tag();
        for (auto& s : cache_.styles) s.reset();
    }
    std::optional<Style>& slot = cache_.styles[state.bits()];
    if (!slot) slot = resolvePartIn(th, state, 0);  // the theme, then the code skins
    return *slot;
}

Size TableHeader::measure(Size) {
    const Style& sec = sectionStyle({});
    float line = 0;
    if (Context* ctx = context()) {
        const float scale = ctx->userScale() * (window() ? window()->dpiScale() : 1.0f);
        line = positiveOr0(ctx->fonts().metricsFor(detail::fontKeyOf(*this, sec), sec.fontSize, scale).lineHeight);
    }
    const float h = line + positiveOr0(sec.padding.top) + positiveOr0(sec.padding.bottom) +
                    positiveOr0(style().borderWidth);
    return {table_->naturalWidth(), h};
}

Rect TableHeader::sectionRect(std::size_t displayIndex) const {
    const TableView& t = *table_;
    const auto it = std::find(t.visible_.begin(), t.visible_.end(), displayIndex);
    if (it == t.visible_.end()) return {};
    const auto v = static_cast<std::size_t>(it - t.visible_.begin());
    const Rect b = bounds();
    // The body's placement (its overscroll bounce included), so the header follows the rows.
    // The body's columns start past a both-edges gutter's leading room; the header follows.
    const Rect cv = t.body_->contentViewport();
    const float lead = cv.x - t.body_->bounds().x;
    return t.body_->columnBox(v, {b.x + lead, b.y, cv.w, b.h}, t.body_->placementOffset().x);
}

bool TableHeader::fromRight() const { return table_->body_->fromRight(); }

float TableHeader::towardsEnd(float dx) const { return fromRight() ? -dx : dx; }

int TableHeader::accessibilityPartCount() const {
    return static_cast<int>(std::min<std::size_t>(table_->visible_.size(), 1u << 30));
}

void TableHeader::describeAccessibilityPart(int index, AccessInfo& out) const {
    const TableView& t = *table_;
    const auto v = static_cast<std::size_t>(index);
    if (v >= t.visible_.size()) return;
    const std::size_t column = t.visible_[v];
    const TableColumn& c = t.columns_[column];
    out.role = AccessRole::ColumnHeader;
    out.name = c.title;
    out.columnIndex = index;
    out.states.disabled = !enabled();
    if (t.sortColumn() == column) {
        if (t.sortOrder() == SortOrder::Ascending) out.value = detail::stringsOf(*this).get(StringId::TableAscending);
        else if (t.sortOrder() == SortOrder::Descending)
            out.value = detail::stringsOf(*this).get(StringId::TableDescending);
    }
    if (enabled() && t.sortingEnabled() && c.sortable) out.actions.add(AccessAction::Activate);
}

Rect TableHeader::accessibilityPartRect(int index) const {
    const TableView& t = *table_;
    const auto v = static_cast<std::size_t>(index);
    if (v >= t.visible_.size()) return {};
    // sectionRect is in the frame of bounds(); clipped to the header, as the section is drawn.
    const Rect clipped = sectionRect(t.visible_[v]).intersect(bounds());
    return clipped.empty() ? Rect{} : clipped;
}

bool TableHeader::accessibilityPartTakesPress(int index, Vec2 p, PointerType type) const {
    const auto v = static_cast<std::size_t>(index);
    return v < table_->visible_.size() && sectionAt(p) == table_->visible_[v] && edgeAt(p, type) == npos;
}

bool TableHeader::performAccessibilityPartAction(int index, AccessAction action, const AccessArgs& /*args*/) {
    TableView& t = *table_;
    const auto v = static_cast<std::size_t>(index);
    if (action != AccessAction::Activate || !enabled() || v >= t.visible_.size()) return false;
    const std::size_t column = t.visible_[v];
    if (!t.sortingEnabled() || !t.columns_[column].sortable) return false;
    t.clickSort(column);  // a click's sort
    return true;
}

std::shared_ptr<detail::AccessPartTarget> TableHeader::accessibilityPartTarget(int index) {
    const TableView& t = *table_;
    auto target = std::make_shared<detail::AccessPartTarget>();
    const auto v = static_cast<std::size_t>(index);
    if (v < t.visible_.size()) target->key = t.ids_[t.visible_[v]];
    else target->gone = true;
    return target;
}

int TableHeader::accessibilityPartOfTarget(const detail::AccessPartTarget& target) const {
    const TableView& t = *table_;
    for (std::size_t v = 0; v < t.visible_.size() && !target.gone; ++v)
        if (t.ids_[t.visible_[v]] == target.key) return static_cast<int>(v);
    return -1;
}

std::size_t TableHeader::sectionAt(Vec2 p) const {
    const Rect b = bounds();
    if (!b.contains(p)) return npos;
    for (std::size_t i : table_->visible_) {
        const Rect r = sectionRect(i);
        if (p.x >= r.x && p.x < r.x + r.w) return i;
    }
    return npos;
}

std::size_t TableHeader::edgeAt(Vec2 p, PointerType type) const {
    const Rect b = bounds();
    if (!b.contains(p)) return npos;
    const float zone = type == PointerType::Touch ? kTouchEdgeZone : kEdgeZone;
    const std::vector<std::size_t>& vis = table_->visible_;
    const std::vector<float>& ws = table_->ws_;
    std::size_t best = npos;
    float bestDist = std::numeric_limits<float>::infinity();
    for (std::size_t v = 0; v < vis.size() && v < ws.size(); ++v) {
        if (!table_->columns_[vis[v]].resizable) continue;
        const Rect r = sectionRect(vis[v]);
        const float d = fromRight() ? r.x - p.x : p.x - (r.x + r.w);  // past the section's end
        // Each side of the edge reaches at most a third into its section, so a narrow section
        // keeps a middle that presses (a touch zone is wide).
        const float side = d <= 0 ? ws[v] : (v + 1 < ws.size() ? ws[v + 1] : zone * 3);
        const float reach = std::min(zone, side / 3);
        if (std::abs(d) <= reach && std::abs(d) < bestDist) {
            best = vis[v];
            bestDist = std::abs(d);
        }
    }
    return best;
}

PlatformBackend::Cursor TableHeader::cursor() const {
    if (resize_ || (state().has(WidgetState::Hovered) && hoverEdge_ != npos)) return PlatformBackend::Cursor::ResizeH;
    return PlatformBackend::Cursor::Arrow;
}

void TableHeader::setHover(std::size_t section, std::size_t edge) {
    if (section == hoverSection_ && edge == hoverEdge_) return;
    hoverSection_ = section;
    hoverEdge_ = edge;
    invalidatePaint();
    refreshCursor();
}

void TableHeader::hoverWithinChanged(bool inside) {
    if (inside) return;
    hoverSection_ = hoverEdge_ = npos;
    invalidatePaint();
}

bool TableHeader::resizedSince(std::size_t index, const Resize& r) const {
    const TableColumn& c = table_->columns_[index];
    return c.width != r.stored0 || c.sizing != r.sizing0;
}

void TableHeader::endResize() {
    if (!resize_) return;
    const Resize r = *resize_;
    resize_.reset();
    invalidatePaint();
    refreshCursor();
    const std::size_t index = table_->indexOfId(r.column);
    if (index != npos && resizedSince(index, r)) table_->emitResized(index);  // last: user code
}

std::size_t TableHeader::dropIndex(std::size_t from, float dx) const {
    const std::vector<std::size_t>& vis = table_->visible_;
    const Rect r = sectionRect(from);
    const auto at = std::find(vis.begin(), vis.end(), from);
    if (!(r.w > 0) || !std::isfinite(dx) || at == vis.end()) return from;
    // Both grow from the first column to the last.
    const float centre = towardsEnd(r.x + r.w * 0.5f + dx);
    auto mid = [&](std::size_t i) {
        const Rect o = sectionRect(i);
        return towardsEnd(o.x + o.w * 0.5f);
    };
    // The last visible section whose centre the dragged one passed, on either side; hidden
    // columns never count, so a drag that passed no visible section moves nothing.
    std::size_t passed = from;
    for (auto it = at + 1; it != vis.end() && mid(*it) < centre; ++it) passed = *it;
    if (passed == from)
        for (auto it = std::make_reverse_iterator(at); it != vis.rend() && mid(*it) > centre; ++it) passed = *it;
    // moveColumn(from, passed) lands just after a section passed towards the end, just before one
    // passed towards the start.
    return passed;
}

float TableHeader::dragTravel(float pointerX) const {
    if (!press_) return 0;
    return pointerX - press_->grabX + towardsEnd(table_->body_->placementOffset().x - press_->scrollX0);
}

void TableHeader::followStart() {
    const bool right = fromRight();
    const Rect viewport = table_->body_->contentViewport();
    const float moved = detail::startMoved(right && fromRight_, std::exchange(viewport_, viewport), viewport);
    if (right == fromRight_) {
        if (moved != 0) moveHeld(moved);
        return;
    }
    fromRight_ = right;
    if (hoverSection_ != npos || hoverEdge_ != npos) {
        hoverSection_ = hoverEdge_ = npos;  // another section is under the pointer now: its next move tells
        refreshCursor();
    }
    invalidatePaint();
    if (resize_) {
        // The width goes on from what shows now, by the pointer's travel from here.
        const std::size_t index = table_->indexOfId(resize_->column);
        resize_->start = resize_->lastX;
        const float shown = index == npos ? 0.f : sectionRect(index).w;  // 0 for a column hidden meanwhile
        if (shown > 0) resize_->width0 = shown;
    }
    if (!press_) return;
    Press& pr = *press_;
    pr.scrollX0 = table_->body_->placementOffset().x;
    if (pr.swiped) {
        pr.start.x = pr.lastX;
        pr.panX0 = table_->body_->scrollOffset().x;
        return;
    }
    const std::size_t index = table_->indexOfId(pr.column);
    const Rect r = index == npos ? Rect{} : sectionRect(index);
    if (!(r.w > 0)) {  // hidden meanwhile: it has no place to hold it at
        stopAutoScroll();
        press_.reset();
        return;
    }
    // The pointer holds the section as far from its start as before.
    pr.grabX = right ? r.x + r.w - pr.fromStart : r.x + pr.fromStart;
    if (pr.dragging) pr.dx = dragTravel(pr.lastX);
}

void TableHeader::moveHeld(float moved) {
    if (resize_) resize_->start += moved;
    if (!press_) return;
    Press& pr = *press_;
    pr.grabX += moved;
    pr.panX0 -= moved;  // counted towards the end
    if (pr.dragging) pr.dx = dragTravel(pr.lastX);
    invalidatePaint();
}

void TableHeader::cancelGesture() {
    stopAutoScroll();
    if (press_) {
        press_.reset();
        invalidatePaint();
    }
    if (!resize_) return;
    const Resize r = *resize_;
    resize_.reset();
    const std::size_t index = table_->indexOfId(r.column);
    if (index != npos && resizedSince(index, r)) {
        table_->storeWidth(index, r.stored0);
        table_->columns_[index].sizing = r.sizing0;
        table_->widthsChanged();
    }
    invalidatePaint();
    refreshCursor();
}

bool TableHeader::cancelPointerGesture() {
    if (!press_ && !resize_) return false;
    cancelGesture();
    return true;
}

void TableHeader::armAutoScroll() {
    if (static_cast<std::uint64_t>(timer_) != 0 || !press_ || !press_->dragging) return;
    TableBody& body = *table_->body_;
    const Rect bb = body.bounds();
    if (!body.scrollsHorizontally()) return;
    const float x = press_->lastX;
    constexpr float m = ScrollArea::kAutoScrollMargin;
    if (!(x < bb.x + m || x > bb.x + bb.w - m)) return;
    Context* ctx = context();
    if (!ctx) return;
    timerCtx_ = ctx;
    lastStep_ = ctx->time();
    timer_ = ctx->addTimer(ScrollArea::kAutoScrollFrame, [this] { autoScrollStep(); });
}

void TableHeader::stopAutoScroll() {
    if (timerCtx_ && static_cast<std::uint64_t>(timer_) != 0) timerCtx_->cancelTimer(timer_);
    timer_ = TimerId{};
}

void TableHeader::autoScrollStep() {
    timer_ = TimerId{};  // fired
    Context* const ctx = timerCtx_;
    if (!ctx || !press_ || !press_->dragging || !window() || removalPendingFor(*this)) return;
    const double now = ctx->time();
    const double dt = std::clamp(now - lastStep_, 0.0, ScrollArea::kAutoScrollMaxStep);
    lastStep_ = now;
    // Only the horizontal axis: the point sits at the body's vertical centre.
    TableBody& body = *table_->body_;
    const Rect bb = body.bounds();
    const Vec2 q{press_->lastX, bb.y + bb.h * 0.5f};
    // At the content's end (or once the pointer left the edges) the steps stop; the next Move
    // near an edge starts them again.
    if (!body.autoScroll(q, static_cast<float>(dt))) return;
    const float dx = dragTravel(press_->lastX);
    if (std::isfinite(dx)) press_->dx = dx;
    invalidatePaint();
    armAutoScroll();
}

void TableHeader::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (press_ && press_->type == type && press_->id == pointerId) {
        stopAutoScroll();
        press_.reset();  // a dropped capture neither sorts nor moves
        invalidatePaint();
    }
    if (!resize_ || resize_->type != type || resize_->id != pointerId) return;
    // No user code here: columnResized follows in afterLayout().
    const std::size_t index = table_->indexOfId(resize_->column);
    if (index != npos && resizedSince(index, *resize_)) {
        emitPending_ = resize_->column;
        requestAfterLayout();
    }
    resize_.reset();
    invalidatePaint();
    refreshCursor();
}

void TableHeader::afterLayout() {
    if (!emitPending_) return;
    const std::size_t index = table_->indexOfId(*emitPending_);
    emitPending_.reset();
    if (index != npos) table_->emitResized(index);
}

bool TableHeader::handleEvent(const Event& e) {
    auto* p = std::get_if<PointerEvent>(&e);
    if (!p) return false;
    const bool resizing = resize_ && resize_->type == p->type && resize_->id == p->pointerId;
    const bool pressing = press_ && press_->type == p->type && press_->id == p->pointerId;
    switch (p->action) {
    case PointerAction::Down: {
        if (p->button != 0) return false;
        // Another pointer never takes over a resize or a press.
        if ((resize_ && !resizing) || (press_ && !pressing)) return true;
        // Defensive: a gesture of this pointer whose end was never seen ends first.
        press_.reset();
        if (resize_) {
            endResize();
            if (removalPendingFor(*this)) return true;
        }
        const std::size_t edge = edgeAt(p->pos, p->type);
        if (edge != npos) {
            if (p->clicks == 2) {
                table_->fitColumn(edge);  // user code: columnResized
                return true;
            }
            capturePointer(*p);
            detail::HoldHook::continuousDrag(*this);  // held still then dragged, it keeps resizing
            // From the displayed width (a stretched last column is wider than its stored one),
            // so the edge follows the pointer.
            resize_ = Resize{table_->ids_[edge], p->type, p->pointerId, p->pos.x, sectionRect(edge).w,
                             table_->columns_[edge].width, table_->columns_[edge].sizing, p->pos.x};
            setHover(sectionAt(p->pos), edge);
            invalidatePaint();
            refreshCursor();
            return true;
        }
        const std::size_t section = sectionAt(p->pos);
        if (section == npos) return false;
        // A press on a section (sorting and column dragging start here).
        capturePointer(*p);
        press_ = Press{table_->ids_[section], p->type, p->pointerId, p->pos, context() ? context()->time() : 0.0};
        press_->scrollX0 = table_->body_->placementOffset().x;
        press_->lastX = press_->grabX = p->pos.x;
        const Rect held = sectionRect(section);
        press_->fromStart = fromRight() ? held.x + held.w - p->pos.x : p->pos.x - held.x;
        invalidatePaint();
        return true;
    }
    case PointerAction::Move: {
        if (pressing) {
            Press& pr = *press_;
            if (pr.swiped) {
                // The swipe pans the body, following the finger from the Down.
                pr.lastX = p->pos.x;
                table_->body_->headerPan(pr.panX0 + towardsEnd(pr.start.x - p->pos.x));
                return true;
            }
            if (!pr.dragging) {
                if (pr.type == PointerType::Touch) {
                    // A long press drags; a quicker move past the slop is a swipe.
                    const float d = std::hypot(p->pos.x - pr.start.x, p->pos.y - pr.start.y);
                    if (!(d > kLongPressSlop)) return true;
                    const double held = (context() ? context()->time() : 0.0) - pr.time;
                    if (held >= (context() ? context()->gestureSettings().longPressSeconds : kLongPressSeconds)) {
                        pr.dragging = true;
                    } else {
                        pr.swiped = true;
                        pr.panX0 = table_->body_->scrollOffset().x;
                        invalidatePaint();
                        pr.lastX = p->pos.x;
                        table_->body_->headerPan(pr.panX0 + towardsEnd(pr.start.x - p->pos.x));
                        return true;
                    }
                } else if (std::abs(p->pos.x - pr.start.x) > kDragThreshold) {
                    pr.dragging = true;
                }
            }
            if (pr.dragging) {
                pr.lastX = p->pos.x;
                const float dx = dragTravel(p->pos.x);
                if (std::isfinite(dx) && dx != pr.dx) {
                    pr.dx = dx;
                    invalidatePaint();
                }
                armAutoScroll();
            }
            return true;
        }
        if (!resizing) {
            if (!resize_ && !press_) setHover(sectionAt(p->pos), edgeAt(p->pos, p->type));
            return false;
        }
        if (!holdsCapture(*p)) {
            endResize();
            return false;
        }
        const std::size_t index = table_->indexOfId(resize_->column);
        if (index == npos) {
            endResize();
            return true;
        }
        const float w = resize_->width0 + towardsEnd(p->pos.x - resize_->start);
        if (!std::isfinite(w)) return true;
        resize_->lastX = p->pos.x;
        // A FitContent or Stretch column becomes Fixed at the dragged width.
        bool changed = table_->storeWidth(index, w);
        if (TableColumn& c = table_->columns_[index]; c.sizing != ColumnSizing::Fixed) {
            c.sizing = ColumnSizing::Fixed;
            changed = true;
        }
        if (changed) table_->widthsChanged();
        return true;
    }
    case PointerAction::Up:
    case PointerAction::Cancel:
        if (resizing) {
            endResize();
            if (p->action == PointerAction::Up && !removalPendingFor(*this))
                setHover(sectionAt(p->pos), edgeAt(p->pos, p->type));
            return true;
        }
        if (pressing) {
            stopAutoScroll();
            const float travel = dragTravel(p->pos.x);
            const Press pr = *press_;
            press_.reset();
            invalidatePaint();
            if (p->action == PointerAction::Cancel || pr.swiped) return true;
            const std::size_t index = table_->indexOfId(pr.column);
            if (index == npos) return true;
            if (pr.dragging) {
                const float dx = travel;
                const std::size_t to = dropIndex(index, std::isfinite(dx) ? dx : pr.dx);
                if (to != index) table_->moveColumn(index, to);  // user code: columnMoved
            } else if (sectionAt(p->pos) == index) {
                table_->clickSort(index);  // user code: sortChanged
            }
            return true;
        }
        return false;
    case PointerAction::Leave:
        setHover(npos, npos);
        return false;
    }
    return false;
}

void TableHeader::paint(Painter& p) {
    const Style& s = style();
    const Rect b = bounds();
    detail::paintSkinOrFill(p, *this, 0, backgroundRect(), s, 0);
    const TableView& t = *table_;
    const WidgetStates base = state() & WidgetState::Disabled;
    const bool hovered = state().has(WidgetState::Hovered) && !resize_;
    const std::size_t pressed = press_ && !press_->swiped ? t.indexOfId(press_->column) : npos;
    const bool dragging = pressed != npos && press_->dragging;
    const std::size_t sorted = t.sortColumn().value_or(npos);
    const bool right = fromRight();
    auto section = [&](std::size_t i, Rect r) {
        if (!(r.w > 0) || r.x >= b.x + b.w || r.x + r.w <= b.x) return;
        WidgetStates st = base;
        if (hovered && !dragging && i == hoverSection_) st |= WidgetState::Hovered;
        if (i == pressed) st |= WidgetState::Pressed;
        if (i == sorted) st |= WidgetState::Checked;
        // The parts' slots: section 1, sortArrow 2.
        const Style& ss = sectionStyle(st);
        {
            detail::PartEffects fx(p, *this, 1, r, ss);
            detail::paintSkinOrFill(p, *this, 1, r, ss, 0);
        }
        const float bw = positiveOr0(ss.borderWidth);
        // Places left to right in the section, each reflected in it as it is drawn.
        const auto placed = [&](Rect box) { return detail::mirrorIf(right, r, box); };
        if (bw > 0 && ss.border.a > 0) p.fillRect(placed({r.x + r.w - bw, r.y, bw, r.h}), ss.border);
        Rect in = r.inset(ss.padding);
        if (!(in.w > 0) || !(in.h > 0)) return;
        if (i == sorted && in.w > kArrowW) {
            // The chevron at the end, up for ascending; the title keeps clear of it.
            const float cx = placed({in.x + in.w - kArrowW * 0.5f, in.y, 0, 0}).x, cy = in.y + in.h * 0.5f;
            const float hy = t.sortOrder_ == SortOrder::Ascending ? kArrowH * 0.5f : -kArrowH * 0.5f;
            const std::array<Vec2, 3> pts{Vec2{cx - kArrowW * 0.5f, cy + hy}, Vec2{cx, cy - hy},
                                          Vec2{cx + kArrowW * 0.5f, cy + hy}};
            const Style& as = partStyle(1);
            const Rect shape{cx - kArrowW * 0.5f, cy - kArrowH * 0.5f, kArrowW, kArrowH};
            detail::paintMark(p, *this, 2, detail::markBox(shape), as,
                              [&] { p.strokePolyline(pts, kArrowStroke, as.foreground); });
            in.w = std::max(0.f, in.w - kArrowW - kArrowGap);
            if (!(in.w > 0)) return;
        }
        TextOptions opts;
        opts.maxWidth = in.w;
        opts.elide = true;
        detail::paintText(p, *this, ss, t.columns_[i].title, placed(in), ss.foreground, opts, t.columns_[i].align);
    };
    p.pushClip(b);
    for (std::size_t i : t.visible_)
        if (!(dragging && i == pressed)) section(i, sectionRect(i));
    if (dragging) {
        // The dragged section follows the pointer, over the others.
        Rect r = sectionRect(pressed);
        r.x += press_->dx;
        section(pressed, r);
    }
    p.popClip();
    // The bottom line.
    const float lw = positiveOr0(s.borderWidth);
    if (lw > 0 && s.border.a > 0) p.fillRect({b.x, b.y + b.h - lw, b.w, lw}, s.border);
}

bool TableHeader::touchDragPending(PointerType type, std::uint64_t id) const {
    return press_ && press_->type == PointerType::Touch && press_->type == type && press_->id == id &&
           !press_->dragging && !press_->swiped;
}

void TableHeader::dropTouchDrag(PointerType type, std::uint64_t id) {
    if (!touchDragPending(type, id)) return;
    press_.reset();
    invalidatePaint();
}

}  // namespace wb
