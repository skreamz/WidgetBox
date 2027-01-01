// The gesture arena: per-window arbitration between recognisers (gesture.hpp, "Arbitration").
#include "gesture_arena.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <utility>

#include "tree_detail.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_edit.hpp"

namespace wb::detail {

namespace {

bool live(GestureState s) {
    return s == GestureState::Possible || s == GestureState::Began || s == GestureState::Changed;
}
bool begun(GestureState s) { return s == GestureState::Began || s == GestureState::Changed; }
bool finite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }
bool listed(const std::vector<GestureRecognizer*>& v, const GestureRecognizer* r) {
    return std::find(v.begin(), v.end(), r) != v.end();
}

}  // namespace

// Every entry point holds one: members_ entries removed meanwhile go null and are erased when
// the outermost ends. `dispatching`: the entry may run user code, so it is also a dispatch scope
// (a removal a handler requests waits for it). The scope closes after the erase.
struct GestureArena::Busy {
    GestureArena& arena;
    std::optional<Context::DispatchGuard> guard;
    Busy(GestureArena& a, bool dispatching) : arena(a) {
        if (dispatching) guard.emplace(a.ctx());
        ++arena.busy_;
    }
    ~Busy() {
        if (--arena.busy_ == 0) std::erase(arena.members_, nullptr);
    }
    Busy(const Busy&) = delete;
    Busy& operator=(const Busy&) = delete;
};

GestureArena::GestureArena(Window& w) : win_(w) {}

GestureArena::~GestureArena() {
    if (settleTimer_ != TimerId::Invalid) ctx().cancelTimer(settleTimer_);
    for (GestureRecognizer* r : members_)
        if (r) {
            r->arena_ = nullptr;
            r->resetSequence();
        }
}

Context& GestureArena::ctx() const { return *win_.ctx_; }

GestureArena::Track* GestureArena::find(PointerType pt, std::uint64_t pid) {
    for (Track& t : tracks_)
        if (t.type == pt && t.id == pid) return &t;
    return nullptr;
}

bool GestureArena::tracks(PointerType pt, std::uint64_t pid) const {
    return std::any_of(tracks_.begin(), tracks_.end(),
                       [&](const Track& t) { return t.type == pt && t.id == pid; });
}

bool GestureArena::longPressTracks(PointerType pt, std::uint64_t pid) const {
    return std::any_of(members_.begin(), members_.end(), [&](const GestureRecognizer* r) {
        return r && live(r->state_) && r->indexOf(pt, pid) >= 0 && dynamic_cast<const LongPressRecognizer*>(r);
    });
}

bool GestureArena::dragPressPending(Window& w, PointerType pt, std::uint64_t pid) {
    if (w.ctx_->dragPressSource(w, pt, pid)) return true;
    const auto cap = w.findCapture({pt, pid});
    if (cap == w.captures_.end()) return false;
    // The built-in touch long-press drags: an item view's row drag, a tab bar's reorder or drag
    // out, a table header's column drag.
    for (const Widget* x = cap->widget; x; x = x->parent()) {
        if (const auto* v = dynamic_cast<const ItemView*>(x); v && v->rowDragPending(pt, pid)) return true;
        if (const auto* b = dynamic_cast<const TabBar*>(x); b && b->touchDragPending(pt, pid)) return true;
        if (const auto* h = dynamic_cast<const TableHeader*>(x); h && h->touchDragPending(pt, pid)) return true;
    }
    return false;
}

void GestureArena::forgetInScrollAreas(Widget& w, PointerType pt, std::uint64_t pid) {
    for (Widget* x = &w; x; x = x->parent())
        if (auto* area = dynamic_cast<ScrollArea*>(x)) area->forgetTouch(pt, pid);
}

void GestureArena::dropDragPresses(Widget& w, PointerType pt, std::uint64_t pid) {
    for (Widget* x = &w; x; x = x->parent()) {
        if (auto* v = dynamic_cast<ItemView*>(x)) v->dropTouchDrag(pt, pid);
        if (auto* b = dynamic_cast<TabBar*>(x)) b->dropTouchDrag(pt, pid);
        if (auto* h = dynamic_cast<TableHeader*>(x)) h->dropTouchDrag(pt, pid);
    }
}

void GestureArena::forgetPresses(Widget& w, PointerType pt, std::uint64_t pid, const Widget* stop) {
    for (Widget* x = &w; x && x != stop; x = x->parent()) {
        if (auto* v = dynamic_cast<ItemView*>(x)) v->forgetPress(pt, pid);
        else if (auto* t = dynamic_cast<TextEdit*>(x)) t->forgetPress(pt, pid);
    }
}

void GestureArena::eraseTrack(PointerType pt, std::uint64_t pid) {
    std::erase_if(tracks_, [&](const Track& t) { return t.type == pt && t.id == pid; });
}

void GestureArena::addMember(GestureRecognizer& r) {
    if (r.arena_ == this) return;
    if (r.arena_) r.arena_->detach(r);  // left over from another window (never expected)
    r.arena_ = this;
    members_.push_back(&r);
}

void GestureArena::removeMember(GestureRecognizer& r) {
    r.arena_ = nullptr;
    auto it = std::find(members_.begin(), members_.end(), &r);
    if (it == members_.end()) return;
    if (busy_ > 0) *it = nullptr;
    else members_.erase(it);
}

void GestureArena::leave(GestureRecognizer& r) {
    r.resetSequence();
    removeMember(r);
}

bool GestureArena::reaches(const GestureRecognizer& r, const PointerEvent& e, const Widget& target,
                           const Widget* consumer) const {
    if (!r.enabled_ || e.button != 0 || (e.type == PointerType::Mouse && !r.acceptsMouse_)) return false;
    for (const Widget* w = &target; w; w = w->parent()) {
        if (w == r.widget_) return true;
        if (w == consumer) break;
    }
    return false;
}

bool GestureArena::pending() const {
    return std::any_of(members_.begin(), members_.end(), [](const GestureRecognizer* r) {
        return r && r->count_ == 0 && !r->waiting_ && r->state_ == GestureState::Possible;
    });
}

void GestureArena::beforeDown(const PointerEvent& e, Widget* target) {
    Busy busy(*this, true);
    // Before dispatch the consumer is unknown: the Down reaches the recognisers up to the root.
    // pointerDown judges again with the consumer.
    for (std::size_t i = 0; i < members_.size(); ++i) {
        GestureRecognizer* r = members_[i];
        if (!r || r->count_ != 0 || r->waiting_ || r->state_ != GestureState::Possible) continue;
        if (!target || target->window() != &win_ || !reaches(*r, e, *target, nullptr)) markFailed(*r);
    }
    settle();
    tidy();
}

void GestureArena::pointerDown(const PointerEvent& e, Widget& target, Widget* consumer) {
    Busy busy(*this, true);
    if (target.window() != &win_) return;
    // Rule 3: the next Down resolves what has no pointer and is pending (a deadline), when the
    // Down does not reach it: it fails, so what waits for it wins.
    for (std::size_t i = 0; i < members_.size(); ++i) {
        GestureRecognizer* r = members_[i];
        if (!r || r->count_ != 0 || r->waiting_ || r->state_ != GestureState::Possible) continue;
        if (!reaches(*r, e, target, consumer)) markFailed(*r);
    }
    settle();
    tidy();  // what that resolved leaves, so it can join this Down afresh
    // A Down handler may have hidden the target, or taken or dropped its capture: nothing joins.
    const auto cap = win_.findCapture({e.type, e.pointerId});
    if (cap != win_.captures_.end() && cap->widget && target.window() == &win_) {
        bool joined = false;
        skippedWaiter_ = false;
        const auto each = [&](auto&& fn) {
            for (Widget* w = &target; w; w = w->parent()) {
                if (w->window() != &win_) break;
                // By index: a handler may add or remove recognisers.
                for (std::size_t i = 0;; ++i) {
                    const std::span<const std::unique_ptr<GestureRecognizer>> list = w->gestures();
                    if (i >= list.size()) break;
                    fn(*list[i]);
                }
                if (w == consumer) break;
            }
        };
        each([&](GestureRecognizer& r) { join(r, e, target, joined); });
        // A waiter from an earlier Down that this Down resolved (a tap whose double tap failed
        // at this Down) joins it afresh: a tap is never lost to waiting.
        if (skippedWaiter_) {
            settle();  // user code: the target or its capture may have gone meanwhile
            const auto still = win_.findCapture({e.type, e.pointerId});
            if (still != win_.captures_.end() && still->widget && target.window() == &win_)
                each([&](GestureRecognizer& r) {
                    if (r.arena_ != this || r.count_ != 0 || r.waiting_ || live(r.state_)) return;
                    leave(r);
                    join(r, e, target, joined);
                });
        }
    }
    settle();
    tidy();
}

void GestureArena::join(GestureRecognizer& r, const PointerEvent& e, Widget& target, bool& joined) {
    if (!r.enabled_ || e.button != 0 || (e.type == PointerType::Mouse && !r.acceptsMouse_)) return;
    if (r.arena_ == this) {
        if (r.indexOf(e.type, e.pointerId) >= 0) return;
        // Waiting, with no pointer, from an earlier sequence: it is not in this one.
        if (r.waiting_ && r.count_ == 0) {
            skippedWaiter_ = true;
            return;
        }
    }
    const std::optional<Vec2> local = r.widget_->mapFromWindow(e.pos);
    if (!local || !finite(*local)) return;
    if (!find(e.type, e.pointerId)) tracks_.push_back({e.type, e.pointerId, &target, e.pos});
    const GestureRecognizer::Pointer p{e.pointerId, e.type, *local, *local, ctx().time()};
    const int most = std::clamp(r.maxPointers(), 1, kMaxGesturePointers);
    if (begun(r.state_)) {
        if (r.count_ >= most) return;  // rule 6: a begun recogniser at its maximum ignores it
        r.addPointer(p);
        joined = true;
        r.pointerDown(p);
        return;
    }
    if (r.state_ != GestureState::Possible) {
        // Failed or finished: it keeps the pointer, so it resets only when every finger lifts.
        if (r.arena_ == this && r.addPointer(p)) joined = true;
        return;
    }
    addMember(r);
    const bool added = r.addPointer(p);
    joined = joined || added;
    // Rule 6: one pointer too many fails it.
    if (!added || r.count_ > most) {
        markFailed(r);
        return;
    }
    // Rule 5: controls keep their clicks.
    if (r.yieldsToControls() && &target != r.widget_ && target.isFocusable() && target.enabled()) {
        markFailed(r);
        return;
    }
    // A pointer already won during this Down (a recogniser that wins at its Down) goes on only
    // to recognisers linked with a winner.
    if (const Track* t = find(e.type, e.pointerId); t && t->won) {
        bool linked = false;
        for (const GestureRecognizer* o : members_)
            if (o && o != &r && (begun(o->state_) || o->state_ == GestureState::Ended) &&
                o->indexOf(e.type, e.pointerId) >= 0 && listed(r.with_, o))
                linked = true;
        if (!linked) {
            markFailed(r);
            return;
        }
    }
    // Rule 6: a multi-finger recogniser with enough fingers makes every ScrollArea from its
    // widget up to the root forget them, so they never scroll it.
    if (const int least = std::clamp(r.minPointers(), 1, kMaxGesturePointers); least >= 2 && r.count_ >= least)
        forgetInScrollAreas(r);
    r.pointerDown(p);
}

void GestureArena::forgetInScrollAreas(const GestureRecognizer& r) {
    for (Widget* w = r.widget_; w; w = w->parent()) {
        auto* area = dynamic_cast<ScrollArea*>(w);
        if (!area) continue;
        for (const GestureRecognizer::Pointer& q : r.pointers()) area->forgetTouch(q.type, q.id);
    }
}

GestureArena::Fed GestureArena::pointerEvent(const PointerEvent& e) {
    Track* t = find(e.type, e.pointerId);
    if (!t) return Fed::Pass;
    const bool ends = e.action == PointerAction::Up || e.action == PointerAction::Cancel;
    if (!ends && e.action != PointerAction::Move) return Fed::Pass;
    // Another button of a tracked mouse or pen: not the gesture's.
    if (e.action == PointerAction::Up && e.button != 0) return t->won ? Fed::Taken : Fed::Pass;
    Busy busy(*this, true);
    const PointerType pt = e.type;
    const std::uint64_t pid = e.pointerId;
    if (t->ignored) {
        if (ends) eraseTrack(pt, pid);
        return Fed::Taken;
    }
    t->pos = e.pos;
    bool won = t->won;
    if (e.action == PointerAction::Cancel) {
        cancelPointer(pt, pid);
    } else {
        offer(e);
        if (const Track* now = find(pt, pid)) won = won || now->won;
        if (e.action == PointerAction::Up) {
            // Every recogniser lets the pointer go; a begun one left with none ends.
            for (std::size_t i = 0; i < members_.size(); ++i) {
                GestureRecognizer* r = members_[i];
                if (!r || r->indexOf(pt, pid) < 0) continue;
                r->removePointer(pt, pid);
                if (begun(r->state_) && r->count_ == 0) {
                    r->state_ = GestureState::Ended;
                    r->clearDeadline();
                    notify(*r, GestureState::Ended);
                }
            }
            if (const Track* now = find(pt, pid)) won = won || now->won;
            eraseTrack(pt, pid);
        }
    }
    settle();
    tidy();
    return won ? Fed::Taken : Fed::Pass;
}

void GestureArena::offer(const PointerEvent& e) {
    for (std::size_t i = 0; i < members_.size(); ++i) {
        GestureRecognizer* r = members_[i];
        if (!r || !live(r->state_)) continue;
        const int k = r->indexOf(e.type, e.pointerId);
        if (k < 0) continue;
        // Rule 7: a built-in at or inside this recogniser's widget takes the Move first.
        if (e.action == PointerAction::Move && builtInTakes(e, *r)) continue;
        const std::optional<Vec2> local = r->widget_->mapFromWindow(e.pos);
        if (!local || !finite(*local)) {
            if (begun(r->state_)) cancelBegun(*r);
            else markFailed(*r);
            settle();
            continue;
        }
        r->pointers_[static_cast<std::size_t>(k)].pos = *local;
        const GestureRecognizer::Pointer p = r->pointers_[static_cast<std::size_t>(k)];
        if (e.action == PointerAction::Move) r->pointerMoved(p);
        else r->pointerUp(p);
        settle();
    }
}

Widget* GestureArena::capturer(PointerType pt, std::uint64_t pid) {
    const auto cap = win_.findCapture({pt, pid});
    return cap != win_.captures_.end() ? cap->widget : nullptr;
}

bool GestureArena::builtInTakes(const PointerEvent& e, const GestureRecognizer& r) {
    // A pointer won meanwhile goes to its winners only: no built-in sees this Move.
    if (const Track* t = find(e.type, e.pointerId); !t || t->won) return false;
    Widget* const from = capturer(e.type, e.pointerId);
    if (!from) return false;
    const Widget* const source = ctx().dragPressSource(win_, e.type, e.pointerId);
    bool takes = false;
    // The Move is dispatched to the capturer and bubbles: the built-ins on that path, innermost
    // first, up to r's widget, whose own recognisers come after the built-ins on it.
    for (Widget* w = from; w; w = w->parent()) {
        if (!takes && w == source) takes = ctx().dragPressWouldStart(win_, e);
        if (!takes)
            if (const auto* area = dynamic_cast<const ScrollArea*>(w)) {
                const std::optional<Vec2> local = area->mapFromWindow(e.pos);
                if (local && finite(*local)) {
                    PointerEvent here = e;
                    here.pos = *local;
                    // An item view's touch row drag is judged before its pan (handleEvent).
                    if (const auto* view = dynamic_cast<const ItemView*>(area))
                        takes = view->rowDragWouldStart(here);
                    if (!takes) takes = area->panWouldStart(here);
                }
            }
        if (w == r.widget_) return takes;
    }
    return false;  // r's widget is not on the path: nothing on it lies inside r
}

bool GestureArena::innerDragPending(const GestureRecognizer& r) {
    for (const GestureRecognizer::Pointer& q : r.pointers()) {
        const Widget* source = ctx().dragPressSource(win_, q.type, q.id);
        if (source && source != r.widget_ && within(source, *r.widget_)) return true;
        // An item view on the path below r's widget (none when r's widget is not on it).
        const Widget* w = capturer(q.type, q.id);
        const ItemView* view = nullptr;
        for (; w && w != r.widget_; w = w->parent())
            if (const auto* v = dynamic_cast<const ItemView*>(w); v && !view && v->rowDragPending(q.type, q.id))
                view = v;
        if (view && w) return true;
    }
    return false;
}

void GestureArena::cancelPointer(PointerType pt, std::uint64_t pid) {
    for (std::size_t i = 0; i < members_.size(); ++i) {
        GestureRecognizer* r = members_[i];
        if (!r || r->indexOf(pt, pid) < 0) continue;
        if (begun(r->state_)) cancelBegun(*r);
        else markFailed(*r);
    }
    for (GestureRecognizer* r : members_)
        if (r) r->removePointer(pt, pid);
    eraseTrack(pt, pid);
}

void GestureArena::claimed(std::uint64_t id, PointerType t) {
    if (!find(t, id)) return;
    Busy busy(*this, true);
    cancelPointer(t, id);
    settle();
    tidy();
}

void GestureArena::markFailed(GestureRecognizer& r) {
    if (r.state_ != GestureState::Possible) return;
    r.state_ = GestureState::Failed;
    r.waiting_ = false;
    r.clearDeadline();
}

void GestureArena::cancelBegun(GestureRecognizer& r) {
    if (!begun(r.state_)) return;
    r.state_ = GestureState::Cancelled;
    r.clearDeadline();
    notify(r, GestureState::Cancelled);
}

void GestureArena::notify(GestureRecognizer& r, GestureState s) { r.notify(s); }

GestureArena::Block GestureArena::blockOf(const GestureRecognizer& r) const {
    Block b = Block::Clear;
    for (const GestureRecognizer* o : r.requires_) {
        if (o->arena_ != this) continue;  // not in this sequence: counts as failed
        if (begun(o->state_) || o->state_ == GestureState::Ended) return Block::Lost;
        if (o->state_ == GestureState::Possible) b = Block::Waits;
    }
    return b;
}

void GestureArena::requestWin(GestureRecognizer& r, bool continuous) {
    if (r.arena_ != this || r.state_ != GestureState::Possible || r.waiting_) return;
    Busy busy(*this, true);
    switch (blockOf(r)) {
        case Block::Lost: markFailed(r); break;
        case Block::Waits:
            r.waiting_ = true;
            r.waitContinuous_ = continuous;
            break;
        case Block::Clear: win(r, continuous); break;
    }
}

void GestureArena::win(GestureRecognizer& r, bool continuous) {
    r.waiting_ = false;
    // Rule 2: every other recogniser on its pointers fails unless linked; rule 3: what waits for
    // it fails.
    for (std::size_t i = 0; i < members_.size(); ++i) {
        GestureRecognizer* o = members_[i];
        if (!o || o == &r || o->state_ != GestureState::Possible) continue;
        bool shares = false;
        for (int k = 0; k < r.count_ && !shares; ++k) {
            const GestureRecognizer::Pointer& p = r.pointers_[static_cast<std::size_t>(k)];
            shares = o->indexOf(p.type, p.id) >= 0;
        }
        if ((shares && !listed(r.with_, o)) || listed(o->requires_, &r)) markFailed(*o);
    }
    // The pointers it wins now: each gets one muted Cancel through the window (below).
    std::array<Window::PointerKey, kMaxGesturePointers> keys{};
    std::array<Vec2, kMaxGesturePointers> at{};
    int n = 0;
    for (int k = 0; k < r.count_; ++k) {
        const GestureRecognizer::Pointer& p = r.pointers_[static_cast<std::size_t>(k)];
        Track* t = find(p.type, p.id);
        if (!t || t->won) continue;
        t->won = true;
        keys[static_cast<std::size_t>(n)] = {t->type, t->id};
        at[static_cast<std::size_t>(n)] = t->pos;
        ++n;
    }
    const GestureState s = continuous ? GestureState::Began : GestureState::Ended;
    r.state_ = s;
    if (!continuous) r.clearDeadline();
    for (int k = 0; k < n; ++k)
        win_.cancelForGesture(keys[static_cast<std::size_t>(k)], at[static_cast<std::size_t>(k)]);
    // A Cancel handler may have stopped it (removeGesture, hiding its widget).
    if (r.arena_ == this && r.state_ == s) notify(r, s);
}

void GestureArena::requestChange(GestureRecognizer& r) {
    if (r.arena_ != this || !begun(r.state_)) return;
    Busy busy(*this, true);
    r.state_ = GestureState::Changed;
    notify(r, GestureState::Changed);
}

void GestureArena::requestEnd(GestureRecognizer& r) {
    if (r.arena_ != this || !begun(r.state_)) return;
    Busy busy(*this, true);
    r.state_ = GestureState::Ended;
    r.clearDeadline();
    notify(r, GestureState::Ended);
}

void GestureArena::requestFail(GestureRecognizer& r) {
    if (r.arena_ != this || !live(r.state_)) return;
    Busy busy(*this, true);
    if (begun(r.state_)) cancelBegun(r);
    else markFailed(r);
}

void GestureArena::deadline(GestureRecognizer& r) {
    if (r.arena_ != this || !live(r.state_)) return;
    Busy busy(*this, true);
    // Rule 7: the inner drag source wins over a long press around it.
    if (r.state_ == GestureState::Possible && dynamic_cast<const LongPressRecognizer*>(&r) &&
        innerDragPending(r))
        markFailed(r);
    else
        r.deadlinePassed();
    settle();
    tidy();
}

void GestureArena::settle() {
    for (bool again = true; again;) {
        again = false;
        for (std::size_t i = 0; i < members_.size(); ++i) {
            GestureRecognizer* r = members_[i];
            if (!r || !r->waiting_ || r->state_ != GestureState::Possible) continue;
            const Block b = blockOf(*r);
            if (b == Block::Waits) continue;
            if (b == Block::Lost) markFailed(*r);
            else win(*r, r->waitContinuous_);
            again = true;
            break;
        }
    }
}

void GestureArena::tidy() {
    for (std::size_t i = 0; i < members_.size(); ++i) {
        GestureRecognizer* r = members_[i];
        if (r && r->count_ == 0 && !r->waiting_ && r->timer_ == TimerId::Invalid) leave(*r);
    }
    for (auto it = tracks_.begin(); it != tracks_.end();) {
        const PointerType pt = it->type;
        const std::uint64_t pid = it->id;
        const bool held = std::any_of(members_.begin(), members_.end(), [&](const GestureRecognizer* r) {
            return r && r->indexOf(pt, pid) >= 0;
        });
        if (it->ignored || held) {
            ++it;
        } else if (it->won) {
            it->ignored = true;  // its winners went: Taken until its Up
            ++it;
        } else {
            it = tracks_.erase(it);
        }
    }
}

template <class Gone>
void GestureArena::dropWhere(Gone gone) {
    Busy busy(*this, false);
    for (std::size_t i = 0; i < members_.size(); ++i) {
        GestureRecognizer* r = members_[i];
        if (r && gone(*r->widget_)) leave(*r);
    }
    for (auto it = tracks_.begin(); it != tracks_.end();) {
        const bool targetGone = it->target && gone(*it->target);
        if (targetGone) it->target = nullptr;
        if (it->won || it->ignored || !targetGone) {
            ++it;
            continue;
        }
        // Its hit target went (its capture was dropped, so routing ignores the rest of it): the
        // recognisers above let it go, failing.
        const PointerType pt = it->type;
        const std::uint64_t pid = it->id;
        for (GestureRecognizer* r : members_) {
            if (!r || r->indexOf(pt, pid) < 0) continue;
            markFailed(*r);
            r->removePointer(pt, pid);
        }
        it = tracks_.erase(it);
    }
    afterStop();
}

void GestureArena::afterStop() {
    // A won pointer whose winners all stopped is ignored until its Up (rule 8).
    for (Track& t : tracks_) {
        if (!t.won || t.ignored) continue;
        const PointerType pt = t.type;
        const std::uint64_t pid = t.id;
        const bool winner = std::any_of(members_.begin(), members_.end(), [&](const GestureRecognizer* r) {
            return r && live(r->state_) && r->indexOf(pt, pid) >= 0;
        });
        if (winner) continue;
        t.ignored = true;
        for (GestureRecognizer* r : members_)
            if (r) r->removePointer(pt, pid);
    }
    tidy();
    // What waited for a stopped recogniser resolves in the next update (no user code here).
    if (std::any_of(members_.begin(), members_.end(), [](const GestureRecognizer* r) { return r && r->waiting_; }))
        scheduleSettle();
}

void GestureArena::dropIn(const Widget& w, bool /*silent*/) {
    dropWhere([&](const Widget& x) { return within(&x, w); });
}

void GestureArena::dropOutsideModal() {
    if (!win_.modal()) return;
    dropWhere([&](const Widget& x) { return !win_.inModalRegion(x, true); });
}

void GestureArena::detach(GestureRecognizer& r) {
    if (r.arena_ != this) return;
    Busy busy(*this, false);
    leave(r);
    afterStop();
}

void GestureArena::disable(GestureRecognizer& r) {
    if (r.arena_ != this) return;
    Busy busy(*this, true);
    cancelBegun(r);
    if (r.arena_ == this) detach(r);
    settle();
    tidy();
}

void GestureArena::cancelAll() {
    if (members_.empty() && tracks_.empty() && settleTimer_ == TimerId::Invalid) return;
    {
        Busy busy(*this, true);
        for (std::size_t i = 0; i < members_.size(); ++i) {
            GestureRecognizer* r = members_[i];
            if (r && r->arena_ == this) cancelBegun(*r);
        }
        // Every pointer is forgotten, a won one too: a platform may never send its Up (iOS gives
        // each touch a fresh id), and its later events find no track and route as usual (its
        // winners' capture went with the win's Cancel).
        tracks_.clear();
        for (std::size_t i = 0; i < members_.size(); ++i)
            if (GestureRecognizer* r = members_[i]) leave(*r);
    }
    // A Cancelled handler may have scheduled a settle meanwhile: it goes too, after them.
    if (settleTimer_ != TimerId::Invalid) ctx().cancelTimer(std::exchange(settleTimer_, TimerId::Invalid));
}

void GestureArena::scheduleSettle() {
    if (settleTimer_ != TimerId::Invalid) return;
    settleTimer_ = ctx().addTimer(0, [this] {
        settleTimer_ = TimerId::Invalid;
        Busy busy(*this, true);
        settle();
        tidy();
    });
}

}  // namespace wb::detail
