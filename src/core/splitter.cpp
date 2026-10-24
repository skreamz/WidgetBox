// Splitter: panes between draggable handles, with minimum sizes, stretch-weighted resizing and a
// touch slop around each handle.
#include "widgetbox/splitter.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include "layout_detail.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {

constexpr float kMouseHalf = 3;  // a handle thinner than 6 is still 6 wide for the mouse
constexpr float kTouchHalf = 8;  // a touch within 8 of the centre line grabs the handle
constexpr std::array<std::string_view, 1> kParts{"handle"};

float clean(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

float sum(const std::vector<float>& v) {
    float s = 0;
    for (float x : v) s += x;
    return s;
}

// Spreads delta over the panes flagged in `who`, weighted by `w` (by the current sizes when
// `w` is null; equally when those weights are all 0), never taking a pane below its minimum.
// Returns what could not be absorbed (only when shrinking).
float spread(std::vector<float>& s, const std::vector<float>& mins, const std::vector<float>* w,
             std::vector<char> who, float delta) {
    const std::size_t n = s.size();
    for (std::size_t round = 0; round <= n && delta != 0; ++round) {
        float total = 0;
        std::size_t count = 0;
        for (std::size_t i = 0; i < n; ++i)
            if (who[i]) {
                total += w ? (*w)[i] : s[i];
                ++count;
            }
        if (count == 0) break;
        const bool equal = !(total > 0);
        bool clamped = false;
        float absorbed = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (!who[i]) continue;
            float give = delta * (equal ? 1.f / static_cast<float>(count) : (w ? (*w)[i] : s[i]) / total);
            if (s[i] + give < mins[i]) {
                give = std::min(0.f, mins[i] - s[i]);
                who[i] = 0;
                clamped = true;
            }
            s[i] += give;
            absorbed += give;
        }
        delta -= absorbed;
        if (!clamped) return 0;
    }
    return delta;
}

}  // namespace

std::span<const std::string_view> Splitter::styleParts() const { return kParts; }

Splitter& Splitter::setSizes(std::vector<float> sizes) {
    pending_ = std::move(sizes);
    invalidateLayout();
    return *this;
}

Splitter& Splitter::setHandleThickness(float t) {
    t = clean(t);
    if (t == thickness_) return *this;
    thickness_ = t;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

float Splitter::remembered(const Widget& pane) const {
    for (const Want& w : want_)
        if (w.pane == &pane) return w.size;
    return -1;
}

void Splitter::remember(const Widget& pane, float size) {
    for (Want& w : want_)
        if (w.pane == &pane) {
            w.size = size;
            return;
        }
    want_.push_back({&pane, size});
}

Size Splitter::measure(Size available) {
    const bool horizontal = orientation_ == Orientation::Horizontal;
    constexpr float inf = std::numeric_limits<float>::infinity();
    const Size avail = horizontal ? Size{inf, available.h} : Size{available.w, inf};
    float main = 0, cross = 0;
    std::size_t n = 0;
    for (const auto& c : children()) {
        if (!c->visible()) continue;
        const Size s = detail::preferredSize(*c, avail);
        main += horizontal ? s.w : s.h;
        cross = std::max(cross, horizontal ? s.h : s.w);
        ++n;
    }
    if (n > 1) main += thickness_ * static_cast<float>(n - 1);
    return horizontal ? Size{main, cross} : Size{cross, main};
}

void Splitter::arrange(Rect r) {
    Widget::arrange(r);
    const bool horizontal = orientation_ == Orientation::Horizontal;
    constexpr float inf = std::numeric_limits<float>::infinity();
    const float crossLen = horizontal ? r.h : r.w;
    const Size avail = horizontal ? Size{inf, crossLen} : Size{crossLen, inf};

    std::vector<Widget*> panes;
    for (const auto& c : children())
        if (c->visible()) panes.push_back(c.get());
    const std::size_t n = panes.size();
    const float room = std::max(0.f, (horizontal ? r.w : r.h) - thickness_ * static_cast<float>(n > 1 ? n - 1 : 0));

    // Forget panes that are no longer children (compared, never dereferenced).
    std::erase_if(want_, [&](const Want& w) {
        return std::none_of(children().begin(), children().end(), [&](const auto& c) { return c.get() == w.pane; });
    });

    std::vector<float> s(n), mins(n), stretch(n);
    auto preferred = [&](Widget& c) {
        const Size p = detail::preferredSize(c, avail);
        return horizontal ? p.w : p.h;
    };
    for (std::size_t i = 0; i < n; ++i) {
        const LayoutParams& lp = std::as_const(*panes[i]).layout();
        mins[i] = clean(horizontal ? lp.minSize.w : lp.minSize.h);
        stretch[i] = clean(lp.stretch);
    }
    if (pending_) {
        const std::vector<float>& want = *pending_;
        for (std::size_t i = 0; i < n; ++i) s[i] = i < want.size() ? clean(want[i]) : clean(preferred(*panes[i]));
        const float total = sum(s);
        for (float& v : s) v = total > 0 ? v * room / total : room / static_cast<float>(n);
        pending_.reset();
        emitPending_ = true;
        requestAfterLayout();  // sizesChanged runs user code: after the layout pass
    } else {
        for (std::size_t i = 0; i < n; ++i) {
            const float w = remembered(*panes[i]);
            s[i] = w >= 0 ? w : clean(preferred(*panes[i]));
        }
    }

    const float minTotal = sum(mins);
    if (n > 0 && minTotal >= room) {
        // No room for the minimums: each gets its minimum scaled down (0 with no room).
        for (std::size_t i = 0; i < n; ++i) s[i] = minTotal > 0 ? mins[i] * room / minTotal : 0.f;
    } else if (n > 0) {
        for (std::size_t i = 0; i < n; ++i) s[i] = std::max(s[i], mins[i]);
        float delta = room - sum(s);
        if (delta != 0) {
            std::vector<char> stretchy(n), all(n, 1);
            bool any = false;
            for (std::size_t i = 0; i < n; ++i) any |= (stretchy[i] = stretch[i] > 0) != 0;
            if (any) delta = spread(s, mins, &stretch, stretchy, delta);
            if (delta != 0) delta = spread(s, mins, nullptr, all, delta);
        }
        // Rounding: the largest pane takes the remainder.
        const float rest = room - sum(s);
        if (rest != 0) {
            auto big = std::max_element(s.begin(), s.end());
            *big = std::max(0.f, *big + rest);
        }
    }

    // Place the panes and the handles.
    handles_.clear();
    float at = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (i > 0) {
            handles_.push_back(at);
            at += thickness_;
        }
        const Rect pr = horizontal ? Rect{r.x + at, r.y, s[i], r.h} : Rect{r.x, r.y + at, r.w, s[i]};
        panes[i]->arrangeCached(pr);
        at += s[i];
        remember(*panes[i], s[i]);
    }

    // A live drag whose panes the layout resized follows from the pointer's last position.
    if (drag_) {
        // (When other panes came or went, the two dragged ones may still be neighbours, at a new
        // index: the drag goes on from there.)
        const bool samePanes = panes_.size() == n && sizes_.size() == n &&
                               std::equal(panes_.begin(), panes_.end(), panes.begin());
        for (std::size_t k = 0; k + 1 < n; ++k) {
            if (panes[k] != drag_->a || panes[k + 1] != drag_->b) continue;
            const std::size_t h = drag_->handle;
            if (!samePanes || h != k || sizes_[h] != s[h] || sizes_[h + 1] != s[h + 1]) {
                drag_->handle = k;
                drag_->a0 = s[k];
                drag_->b0 = s[k + 1];
                drag_->start = drag_->last;
            }
            break;
        }
        // A drag whose capture was dropped (hidden, disabled, moved away) ends after this layout.
        if (!(state() & Pressed)) requestAfterLayout();
    }
    panes_.assign(panes.begin(), panes.end());
    sizes_ = std::move(s);
}

void Splitter::afterLayout() {
    if (drag_ && !(state() & Pressed)) endDrag();
    if (emitPending_) {
        emitPending_ = false;
        sizesChanged.emit();
    }
}

Rect Splitter::handleRect(std::size_t i) const {
    const Rect b = bounds();
    if (orientation_ == Orientation::Horizontal) return {b.x + handles_[i], b.y, thickness_, b.h};
    return {b.x, b.y + handles_[i], b.w, thickness_};
}

std::size_t Splitter::handleAt(Vec2 p, PointerType type) const {
    const Rect b = bounds();
    const bool horizontal = orientation_ == Orientation::Horizontal;
    const float cross = horizontal ? p.y - b.y : p.x - b.x;
    if (!(cross >= 0 && cross < (horizontal ? b.h : b.w))) return npos;
    const float at = mainOf(p) - (horizontal ? b.x : b.y);
    std::size_t best = npos;
    float bestDist = std::numeric_limits<float>::infinity();
    for (std::size_t i = 0; i < handles_.size(); ++i) {
        const float centre = handles_[i] + thickness_ * 0.5f;
        const float d = std::abs(at - centre);
        bool in;
        if (type == PointerType::Touch) {
            in = d <= std::max(kTouchHalf, thickness_ * 0.5f);
        } else {
            const float lo = std::min(handles_[i], centre - kMouseHalf);
            const float hi = std::max(handles_[i] + thickness_, centre + kMouseHalf);
            in = at >= lo && at < hi;
        }
        if (in && d < bestDist) {
            best = i;
            bestDist = d;
        }
    }
    return best;
}

bool Splitter::claimsPointerAt(Vec2 p, PointerType type) const { return handleAt(p, type) != npos; }

PlatformBackend::Cursor Splitter::cursor() const {
    const bool over = drag_ || ((state() & Hovered) && hover_ != npos);
    if (!over) return PlatformBackend::Cursor::Arrow;
    return orientation_ == Orientation::Horizontal ? PlatformBackend::Cursor::ResizeH : PlatformBackend::Cursor::ResizeV;
}

void Splitter::setHover(std::size_t h) {
    if (h != npos) active_ = h;
    if (h == hover_) return;
    hover_ = h;
    invalidatePaint();
    refreshCursor();
}

bool Splitter::dragPanesValid(std::size_t& handle) const {
    if (!drag_) return false;
    bool aOk = false, bOk = false;
    for (const auto& c : children()) {
        if (c.get() == drag_->a) aOk = c->visible();
        if (c.get() == drag_->b) bOk = c->visible();
    }
    if (!aOk || !bOk) return false;
    for (std::size_t i = 0; i + 1 < panes_.size(); ++i)
        if (panes_[i] == drag_->a) {
            if (panes_[i + 1] != drag_->b || i + 1 >= sizes_.size()) return false;
            handle = i;
            return true;
        }
    return false;
}

void Splitter::endDrag() {
    if (!drag_) return;
    const bool changed = drag_->begin != sizes_;
    drag_.reset();
    invalidatePaint();
    refreshCursor();
    if (changed) sizesChanged.emit();  // last: a handler may remove this splitter (deferred)
}

bool Splitter::handleEvent(const Event& e) {
    auto* p = std::get_if<PointerEvent>(&e);
    if (!p) return false;
    const bool ours = drag_ && drag_->type == p->type && drag_->id == p->pointerId;
    switch (p->action) {
    case PointerAction::Down: {
        if (p->button != 0) return false;
        const std::size_t h = handleAt(p->pos, p->type);
        if (h == npos || h + 1 >= panes_.size() || h + 1 >= sizes_.size()) return false;
        // Another pointer never takes over a live drag.
        if (drag_ && !ours) {
            PointerEvent first = *p;
            first.type = drag_->type;
            first.pointerId = drag_->id;
            if (holdsCapture(first)) return true;
        }
        // A drag whose capture was dropped and that no layout has ended yet ends now. Its
        // sizesChanged handler may change the tree (removals wait): look for the handle again.
        if (drag_) {
            endDrag();
            if (removalPendingFor(*this)) return true;
            if (handleAt(p->pos, p->type) != h) return true;
        }
        capturePointer(*p);
        Drag d;
        d.handle = h;
        d.a = panes_[h];
        d.b = panes_[h + 1];
        d.type = p->type;
        d.id = p->pointerId;
        d.start = d.last = mainOf(p->pos);
        d.a0 = sizes_[h];
        d.b0 = sizes_[h + 1];
        d.begin = sizes_;
        drag_ = std::move(d);
        setHover(h);
        invalidatePaint();
        return true;
    }
    case PointerAction::Move: {
        if (!ours) {
            setHover(handleAt(p->pos, p->type));
            return false;
        }
        if (!holdsCapture(*p)) {
            endDrag();
            return false;
        }
        std::size_t h = 0;
        if (!dragPanesValid(h)) {
            endDrag();
            return true;
        }
        drag_->handle = h;
        drag_->last = mainOf(p->pos);
        const float total = drag_->a0 + drag_->b0;
        // The minimums along the axis, read through the children (a and b are verified children).
        const Widget* a = nullptr;
        const Widget* b = nullptr;
        for (const auto& c : children()) {
            if (c.get() == drag_->a) a = c.get();
            if (c.get() == drag_->b) b = c.get();
        }
        const bool horizontal = orientation_ == Orientation::Horizontal;
        const float minA = clean(horizontal ? a->layout().minSize.w : a->layout().minSize.h);
        const float minB = clean(horizontal ? b->layout().minSize.w : b->layout().minSize.h);
        float na = drag_->a0 + (drag_->last - drag_->start);
        if (!std::isfinite(na)) return true;
        if (minA > total - minB) na = sizes_[h];  // the two minimums do not fit: stay
        else na = std::clamp(na, minA, total - minB);
        const float nb = total - na;
        if (na == sizes_[h] && nb == sizes_[h + 1]) return true;
        sizes_[h] = na;
        sizes_[h + 1] = nb;
        remember(*a, na);
        remember(*b, nb);
        invalidateLayout();
        invalidatePaint();
        handleMoved.emit(h);
        return true;
    }
    case PointerAction::Up:
    case PointerAction::Cancel:
        if (!ours) return false;
        endDrag();
        if (p->action == PointerAction::Up) setHover(handleAt(p->pos, p->type));
        return true;
    case PointerAction::Leave: return false;
    }
    return false;
}

void Splitter::paintContent(Painter& p) {
    if (handles_.empty()) return;
    const bool horizontal = orientation_ == Orientation::Horizontal;
    const std::uint8_t restState = state() & static_cast<std::uint8_t>(~(Hovered | Pressed));
    const Style rest = theme().resolve(typeName(), tag(), restState, kParts[0]);
    for (std::size_t i = 0; i < handles_.size(); ++i) {
        const Style& st = i == active_ ? partStyle(0) : rest;
        const Rect hr = handleRect(i);
        if (st.background.a != 0) p.fillRoundedRect(hr, st.radius, st.background);
        const float lw = clean(st.borderWidth);
        if (st.border.a != 0 && lw > 0) {
            const Rect line = horizontal ? Rect{hr.x + (hr.w - lw) * 0.5f, hr.y, lw, hr.h}
                                         : Rect{hr.x, hr.y + (hr.h - lw) * 0.5f, hr.w, lw};
            p.fillRect(line, st.border);
        }
    }
}

}  // namespace wb
