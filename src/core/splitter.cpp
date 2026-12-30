// Splitter: panes between draggable handles, with minimum sizes, stretch-weighted resizing and a
// touch slop around each handle.
#include "widgetbox/splitter.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "access_format.hpp"
#include "hold_hook.hpp"
#include "layout_detail.hpp"
#include "menu_detail.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {

constexpr float kMouseHalf = 3;  // a handle thinner than 6 is still 6 wide for the mouse
constexpr float kTouchHalf = 8;  // a touch within 8 of the centre line grabs the handle
constexpr std::array<std::string_view, 1> kParts{"handle"};
// A layout that moves a dragged pane by less than this (float remainders) does not rebase the drag.
constexpr float kRebaseTolerance = 0.01f;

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

Splitter::Desired* Splitter::desired(const Widget& pane) {
    for (Desired& d : desired_)
        if (d.pane == &pane) return &d;
    return nullptr;
}

void Splitter::setDesired(Widget& pane, float size) {
    if (Desired* d = desired(pane)) {
        d->size = size;
        return;
    }
    // Forgotten when the pane is destroyed (removed, or torn down with the window), so a new pane
    // can never inherit it. Children are destroyed before this splitter is.
    const Widget* key = &pane;
    desired_.push_back({key, size, pane.destroyed.connect([this, key] {
                            std::erase_if(desired_, [&](const Desired& d) { return d.pane == key; });
                        })});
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
    const Rect before = bounds();
    Widget::arrange(r);
    const bool horizontal = orientation_ == Orientation::Horizontal;
    followStart(horizontal && detail::rtl(*this), before);
    constexpr float inf = std::numeric_limits<float>::infinity();
    const float crossLen = horizontal ? r.h : r.w;
    const Size avail = horizontal ? Size{inf, crossLen} : Size{crossLen, inf};

    std::vector<Widget*> panes;
    for (const auto& c : children())
        if (c->visible()) panes.push_back(c.get());
    const std::size_t n = panes.size();
    const float room = std::max(0.f, (horizontal ? r.w : r.h) - thickness_ * static_cast<float>(n > 1 ? n - 1 : 0));

    std::vector<float> d(n), mins(n), stretch(n);
    auto preferred = [&](Widget& c) {
        const Size p = detail::preferredSize(c, avail);
        return horizontal ? p.w : p.h;
    };
    for (std::size_t i = 0; i < n; ++i) {
        const LayoutParams& lp = std::as_const(*panes[i]).layout();
        mins[i] = clean(horizontal ? lp.minSize.w : lp.minSize.h);
        stretch[i] = clean(lp.stretch);
    }

    // The desired sizes, made to fill the room. While a pane is hidden the fill is not written
    // back: the desired sizes stay those of the full layout, so a pane shown again (a stretch
    // pane, or every pane after a maximize) gets its earlier size back.
    bool keep = true;
    if (pending_) {
        const std::vector<float>& want = *pending_;
        for (std::size_t i = 0; i < n; ++i) d[i] = i < want.size() ? clean(want[i]) : clean(preferred(*panes[i]));
        const float total = sum(d);
        for (float& v : d) v = total > 0 ? v * room / total : room / static_cast<float>(n);
        pending_.reset();
        emitPending_ = true;
        requestAfterLayout();  // sizesChanged runs user code: after the layout pass
    } else if (n > 0) {
        for (std::size_t i = 0; i < n; ++i) {
            const Desired* w = desired(*panes[i]);
            d[i] = w ? w->size : clean(preferred(*panes[i]));
        }
        const float delta = room - sum(d);
        const float weights = sum(stretch);
        // Panes shown again after a drag or setSizes while they were hidden keep their desired
        // size; the others give way.
        std::vector<char> fixed(n, 0);
        std::size_t fixedCount = 0;
        bool fixedApplied = false;
        for (std::size_t i = 0; i < n; ++i)
                if (desired(*panes[i]) && std::find(panes_.begin(), panes_.end(), panes[i]) == panes_.end()) {
                    fixed[i] = 1;
                    ++fixedCount;
                }
        if (delta != 0 && fixedCount > 0 && fixedCount < n) {
            fixedApplied = true;
            float otherStretch = 0, fixedSum = 0;
            for (std::size_t i = 0; i < n; ++i) {
                if (fixed[i]) fixedSum += d[i];
                else otherStretch += stretch[i];
            }
            if (otherStretch > 0) {
                for (std::size_t i = 0; i < n; ++i)
                    if (!fixed[i]) d[i] += delta * stretch[i] / otherStretch;
            } else {
                float total = 0;
                for (std::size_t i = 0; i < n; ++i)
                    if (!fixed[i]) total += d[i] = std::max(0.f, d[i]);
                const float target = std::max(0.f, room - fixedSum);
                const float each = target / static_cast<float>(n - fixedCount);
                for (std::size_t i = 0; i < n; ++i)
                    if (!fixed[i]) d[i] = total > 0 ? d[i] * target / total : each;
            }
        } else if (delta != 0 && weights > 0) {
            // Unclamped: a resize that comes back restores them exactly.
            for (std::size_t i = 0; i < n; ++i) d[i] += delta * stretch[i] / weights;
        } else if (delta != 0 && room > 0) {
            // In proportion; with no room the proportions are kept as they were.
            for (float& v : d) v = std::max(0.f, v);
            const float total = sum(d);
            for (float& v : d) v = total > 0 ? v * room / total : room / static_cast<float>(n);
        }
        keep = n == children().size() || fixedApplied;
    }
    if (keep)
        for (std::size_t i = 0; i < n; ++i) setDesired(*panes[i], d[i]);

    // The laid-out sizes: the desired ones clamped to the minimums.
    std::vector<float> s(n);
    const float minTotal = sum(mins);
    if (n > 0 && minTotal >= room) {
        // No room for the minimums: each gets its minimum scaled down (0 with no room).
        for (std::size_t i = 0; i < n; ++i) s[i] = minTotal > 0 ? mins[i] * room / minTotal : 0.f;
    } else if (n > 0) {
        for (std::size_t i = 0; i < n; ++i) s[i] = std::max(d[i], mins[i]);
        if (const float delta = room - sum(s); delta != 0) spread(s, mins, nullptr, std::vector<char>(n, 1), delta);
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
        panes[i]->arrangeCached(detail::mirrorIf(mirrored_, r, pr));
        at += s[i];
    }

    // A live drag whose panes this layout moved goes on from the pointer's last position, keeping
    // how far the pointer is past the handle (a handle held at a minimum stays held). Changes
    // below kRebaseTolerance (float remainders) leave the drag as it is.
    if (drag_) {
        const bool samePanes = panes_.size() == n && sizes_.size() == n &&
                               std::equal(panes_.begin(), panes_.end(), panes.begin());
        for (std::size_t k = 0; k + 1 < n; ++k) {
            if (panes[k] != drag_->a || panes[k + 1] != drag_->b) continue;
            const std::size_t h = drag_->handle;
            const bool moved = !samePanes || h != k || std::abs(sizes_[h] - s[h]) > kRebaseTolerance ||
                               std::abs(sizes_[h + 1] - s[h + 1]) > kRebaseTolerance;
            drag_->handle = k;
            if (moved) {
                const float overshoot = drag_->a0 + (drag_->last - drag_->start) - drag_->cur;
                drag_->a0 = drag_->cur = s[k];
                drag_->b0 = s[k + 1];
                drag_->start = drag_->last - overshoot;
            }
            break;
        }
    }
    panes_.assign(panes.begin(), panes.end());
    // By serial: a new pane may have the address of one that went.
    if (!std::equal(panes.begin(), panes.end(), paneSerials_.begin(), paneSerials_.end(),
                    [](const Widget* pane, std::uint64_t serial) { return pane->serial() == serial; })) {
        paneSerials_.clear();
        for (const Widget* pane : panes) paneSerials_.push_back(pane->serial());
        ++handlesChange_;
    }
    sizes_ = std::move(s);
    // The current handle follows its pane; else it stays in range.
    if (n < 2) {
        current_ = 0;
    } else {
        const auto it = std::find(panes_.begin(), panes_.end() - 1, currentPane_);
        current_ = it != panes_.end() - 1 ? static_cast<std::size_t>(it - panes_.begin()) : std::min(current_, n - 2);
    }
    currentPane_ = current_ + 1 < n ? panes_[current_] : nullptr;
}

void Splitter::followStart(bool on, Rect before) {
    if (on == mirrored_) {
        if (drag_) drag_->start -= detail::startMoved(on, before, bounds());  // mainOf() grows to the left
        return;
    }
    mirrored_ = on;
    if (!drag_) {
        setHover(npos);  // the pointer's next move tells
        return;
    }
    // The drag goes on from where the pointer is, keeping how far it is past the handle.
    Drag& d = *drag_;
    const float overshoot = d.a0 + (d.last - d.start) - d.cur;
    d.b0 = d.a0 + d.b0 - d.cur;
    d.a0 = d.cur;
    d.last = -d.last;
    d.start = d.last - overshoot;
}

void Splitter::afterLayout() {
    if (emitPending_) {
        emitPending_ = false;
        sizesChanged.emit();
    }
}

void Splitter::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (!drag_ || drag_->type != type || drag_->id != pointerId) return;
    // No user code here: sizesChanged follows in afterLayout().
    if (dragChanged()) {
        emitPending_ = true;
        requestAfterLayout();
    }
    drag_.reset();
    invalidatePaint();
    refreshCursor();
}

Rect Splitter::handleRect(std::size_t i) const {
    const Rect b = bounds();
    if (orientation_ == Orientation::Horizontal)
        return detail::mirrorIf(mirrored_, b, {b.x + handles_[i], b.y, thickness_, b.h});
    return {b.x, b.y + handles_[i], b.w, thickness_};
}

std::size_t Splitter::handleAt(Vec2 p, PointerType type) const {
    const Rect b = bounds();
    const bool horizontal = orientation_ == Orientation::Horizontal;
    const float cross = horizontal ? p.y - b.y : p.x - b.x;
    if (!(cross >= 0 && cross < (horizontal ? b.h : b.w))) return npos;
    const float at = horizontal ? p.x - b.x : p.y - b.y;
    std::size_t best = npos;
    float bestDist = std::numeric_limits<float>::infinity();
    for (std::size_t i = 0; i < handles_.size(); ++i) {
        const float start = mirrored_ ? b.w - handles_[i] - thickness_ : handles_[i];  // from the left or top
        const float centre = start + thickness_ * 0.5f;
        const float d = std::abs(at - centre);
        bool in;
        if (type == PointerType::Touch) {
            in = d <= std::max(kTouchHalf, thickness_ * 0.5f);
        } else {
            const float lo = std::min(start, centre - kMouseHalf);
            const float hi = std::max(start + thickness_, centre + kMouseHalf);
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
    if (!handleLit()) return PlatformBackend::Cursor::Arrow;
    return orientation_ == Orientation::Horizontal ? PlatformBackend::Cursor::ResizeH : PlatformBackend::Cursor::ResizeV;
}

bool Splitter::handleLit() const { return drag_ || (state().has(WidgetState::Hovered) && hover_ != npos); }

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

bool Splitter::dragChanged() const {
    // Only a move sets sizes: a layout during the drag (a resize, a pane shown, hidden or
    // removed) is a refill, not a change. sizes() after a pane left is compared to nothing.
    return drag_->moved && (drag_->begin.size() != sizes_.size() || drag_->begin != sizes_);
}

void Splitter::endDrag() {
    if (!drag_) return;
    const bool changed = dragChanged();
    drag_.reset();
    invalidatePaint();
    refreshCursor();
    if (changed) sizesChanged.emit();  // last: a handler may remove this splitter (deferred)
}

bool Splitter::moveHandle(std::size_t h, float want) {
    if (h + 1 >= panes_.size() || h + 1 >= sizes_.size()) return false;
    // The minimums along the axis, read through the children.
    const Widget* a = nullptr;
    const Widget* b = nullptr;
    for (const auto& c : children()) {
        if (c.get() == panes_[h] && c->visible()) a = c.get();
        if (c.get() == panes_[h + 1] && c->visible()) b = c.get();
    }
    if (!a || !b) return false;
    const bool horizontal = orientation_ == Orientation::Horizontal;
    const float minA = clean(horizontal ? a->layout().minSize.w : a->layout().minSize.h);
    const float minB = clean(horizontal ? b->layout().minSize.w : b->layout().minSize.h);
    const float total = drag_ ? drag_->a0 + drag_->b0 : sizes_[h] + sizes_[h + 1];
    float na;
    if (minA > total - minB) na = sizes_[h];  // the two minimums do not fit: stay
    else na = std::clamp(want, minA, total - minB);
    const float nb = total - na;
    if (na == sizes_[h] && nb == sizes_[h + 1]) return false;
    sizes_[h] = na;
    sizes_[h + 1] = nb;
    // Every visible pane's desired size becomes what it shows now.
    for (const auto& c : children())
        for (std::size_t i = 0; i < panes_.size() && i < sizes_.size(); ++i)
            if (panes_[i] == c.get()) setDesired(*c, sizes_[i]);
    invalidateLayout();
    invalidatePaint();
    return true;
}

std::optional<std::size_t> Splitter::currentHandle() const {
    if (handles_.empty()) return std::nullopt;
    return std::min(current_, handles_.size() - 1);
}

bool Splitter::focusable() const {
    // Not a target of spatial navigation unless it has a tab stop (or has focus already).
    return !handles_.empty() && (tabStop_ || focusing_ || hasFocus());
}

void Splitter::setCurrent(std::size_t h) {
    current_ = h;
    currentPane_ = h < panes_.size() ? panes_[h] : nullptr;
}

void Splitter::focusChanged(bool gained) {
    // Shift+Tab into the splitter starts at its last handle.
    if (gained && !handles_.empty())
        if (const KeyEvent* k = detail::routedKey(); k && k->down && k->key == Key::Tab && k->mods.shift)
            setCurrent(handles_.size() - 1);
    invalidatePaint();
}

bool Splitter::focusHandle(std::size_t handle) {
    if (handle >= handles_.size()) return false;
    const std::size_t was = current_;
    const Widget* wasPane = currentPane_;
    setCurrent(handle);
    focusing_ = true;
    focus();
    focusing_ = false;
    if (!hasFocus()) {
        current_ = was;
        currentPane_ = wasPane;
        return false;
    }
    invalidatePaint();
    return true;
}

bool Splitter::handleKey(const KeyEvent& k) {
    // Keys bubble up from a focused pane: only a focused splitter takes them.
    if (!hasFocus() || !k.down || k.mods.ctrl || k.mods.alt || k.mods.super) return false;
    const bool horizontal = orientation_ == Orientation::Horizontal;
    const auto cur = currentHandle();
    if (!cur) return false;
    const std::size_t h = *cur;
    if (k.key == Key::Tab) {
        // Moves to the next (previous) handle before leaving.
        if (!tabStop_ || (k.mods.shift ? h == 0 : h + 1 >= handles_.size())) return false;
        setCurrent(k.mods.shift ? h - 1 : h + 1);
        invalidatePaint();
        return true;
    }
    if (k.mods.shift) return false;
    float want = 0;
    const bool arrow = k.key == Key::Left || k.key == Key::Right || k.key == Key::Up || k.key == Key::Down;
    const float at = h < sizes_.size() ? sizes_[h] : 0.f;
    const Key key = detail::sided(k.key, mirrored_);  // Right: towards the panes after the handle
    if (key == (horizontal ? Key::Right : Key::Down)) want = at + kKeyStep;
    else if (key == (horizontal ? Key::Left : Key::Up)) want = at - kKeyStep;
    else if (k.key == Key::PageDown) want = at + kKeyPageStep;
    else if (k.key == Key::PageUp) want = at - kKeyPageStep;
    else if (k.key == Key::Home) want = 0;
    else if (k.key == Key::End) want = std::numeric_limits<float>::max();
    else return false;
    if (drag_) return true;
    if (!keyMove(h, want)) return !arrow;  // an arrow that cannot move goes on to navigation
    return true;
}

bool Splitter::keyMove(std::size_t h, float want) {
    if (!moveHandle(h, want)) return false;
    handleMoved.emit(h);
    sizesChanged.emit();  // last: a handler may remove this splitter (deferred)
    return true;
}

float Splitter::mainLength() const {
    return orientation_ == Orientation::Horizontal ? bounds().w : bounds().h;
}

// --- Accessibility -------------------------------------------------------------------------------

void Splitter::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.actions.remove(AccessAction::Activate);  // activate() does nothing
}

int Splitter::accessibilityPartCount() const { return static_cast<int>(handles_.size()); }

void Splitter::describeAccessibilityPart(int index, AccessInfo& out) const {
    const auto h = static_cast<std::size_t>(index);
    const float total = mainLength();
    const float at = handles_[h];
    out.role = AccessRole::Slider;
    const Strings& strings = detail::stringsOf(*this);
    const detail::WholeNumber number(static_cast<long long>(index) + 1);
    detail::StringsInto::format(out.name, strings, StringId::SplitterHandle, {{"n", number.text()}});
    out.range = AccessRange{0, total, at, kKeyStep};
    detail::percentText(out.value, strings, total > 0 ? static_cast<int>(std::lround(at / total * 100.f)) : 0);
    out.states.disabled = !enabled();
    out.states.focused = hasFocus() && currentHandle() == h;
    if (enabled()) {
        out.actions.add(AccessAction::Increment);
        out.actions.add(AccessAction::Decrement);
    }
}

Rect Splitter::accessibilityPartRect(int index) const { return handleRect(static_cast<std::size_t>(index)); }

// One key step on handle `index`, as Right/Left (Down/Up when vertical) on it, left to right:
// the same keyMove, so the same signals. Like the keys, nothing during a drag.
bool Splitter::performAccessibilityPartAction(int index, AccessAction action, const AccessArgs& /*args*/) {
    if (action != AccessAction::Increment && action != AccessAction::Decrement) return false;
    if (!enabled() || drag_) return false;
    const auto h = static_cast<std::size_t>(index);
    const float at = h < sizes_.size() ? sizes_[h] : 0.f;
    return keyMove(h, action == AccessAction::Increment ? at + kKeyStep : at - kKeyStep);
}

std::shared_ptr<detail::AccessPartTarget> Splitter::accessibilityPartTarget(int index) {
    auto target = std::make_shared<detail::AccessPartTarget>();
    const auto h = static_cast<std::size_t>(index);
    if (h + 1 < paneSerials_.size()) {  // serials are never 0
        target->key = paneSerials_[h];
        target->second = paneSerials_[h + 1];
    }
    return target;
}

int Splitter::accessibilityPartOfTarget(const detail::AccessPartTarget& target) const {
    for (std::size_t h = 0; h + 1 < paneSerials_.size(); ++h)
        if (paneSerials_[h] == target.key && paneSerials_[h + 1] == target.second) return static_cast<int>(h);
    return -1;
}

bool Splitter::handleEvent(const Event& e) {
    if (auto* k = std::get_if<KeyEvent>(&e)) return handleKey(*k);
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
        // Defensive: a drag of this pointer whose end was never seen ends first (a dropped
        // capture ends it in captureDropped, a taken one with a Cancel). Its sizesChanged handler
        // may change the tree (removals wait): look for the handle again.
        if (drag_) {
            endDrag();
            if (removalPendingFor(*this)) return true;
            if (handleAt(p->pos, p->type) != h) return true;
        }
        capturePointer(*p);
        detail::HoldHook::continuousDrag(*this);  // held still then dragged, it keeps dragging
        Drag d;
        d.handle = h;
        d.a = panes_[h];
        d.b = panes_[h + 1];
        d.type = p->type;
        d.id = p->pointerId;
        d.start = d.last = mainOf(p->pos);
        d.a0 = sizes_[h];
        d.b0 = sizes_[h + 1];
        d.cur = d.a0;
        d.begin = sizes_;
        drag_ = std::move(d);
        setCurrent(h);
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
        float na = drag_->a0 + (drag_->last - drag_->start);
        if (!std::isfinite(na)) return true;
        // The two panes keep their sum from the drag's start (sizes_ may hold a held minimum).
        if (!moveHandle(h, na)) return true;
        drag_->cur = sizes_[h];
        drag_->moved = true;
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
    const WidgetStates plain = state() & ~(WidgetState::Hovered | WidgetState::Pressed);
    const WidgetStates restState = plain & ~WidgetState::Focused;
    // Resolved with the code skins (setSkin), like partStyle(0).
    const Style rest = resolvePartIn(theme(), restState, 0);
    const bool isFocused = hasFocus();
    const std::size_t cur = currentHandle().value_or(npos);
    const Style keyed = isFocused ? resolvePartIn(theme(), plain, 0) : rest;
    for (std::size_t i = 0; i < handles_.size(); ++i) {
        // The lit handle, or the one fading out after it (its animated style heads for the
        // resting look once the splitter is no longer Hovered or Pressed).
        const bool fading = !isFocused && !(state() & (WidgetState::Hovered | WidgetState::Pressed)).any();
        const Style& st = i == active_ && (handleLit() || fading) ? partStyle(0)
                          : isFocused && i == cur                 ? keyed
                                                                  : rest;
        const Rect hr = handleRect(i);
        detail::PartEffects fx(p, *this, 1, hr, st);
        detail::paintSkinOrFill(p, *this, 1, hr, st, st.radius);
        // The centred line is the part's mark, over the line's own rect (not squared).
        const float lw = clean(st.borderWidth);
        if (lw > 0) {
            const Rect line = horizontal ? Rect{hr.x + (hr.w - lw) * 0.5f, hr.y, lw, hr.h}
                                         : Rect{hr.x, hr.y + (hr.h - lw) * 0.5f, hr.w, lw};
            detail::paintMark(p, *this, 1, line, st, [&] {
                if (st.border.a != 0) p.fillRect(line, st.border);
            });
        }
    }
}

}  // namespace wb
