#include "widgetbox/widget.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <exception>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "animation_detail.hpp"
#include "focus_nav.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "prompt_glyphs.hpp"
#include "source_walk.hpp"
#include "tree_detail.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "layout_detail.hpp"

namespace wb {

// Runs no user code: all teardown (and the destroyed signal) happens in teardown().
Widget::~Widget() {
    // Deleted with no teardown: the widgets it labels are still linked, and lose their name. After
    // a teardown `destroyed` has unlinked them. It sets their windows' flags and no more.
    tellLabeled();
    gestures_.reset();  // before the rest: each recogniser leaves its arena and cancels its deadline
    detail::FocusNav::forgetRemembered(*this);  // no focus group keeps a dangling memory
    if (auto* c = context()) c->forget(*this);
}

void Widget::teardown(std::unique_ptr<Widget> self) noexcept {
    std::optional<Context::DispatchGuard> guard;
    if (auto* c = self->context()) guard.emplace(*c);
    self->dying_ = true;
    self->notifyUnavailable();  // clears focus (and blurred fires) while the widget is fully alive
    while (!self->children_.empty()) {
        auto child = std::move(self->children_.back());
        self->children_.pop_back();
        child->parent_ = nullptr;
        teardown(std::move(child));
    }
    self->destroyed.emit();
    self.reset();
}

Context* Widget::context() const { return window_ ? &window_->context() : nullptr; }

bool Widget::removalPendingFor(const Widget& w) const {
    const Context* c = context();
    return c && c->removalPending(w);
}

void Widget::attach(std::unique_ptr<Widget> child, std::size_t index, bool appear) {
    child->parent_ = this;
    child->invalidateTimeScale();  // its subtree's product changes with the new parent
    if (child->hasHitSlop()) slopChildLinked(*this, true);
    child->setWindow(window_);
    child->noteStateChange();  // a disabled parent, say
    index = std::min(index, children_.size());
    Widget& c = *child;
    children_.insert(children_.begin() + static_cast<std::ptrdiff_t>(index), std::move(child));
    if (window_) window_->scopesMayGain(c);
    invalidateLayout();
    if (appear && c.shownInWindow()) c.queueAppear();
}

bool Widget::shownInWindow() const {
    if (!window_) return false;
    for (const Widget* x = this; x; x = x->parent_)
        if (!x->visible_ || x->dying_) return false;
    return true;
}

void Widget::queueAppear() {
    Context* c = context();
    if (!c || c->tearingDown_ || window_->tearingDown_) return;
    // One entry per subtree: an ancestor's walk covers this widget.
    for (const Widget* x = this; x; x = x->parent_)
        if (x->appearQueued_) return;
    appearQueued_ = true;
    c->animator().core().appears.push_back(this);
}

bool Widget::exiting() const { return visual_ && visual_->exiting; }

bool Widget::canExit() const {
    const Context* c = context();
    if (!c || c->tearingDown_ || window_->tearingDown_ || exiting() || dying_ || c->removalPending(*this))
        return false;
    // Its own visibility is the caller's: checked before it hides the widget, not after.
    for (const Widget* x = parent_; x; x = x->parent_)
        if (!x->visible_ || x->dying_) return false;
    return style().triggers.disappear != nullptr;
}

bool Widget::startExit(bool removes) {
    Context& c = *context();
    detail::AnimatorCore& core = c.animator().core();
    detail::AnimOwner o{};
    try {
        o = core.startTrigger(*this, style().triggers.disappear, true);
    } catch (...) {
        // A host setter threw while the exit's first values applied: the widget ends hidden (or
        // removed) as if the exit had finished, and the error comes out of the next update().
        c.deferError(std::current_exception());
        return false;
    }
    if (o.generation == 0) return false;
    if (dying_ || visible_ || exiting() || c.removalPending(*this)) {
        // A setter re-showed, removed or hid it again meanwhile: this exit is moot.
        try {
            core.stop(o.slot, o.generation);
        } catch (...) {
            c.deferError(std::current_exception());
        }
        return false;
    }
    detail::WidgetVisual& v = visual();
    v.exitDirection = arrangedDirection_.value_or(layoutDirection());
    v.exiting = true;
    v.exitRemoves = removes;
    v.exit = o;
    core.exits.push_back(this);
    return true;
}

void Widget::noteArrangedDirection() { arrangedDirection_ = layoutDirection(); }

void Widget::cancelExit() {
    Context* c = context();
    if (!c) return;
    try {
        c->animator().core().cancelExit(*this);  // the exit is forgotten before its revert runs
    } catch (...) {
        c->deferError(std::current_exception());  // a revert setter threw: the next update rethrows
    }
}

std::size_t Widget::indexOf(const Widget& child) const {
    for (std::size_t i = 0; i < children_.size(); ++i)
        if (children_[i].get() == &child) return i;
    return npos;
}

using detail::within;

const char* Widget::moveRefusal(const Widget& newParent, bool& refused) const {
    refused = true;
    // A widget whose removal waits for its exit counts as being removed.
    auto going = [](const Widget* x) {
        return x->dying_ || x->pendingRemoval_ || (x->visual_ && x->visual_->exitRemoves);
    };
    for (const Widget* x = this; x; x = x->parent_)
        if (going(x)) return "wb::Widget::moveTo: the widget is being removed";
    for (const Widget* x = &newParent; x; x = x->parent_)
        if (going(x)) return "wb::Widget::moveTo: the new parent is being removed";
    refused = false;
    if (!parent_) return "wb::Widget::moveTo: the widget has no parent (a window root, an overlay or a detached top)";
    if (!window_ || !newParent.window_)
        return "wb::Widget::moveTo: the widget and the new parent must be in windows";
    if (window_->ctx_ != newParent.window_->ctx_)
        return "wb::Widget::moveTo: the widget and the new parent must be in windows of the same Context";
    if (within(&newParent, *this)) return "wb::Widget::moveTo: the new parent is this widget or inside it";
    return nullptr;
}

void Widget::reparent(Widget& newParent, std::size_t index) {
    Widget* old = parent_;
    auto it = std::find_if(old->children_.begin(), old->children_.end(),
                           [this](const auto& u) { return u.get() == this; });
    const bool wasFixed = fixedTextSize();
    const LayoutDirection wasDirection = layoutDirection();
    auto self = std::move(*it);
    old->children_.erase(it);
    if (hasHitSlop()) slopChildLinked(*old, false);
    old->invalidateLayout();
    newParent.attach(std::move(self), index, false);  // moveTo decides whether it appears
    if (fixedTextSize() != wasFixed) fixedTextSizeChanged();  // no user code
    if (layoutDirection() != wasDirection) layoutDirectionChanged();  // no user code
    if (old == &newParent) return;
    // A press inside goes on, for the new ancestors only.
    if (window_) {
        const Widget* both = old;
        while (both && !within(&newParent, *both)) both = both->parent_;
        window_->pressesLeave(*this, *old, both);
    }
    old->childDetached(*this);  // no user code
}

void Widget::releaseIfUnavailable() {
    bool disabled = false;
    for (const Widget* x = parent_; x; x = x->parent_) {
        if (!x->visible_) {
            notifyUnavailable();  // as setVisible(false) would
            return;
        }
        disabled = disabled || !x->enabled_;
    }
    if (!disabled) return;
    if (window_) window_->unavailableByDisable_ = true;  // as setEnabled(false) would
    notifyUnavailable();
}

void Widget::runWindowChanged(Widget& top, Window* old) {
    // A snapshot, top-down: a call may move widgets. One moved to yet another window got its own
    // call from that move, so it is skipped here.
    std::vector<Widget*> order;
    auto collect = [&](auto& self, Widget& w) -> void {
        order.push_back(&w);
        for (auto& c : w.children_) self(self, *c);
    };
    collect(collect, top);
    Window* const now = top.window_;
    for (Widget* w : order)
        if (w->window_ == now && !w->dying_) w->windowChanged(old);
}

bool Widget::moveTo(Widget& newParent, std::size_t index) {
    if (moving_) throw std::logic_error("wb::Widget::moveTo: the widget is already being moved");
    bool refused = false;
    if (const char* why = moveRefusal(newParent, refused)) {
        if (refused) return false;
        throw std::logic_error(why);
    }
    // Removals requested by the handlers below wait for this scope.
    Context::DispatchGuard guard(*context());
    // A hide's ghost moved is done exiting (a removal's refuses the move above). The revert runs
    // setters, so the refusals are checked again.
    if (exiting()) {
        cancelExit();
        if (const char* why = moveRefusal(newParent, refused)) {
            if (refused) return false;
            throw std::logic_error(why);
        }
    }
    const bool wasShown = shownInWindow();
    struct Moving {
        bool& f;
        ~Moving() { f = false; }
    } moving{moving_};
    moving_ = true;
    Window* const oldWin = window_;
    Widget* const oldParent = parent_;
    // A same-window move keeps focus and hover inside the subtree: the old parent's chain below
    // the nearest common ancestor loses them and the new parent's chain gains them, innermost
    // first (focusWithinChanged and hoverWithinChanged run no user code).
    auto moveWithin = [this, index](Widget& to) {
        Window* const win = window_;
        const bool holdsFocus = win && !win->focusWithinGone_ && within(win->focused_, *this);
        const bool holdsHover = win && within(win->hover_, *this);
        const Widget* common = nullptr;
        if (holdsFocus || holdsHover) {
            auto depth = [](const Widget* x) {
                std::size_t d = 0;
                for (; x; x = x->parent_) ++d;
                return d;
            };
            const Widget* x = parent_;
            const Widget* y = &to;
            std::size_t dx = depth(x), dy = depth(y);
            for (; dx > dy; --dx) x = x->parent_;
            for (; dy > dx; --dy) y = y->parent_;
            while (x != y) {
                x = x->parent_;
                y = y->parent_;
            }
            common = x;
            for (Widget* z = parent_; z != common; z = z->parent_) {
                if (holdsFocus) z->focusWithinChanged(false);
                if (holdsHover) z->hoverWithinNotify(false);
            }
        }
        reparent(to, index);
        // A player's focus moved out of its scope (or a scope moved) is dropped. No user code.
        if (win) win->prunePlayerFocus();
        if (holdsFocus || holdsHover)
            for (Widget* z = &to; z != common; z = z->parent_) {
                if (holdsFocus) z->focusWithinChanged(true);
                if (holdsHover) z->hoverWithinNotify(true);
            }
        releaseIfUnavailable();
    };
    // It appears when it was not shown in this window before (from under a hidden parent).
    auto appearAfterMove = [&](bool before) {
        if (!before && shownInWindow()) queueAppear();
    };
    if (newParent.window_ == oldWin) {
        moveWithin(newParent);
        appearAfterMove(wasShown);
        return true;
    }

    // Another window: close the old window's popups in or anchored in the subtree (their closed
    // handlers run while the anchor is still here), then drop focus, hover and captures.
    auto involved = [this](const Popup* p) { return within(p, *this) || within(p->anchor(), *this); };
    std::vector<Popup*> toClose;
    for (Popup* p : oldWin->popups_)
        if (involved(p)) toClose.push_back(p);
    for (Popup* p : toClose) p->close();  // removals are deferred, so every p is alive
    // A modal in the subtree leaves the old window's modal stack. An open Dialog among them is
    // rejected here, while still in the old window, as hiding it would: after the unavailable
    // path, focus returns there and finished(Rejected) runs. Those handlers run outside the
    // moving flag, so one may re-open or move the dialog; the checks below then refuse this move.
    std::vector<Dialog*> lost;
    for (Widget* m : std::vector<Widget*>(oldWin->modals_))
        if (within(m, *this)) {
            if (auto* d = dynamic_cast<Dialog*>(m)) lost.push_back(d);
            oldWin->popModal(*m);
        }
    oldWin->onSubtreeUnavailable(*this);
    if (!lost.empty()) {
        moving_ = false;
        struct Again {
            bool& f;
            ~Again() { f = true; }
        } again{moving_};
        for (Dialog* d : lost) {  // removals are deferred, so every d is alive
            try {
                d->modalLost();
            } catch (...) {
                context()->deferError(std::current_exception());  // rethrown by the next update()
            }
        }
    }

    // The handlers were user code: the move must still apply, and must leave nothing of the old
    // window's per-widget state in the subtree.
    // When it does not (or it became a same-window move), a rejected Dialog that is still closed
    // was rejected as if hidden, so it is hidden (no second finished: it is closed); one a
    // handler re-opened stays. setVisible may run user code (blurred): outside the moving flag,
    // its errors deferred, as above. The cross-window path hides it in Dialog::windowChanged.
    auto hideLost = [&] {
        moving_ = false;
        for (Dialog* d : lost) {  // removals are deferred, so every d is alive
            if (d->isOpen() || !d->visible()) continue;
            try {
                d->setVisible(false, Transition::Immediate);
            } catch (...) {
                context()->deferError(std::current_exception());  // rethrown by the next update()
            }
        }
    };
    auto abort = [&] {
        hideLost();
        return false;
    };
    if (parent_ != oldParent || window_ != oldWin || moveRefusal(newParent, refused)) return abort();
    Window* const newWin = newParent.window_;
    if (newWin == oldWin) {  // a handler moved newParent into this window
        moveWithin(newParent);
        hideLost();
        appearAfterMove(wasShown);
        return true;
    }
    if (within(oldWin->focused_, *this) || within(oldWin->hover_, *this) ||
        within(oldWin->tooltipTarget_, *this) || within(oldWin->tooltipProgAnchor_, *this))
        return abort();
    for (const auto& c : oldWin->captures_)
        if (within(c.widget, *this)) return abort();
    for (const Popup* p : oldWin->popups_)
        if (p->isOpen() && involved(p)) return abort();
    for (const Widget* m : oldWin->modals_)
        if (within(m, *this)) return abort();

    reparent(newParent, index);
    // Defensive (Decision P10): the caches were taken in the old window, and since layout epochs
    // are unique per Context the moved subtree already misses them; this keeps it so if that
    // ever changes.
    invalidateLayoutTree();
    std::erase_if(oldWin->afterLayout_, [&](Widget* x) {
        if (!within(x, *this)) return false;
        auto& to = newWin->afterLayout_;
        if (std::find(to.begin(), to.end(), x) == to.end()) to.push_back(x);
        return true;
    });
    // Queued sizes follow too (each widget is queued at most once: resizeQueued_).
    std::erase_if(oldWin->resizedQueue_, [&](Widget* x) {
        if (!within(x, *this)) return false;
        newWin->resizedQueue_.push_back(x);
        return true;
    });
    // So do owed hover signals (a hover the subtree lost before the move), in their order.
    std::erase_if(oldWin->hoverQueue_, [&](const std::pair<Widget*, bool>& h) {
        if (!within(h.first, *this)) return false;
        newWin->hoverQueue_.push_back(h);
        return true;
    });
    // Owed Hover feedback is dropped: the pointer entered it in the old window.
    std::erase_if(oldWin->hoverFeedback_, [&](const Widget* x) { return within(x, *this); });
    runWindowChanged(*this, oldWin);
    appearAfterMove(false);  // another window: it was not shown there
    return true;
}

void Widget::setWindow(Window* w) {
    window_ = w;
    if (w && layoutDirection_ == LayoutDirection::RightToLeft) w->ctx_->layoutDirectionUsed_ = true;
    if (w && visual_ && visual_->tickFnPending) {  // onTick before the widget was in a window
        visual_->tickFnPending = false;
        startTicking();
    }
    if (w) joinedWindow();
    for (auto& c : children_) c->setWindow(w);
}

void Widget::remove(Transition mode) {
    if (!parent_ || dying_) return;  // window roots (and detached widgets) cannot be removed
    if (exiting() || (mode == Transition::Animated && visible_ && canExit())) {
        // Setters (the exit's revert or first values) are user code: removals wait for this
        // scope, which ends by removing this widget unless its exit now plays.
        Context& c = *context();
        Context::DispatchGuard guard(c);
        if (exiting()) {
            cancelExit();  // a removal during an exit removes at once
        } else {
            // Hidden at once, as setVisible(false) hides; focus, hover and captures leave before
            // any setter runs. Then removed when the exit ends.
            visible_ = false;
            invalidateLayout();
            try {
                notifyUnavailable();  // blurred / Dialog finished handlers are user code
            } catch (...) {
                if (!dying_ && parent_) c.deferRemove(*this);  // the removal still happens
                throw;
            }
            if (!visible_ && canExit() && startExit(true)) return;
        }
        if (!dying_ && parent_) c.deferRemove(*this);  // nothing to play: removed as usual
        return;
    }
    if (auto* c = context(); c && c->dispatching()) {
        c->deferRemove(*this);
        return;
    }
    removeNow();
}

void Widget::removeNow() {
    Widget* p = parent_;
    if (!p) return;
    auto it = std::find_if(p->children_.begin(), p->children_.end(),
                           [this](const auto& u) { return u.get() == this; });
    if (it == p->children_.end()) return;
    // The hover leaves while the subtree is still attached, so the ancestors that keep living get
    // hoverWithinChanged(false) (teardown clears it again only after detaching). No user code.
    if (window_ && within(window_->hover_, *this)) window_->setHover(nullptr, {});
    // Likewise focus-within: the whole chain is told now, innermost first, while it is still
    // one chain; the focus itself is cleared by the teardown (blurred runs there).
    if (window_ && !window_->focusWithinGone_ && within(window_->focused_, *this)) {
        window_->focusWithinMoved(window_->focused_, nullptr);
        window_->focusWithinGone_ = true;
    }
    // And what a press inside left in the ancestors (a list's row press): they hear no more of it.
    if (window_) window_->pressesLeave(*this, *p);
    auto self = std::move(*it);
    p->children_.erase(it);
    if (hasHitSlop()) slopChildLinked(*p, false);
    parent_ = nullptr;
    p->invalidateLayout();
    // A removal requested during the parent's own teardown is deferred past it, so the parent
    // is never dying here (its children's teardown does not come through removeNow).
    assert(!p->dying_ && "removeNow under a dying parent");
    p->childDetached(*this);  // before the teardown; no user code
    [[maybe_unused]] Window* const win = window_;
    teardown(std::move(self));
    // The teardown cleared the focus that was inside, consuming the flag set above.
    assert(!win || !win->focusWithinGone_);
}

void Widget::setVisible(bool v) { setVisible(v, Transition::Animated); }

void Widget::setVisible(bool v, Transition mode) {
    if (window_) window_->scopesDirty_ = true;  // a player scope may show or hide
    if (exiting()) {
        // The exit's revert runs setters (user code): removals wait for this scope.
        Context& c = *context();
        Context::DispatchGuard guard(c);
        if (!v) {
            if (mode == Transition::Immediate) cancelExit();  // the ghost goes now
            return;
        }
        const bool removes = visual_->exitRemoves;
        cancelExit();  // values restored
        if (removes) {  // shown during a removal's exit: removed at once
            if (!dying_ && parent_) c.deferRemove(*this);
            return;
        }
        if (visible_) return;  // a setter showed it
        visible_ = true;
        if (window_) window_->scopesMayGain(*this);
        invalidateLayout();
        if (mode == Transition::Animated && shownInWindow()) queueAppear();  // it appears again
        return;
    }
    if (visible_ == v) return;
    if (!v && mode == Transition::Animated && canExit()) {
        Context::DispatchGuard guard(*context());
        visible_ = false;
        invalidateLayout();
        // The subtree is released (blurred fires) before any of the exit's setters runs; with
        // nothing to play (or a throwing setter) it is a plain hide.
        notifyUnavailable();
        if (!visible_ && canExit()) startExit(false);
        return;
    }
    visible_ = v;
    invalidateLayout();
    if (v) {
        if (window_) window_->scopesMayGain(*this);
        // Immediate: a toolkit re-show (a recycled view row) that is not a new appearance.
        if (mode == Transition::Animated && shownInWindow()) queueAppear();
        return;
    }
    // Last: its handlers (blurred, a Dialog's finished) may remove this widget.
    notifyUnavailable();
}

void Widget::setEnabled(bool e) {
    if (enabled_ == e) return;
    enabled_ = e;
    noteStateChange();
    if (window_) {
        if (e) window_->scopesMayGain(*this);
        else window_->scopesDirty_ = true;
    }
    if (!e) {
        // Only disabled: a programmatic tooltip anchored inside stays (onSubtreeUnavailable).
        if (window_) window_->unavailableByDisable_ = true;
        notifyUnavailable();
    }
    if (window_) window_->hoverDirty_ = true;
    invalidatePaint();
}

void Widget::setHitTestVisible(bool v) {
    if (hitTestVisible_ == v) return;
    hitTestVisible_ = v;
    if (window_) window_->hoverDirty_ = true;
}

Widget& Widget::setHitSlop(Insets slop) {
    auto edge = [](float v) { return v > 0 ? v : 0.f; };  // negative and NaN count as 0
    const Insets clean{edge(slop.left), edge(slop.top), edge(slop.right), edge(slop.bottom)};
    if (clean == hitSlop()) return *this;
    const bool had = hasHitSlop();
    visual().hitSlop = clean;
    // The parent's count of children with a slop gates its hit test's slop pass.
    if (parent_ && had != hasHitSlop()) slopChildLinked(*parent_, !had);
    if (window_) window_->hoverDirty_ = true;
    return *this;
}

Insets Widget::hitSlop() const { return visual_ ? visual_->hitSlop : Insets{}; }

bool Widget::hasHitSlop() const { return visual_ && visual_->hitSlop != Insets{}; }

void Widget::slopChildLinked(Widget& parent, bool linked) {
    std::uint32_t& n = parent.visual().slopChildren;
    if (linked) ++n;
    else if (n > 0) --n;
}

Widget& Widget::setContextMenu(Menu* m) {
    if (m == contextMenu_) return *this;
    contextMenuGone_.disconnect();
    contextMenu_ = m;
    if (m)
        contextMenuGone_ = m->destroyed.connect([this] {
            contextMenu_ = nullptr;
            contextMenuGone_.disconnect();
        });
    return *this;
}

const std::string& Widget::tooltip() const {
    if (const RichText* r = richTooltip(); r && detail::textOutdated(tooltipExtras_->madeFrom, *this)) {
        tooltip_ = detail::plainText(*r, detail::stringsOf(*this));
        detail::noteTable(tooltipExtras_->madeFrom, *this);
    }
    return tooltip_;
}

void Widget::setLabel(std::string l) {
    detail::OwnText::appSet(*this, detail::OwnText::SpokenLabel);
    label_ = std::move(l);
    invalidatePaint();
}

Widget& Widget::setTooltip(std::string text) {
    detail::OwnText::appSet(*this, detail::OwnText::Tooltip);
    if (text == tooltip_ && !richTooltip()) return *this;
    tooltip_ = std::move(text);
    if (tooltipExtras_) tooltipExtras_->rich.reset();
    ownTooltipChanged();
    return *this;
}

Widget& Widget::setTooltip(RichText text) {
    if (text.items.empty()) return setTooltip(std::string{});
    detail::OwnText::appSet(*this, detail::OwnText::Tooltip);
    if (const RichText* r = richTooltip(); r && *r == text) return *this;
    if (!tooltipExtras_) tooltipExtras_ = std::make_unique<TooltipExtras>();
    tooltip_ = detail::plainText(text, detail::stringsOf(*this));
    detail::noteTable(tooltipExtras_->madeFrom, *this);
    tooltipExtras_->rich = std::move(text);
    ownTooltipChanged();
    return *this;
}

const RichText* Widget::richTooltip() const {
    return tooltipExtras_ && tooltipExtras_->rich ? &*tooltipExtras_->rich : nullptr;
}

Widget& Widget::setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
    if (!make && !hasTooltipContent()) return *this;
    if (!tooltipExtras_) tooltipExtras_ = std::make_unique<TooltipExtras>();
    tooltipExtras_->content = std::move(make);
    ownTooltipChanged();
    return *this;
}

bool Widget::hasTooltipContent() const { return tooltipExtras_ && tooltipExtras_->content; }

bool Widget::hasOwnTooltip() const { return !tooltip_.empty() || richTooltip() || hasTooltipContent(); }

void Widget::ownTooltipChanged() {
    if (!window_) return;
    Window& w = *window_;
    const bool has = hasOwnTooltip();
    // Whether this widget is `from` or one of its ancestors; and whether its tooltip is the one
    // `from` shows (the nearest with any kind of tooltip, as the hover chain finds it).
    const auto inChain = [this](const Widget* from) {
        for (const Widget* x = from; x; x = x->parent_)
            if (x == this) return true;
        return false;
    };
    const auto owns = [this](const Widget* from) {
        for (const Widget* x = from; x; x = x->parent_)
            if (!x->tooltip_.empty() || x->richTooltip() || x->hasTooltipContent()) return x == this;
        return false;
    };
    // A tooltip shown for this widget's own tooltip follows the change: rebuilt in place when it
    // still has one (Window::refreshTooltip: same cause, placement and timers), hidden when it
    // is now empty. One waiting to show keeps waiting, or is cancelled when there is none.
    if (w.tooltipProgAnchor_ == this && !w.tooltipProgText_) {
        if (has) {
            w.refreshTooltip();  // user code (a factory)
            return;
        }
        w.dropProgrammaticTooltip();
    }
    if (inChain(w.focusTipSource_)) {
        if (!has) {
            w.hideFocusTooltip();
        } else if (w.tooltipFocusAnchor_ && owns(w.tooltipFocusAnchor_)) {
            w.refreshTooltip();  // user code (a factory)
            return;
        }
    }
    // A tooltipAt spot's text is not this one: only a tooltip() chain's tooltip follows.
    if (w.tooltipSpot_) return;
    if (inChain(w.tooltipSource_)) {
        if (!has) {
            w.hideHoverTooltip();
        } else if (w.tooltipAnchor() == w.tooltipSource_ && !w.tooltipProgAnchor_ && !w.tooltipFocusAnchor_ &&
                   owns(w.tooltipSource_)) {
            w.refreshTooltip();  // user code (a factory)
        }
    }
}

void Widget::tooltipSpotsChanged() {
    if (!window_) return;
    for (const Widget* x = window_->tooltipSource_; x; x = x->parent_)
        if (x == this) {
            window_->dropTooltipSpot();
            return;
        }
}

Rect Widget::visibleBounds() const {
    if (detail::chainTransformed(*this)) return visibleBoundsTransformed();
    Rect r = bounds_;
    for (const Widget* w = this; w; w = w->parent_) {
        if (!w->visible_) return {r.x, r.y, 0, 0};
        if (w != this && w->clipsChildren()) r = r.intersect(w->childClipRect());
    }
    if (window_) {
        const Size s = window_->layoutSize();
        r = r.intersect({0, 0, s.w, s.h});
    }
    return r;
}

bool Widget::capturePointer(const PointerEvent& e) {
    // Only meaningful from handleEvent while the window routes a pointer event.
    assert((!window_ || window_->pointerRouting_ > 0) && "capturePointer is for handleEvent during pointer routing");
    if (!window_ || window_->pointerRouting_ == 0) return false;
    // e is in this widget's frame (handleEvent's); the window works in window units.
    PointerEvent windowEvent = e;
    windowEvent.pos = mapToWindow(e.pos);
    return window_->transferCapture(*this, windowEvent);
}

bool Widget::holdsCapture(const PointerEvent& e) const {
    return window_ && window_->capturedBy(*this, e);
}

void Widget::dropPointerCapture(const PointerEvent& e) {
    if (window_) window_->dropCapture(*this, {e.type, e.pointerId});
}

bool Widget::captureWithin(const PointerEvent& e) const {
    if (!window_) return false;
    const Window::PointerKey key{e.type, e.pointerId};
    for (const Window::PointerCapture& c : window_->captures_) {
        if (!(c.pointer == key)) continue;
        for (const Widget* x = c.widget; x; x = x->parent_)
            if (x == this) return true;
    }
    return false;
}

bool Widget::captureWithin() const {
    if (!window_) return false;
    for (const Window::PointerCapture& c : window_->captures_)
        for (const Widget* x = c.widget; x; x = x->parent_)
            if (x == this) return true;
    return false;
}

namespace {
void shiftTree(Widget& w, Vec2 d, void (*shift)(Widget&, Vec2)) {
    for (const auto& c : w.children()) {
        shift(*c, d);
        shiftTree(*c, d, shift);
    }
}
}  // namespace

bool Widget::translateChildren(Vec2 delta) {
    if (!window_) return false;
    for (const auto& c : window_->overlayPtr_->children_) {
        const auto* p = dynamic_cast<const Popup*>(c.get());
        if (!p || !p->visible_) continue;
        for (const Widget* x = p->anchor(); x; x = x->parent_)
            if (x == this) return false;
    }
    // The arranged rects move with the bounds, so the next layout pass finds the children where
    // their parent now places them and does not arrange them again.
    shiftTree(*this, delta, [](Widget& w, Vec2 d) {
        w.bounds_ = {w.bounds_.x + d.x, w.bounds_.y + d.y, w.bounds_.w, w.bounds_.h};
        w.arrangedRect_ = {w.arrangedRect_.x + d.x, w.arrangedRect_.y + d.y, w.arrangedRect_.w, w.arrangedRect_.h};
    });
    window_->hoverDirty_ = true;
    if (Context* c = context()) c->requestRedraw();
    return true;
}

namespace {
// Whether the scrollIntoView running now animates (UI thread only), and how many toolkit reveals
// (scrollIntoViewInstant) enclose it.
// Per thread: Contexts may run on different threads (as focus.cpp's gRoutedKey).
thread_local bool gRevealAnimates = false;
thread_local int gInstantReveals = 0;
}  // namespace

bool detail::revealAnimates() { return gRevealAnimates; }

void detail::scrollIntoViewInstant(Widget& w, RevealAlign align) {
    struct Scope {
        Scope() { ++gInstantReveals; }
        ~Scope() { --gInstantReveals; }
    } scope;
    w.scrollIntoView(align);
}

void Widget::scrollIntoView(RevealAlign align) {
    // The app's call animates in a ScrollArea with smooth scrolling (revealAt reads the flag);
    // restored on the way out, a nested call and an exception included.
    struct Mode {
        bool saved = gRevealAnimates;
        ~Mode() { gRevealAnimates = saved; }
    } mode;
    gRevealAnimates = gInstantReveals == 0;
    // The focus ring, when it shows, is revealed with the widget (it is drawn outside bounds()).
    const float ring = focusRingShows() ? std::max(0.f, style().focusRing.offset + style().focusRing.width) : 0.f;
    // Where it is drawn: its rect goes through its own render transform and those of the
    // widgets between it and each ancestor (not the ancestor's own, which moves the ancestor's
    // viewport with its content), clipped on the way, in that ancestor's frame.
    auto through = [](const Widget& w, Rect r) {
        if (!w.visual_ || w.renderTransform().isIdentity()) return r;
        return w.renderTransform().matrix(w.bounds_).mapBounds(r);
    };
    for (Widget* p = parent_; p; p = p->parent_) {
        Rect r = through(*this, {bounds_.x - ring, bounds_.y - ring, bounds_.w + 2 * ring, bounds_.h + 2 * ring});
        for (const Widget* q = parent_; q != p; q = q->parent_) {
            if (q->clipsChildren()) r = r.intersect(q->childClipRect());
            r = through(*q, r);
        }
        p->revealRect(r, align);
    }
}

bool Widget::showContextMenuAt(Vec2 windowPoint) {
    if (!window_ || dying_) return false;
    return window_->openContextMenu(*this, windowPoint, true);
}

void Widget::visitFindable(std::string_view tag, bool recursive, bool (*fn)(Widget&, void*), void* out) const {
    const Context* c = context();
    if (dying_ || (c && c->removalPending(*this))) return;
    // Below a widget that is not pending, a descendant is pending only through its own flag or
    // one of the ancestors visited on the way, whose subtrees are skipped: O(1) per widget.
    auto pending = [](const Widget& w) {
        return w.dying_ || w.pendingRemoval_ || (w.visual_ && w.visual_->exitRemoves);
    };
    auto visit = [&](auto& self, const Widget& parent) -> bool {
        for (const auto& child : parent.children_) {
            Widget& w = *child;
            if (pending(w)) continue;
            if ((tag.empty() || w.tag_ == tag) && fn(w, out)) return true;
            if (recursive && self(self, w)) return true;
        }
        return false;
    };
    visit(visit, *this);
}

bool Widget::isAncestorOf(const Widget& w) const {
    for (const Widget* x = w.parent_; x; x = x->parent_)
        if (x == this) return true;
    return false;
}

bool Widget::hasFocus() const { return window_ && window_->focused_ == this; }

bool Widget::hasInputFocus() const {
    if (!window_) return false;
    const int p = window_->routingPlayer_;
    return p < 0 ? window_->focused_ == this : window_->playerFocus(p) == this;
}

bool Widget::hasFocusWithin() const {
    const Widget* f = window_ ? window_->focused_ : nullptr;
    return f && (f == this || isAncestorOf(*f));
}

bool Widget::hasHoverWithin() const {
    const Widget* h = window_ ? window_->hover_ : nullptr;
    return h && (h == this || isAncestorOf(*h));
}

void Widget::hoverWithinNotify(bool inside) {
    hoverWithinChanged(inside);
    if (hoverChanged.size() == 0 || !window_ || dying_) return;
    try {
        window_->hoverQueue_.emplace_back(this, inside);
    } catch (...) {
        // Out of memory on a path that must not throw (teardown reaches it): the signal is lost.
    }
}

void Widget::requestAfterLayout() {
    if (!window_ || dying_) return;
    auto& list = window_->afterLayout_;
    if (std::find(list.begin(), list.end(), this) == list.end()) list.push_back(this);
}

bool Window::afterLayoutWaits(const Widget& w) const {
    const auto at = std::find(afterLayoutDue_.begin(), afterLayoutDue_.end(), &w);
    if (at != afterLayoutDue_.end() && at + 1 != afterLayoutDue_.end()) return true;
    return std::ranges::any_of(afterLayout_, [&](const Widget* x) { return x != &w; });
}

void Widget::sizeChanged() {
    if (resized.size() == 0) {
        resizedSize_ = {bounds_.w, bounds_.h};
        return;
    }
    // Outside a window the size stays unreported until an arrange in one.
    if (resizeQueued_ || !window_ || dying_) return;
    resizeQueued_ = true;
    window_->resizedQueue_.push_back(this);
}

void Widget::emitResized() {
    const Size now{bounds_.w, bounds_.h};
    if (now.w == resizedSize_.w && now.h == resizedSize_.h) return;  // changed back
    resizedSize_ = now;
    resized.emit(now);
}

bool Widget::treeOrderLess(const Widget* a, const Widget* b) {
    if (a == b) return false;
    auto depth = [](const Widget* w) {
        std::size_t d = 0;
        for (; w->parent_; w = w->parent_) ++d;
        return d;
    };
    std::size_t da = depth(a), db = depth(b);
    const Widget* x = a;
    const Widget* y = b;
    for (; da > db; --da) x = x->parent_;
    for (; db > da; --db) y = y->parent_;
    if (x == y) return x == a;  // one is the other's ancestor
    while (x->parent_ != y->parent_) {
        x = x->parent_;
        y = y->parent_;
    }
    if (!x->parent_) return x->window_ && x == x->window_->rootPtr_;  // two roots: the root first
    for (const auto& c : x->parent_->children_) {
        if (c.get() == x) return true;
        if (c.get() == y) return false;
    }
    return false;
}

void Widget::refreshTextInput() {
    if (!window_ || dying_ || window_->focused_ != this) return;
    window_->syncTextInput(false);
}

Widget& Widget::setCursor(std::optional<PlatformBackend::Cursor> c) {
    if (cursorOverride_ == c) return *this;
    cursorOverride_ = c;
    refreshCursor();  // only when this widget owns the cursor now
    return *this;
}

Widget& Widget::setFocusable(std::optional<bool> f) {
    if (focusableOverride_ == f) return *this;
    const bool was = isFocusable();
    focusableOverride_ = f;
    if (was == isFocusable()) return *this;
    notifyAccessibilityChanged();
    invalidateLayout();  // the preset's minTargetSize applies to focusable widgets only
    // As disabling does: the focused widget that can no longer take focus is blurred.
    if (window_ && !dying_ && hasFocus() && !isFocusable()) window_->clearFocus();
    // And so is a player's focus on it (Window::playerFocus).
    if (window_ && !isFocusable()) window_->dropPlayerFocusOf(*this);
    return *this;
}

Widget& Widget::setInteractive(bool on) {
    if (interactive_ == on) return *this;
    const bool was = isFocusable();
    interactive_ = on;
    if (was == isFocusable()) return *this;
    // As setFocusable: the tree, the preset's minTargetSize, and a focus it can no longer hold.
    notifyAccessibilityChanged();
    invalidateLayout();
    if (window_ && !dying_ && hasFocus() && !isFocusable()) window_->clearFocus();
    if (window_ && !isFocusable()) window_->dropPlayerFocusOf(*this);
    return *this;
}

void Widget::runActivate() {
    Context* const ctx = context();
    std::optional<Context::DispatchGuard> guard;  // a slot's removal waits: this stays alive
    if (ctx) guard.emplace(*ctx);
    const bool takes = takesActivation();
    activate();
    if (takes && !dying_ && !removalPendingFor(*this)) activated.emit();
}

void Widget::emitPointerActivation(Signal<Vec2>& sig, Vec2 windowPoint) {
    if (!takesActivation() || dying_ || removalPendingFor(*this)) return;
    const std::optional<Vec2> local = mapFromWindow(windowPoint);
    if (!local) return;
    Context* const ctx = context();
    std::optional<Context::DispatchGuard> guard;
    if (ctx) guard.emplace(*ctx);
    sig.emit(Vec2{local->x - bounds_.x, local->y - bounds_.y});
}

void Widget::refreshCursor() {
    if (!window_ || dying_) return;
    Window& w = *window_;
    // The cursor's owner: the live mouse or pen capturer, else the mouse or pen hover.
    if (const Widget* cap = w.cursorCapturer()) {
        if (cap != this) return;
    } else if (w.hover_ != this || !w.hoverOwner_ || w.hoverOwner_->type == PointerType::Touch) {
        return;
    }
    w.applyCursor();
}

void Widget::notifyUnavailable() {
    if (window_) window_->onSubtreeUnavailable(*this);
}

void Widget::setStateFlag(WidgetState flag, bool on) {
    const WidgetStates next = on ? state_ | flag : state_ & ~flag;
    if (next == state_) return;
    state_ = next;
    noteStateChange();
    invalidatePaint();
}

void Widget::noteStateChange() {
    if (const Context* c = context()) stateChangedIn_ = c->animator().core().round;
}

namespace {
// Every Style field a built-in measure() reads (Separator measures its borderWidth).
bool sameLayout(const Style& a, const Style& b) {
    return a.padding.left == b.padding.left && a.padding.top == b.padding.top &&
           a.padding.right == b.padding.right && a.padding.bottom == b.padding.bottom &&
           a.fontSize == b.fontSize && a.fontFamily == b.fontFamily && a.borderWidth == b.borderWidth &&
           a.fontWeight == b.fontWeight && a.fontItalic == b.fontItalic && a.lineHeight == b.lineHeight &&
           a.letterSpacing == b.letterSpacing;
}
}  // namespace

void Widget::setStateFlagUndrawn(WidgetState flag, bool on) {
    const WidgetStates next = on ? state_ | flag : state_ & ~flag;
    if (next == state_) return;
    state_ = next;
    noteStateChange();
    if (!style_.resolved) return;
    // As updateStyle will find it, against the styles it heads for.
    const Theme& th = theme();
    const WidgetStates now = styleState();
    const Style self = resolveSlot(th, now, 0);
    const AnimationTriggers &was = style_.self.to.triggers, &is = self.triggers;
    if (shownInWindow() && (was.enter != is.enter || was.leave != is.leave)) {
        invalidatePaint();  // scaled to nothing: the animation may grow it
        return;
    }
    bool relayout = !sameLayout(style_.self.to, self);
    for (std::size_t i = 0; i < style_.parts.size() && !relayout; ++i)
        relayout = !sameLayout(style_.parts[i].to, resolveSlot(th, now, i + 1));
    if (relayout) invalidateUndrawnLayout();
}

bool Widget::enabled() const {
    for (const Widget* w = this; w; w = w->parent_)
        if (!w->enabled_) return false;
    return true;
}

WidgetStates Widget::state() const {
    return enabled() ? state_ & ~WidgetState::Disabled : state_ | WidgetState::Disabled;
}

WidgetStates Widget::styleState() const {
    if (!inheritedStates_.any() || !parent_) return state();
    return state() | (parent_->state() & inheritedStates_);
}

Widget& Widget::setInheritedStates(WidgetStates bits) {
    if (bits == inheritedStates_) return *this;
    inheritedStates_ = bits;
    noteStateChange();
    invalidatePaint();  // the next update restyles it
    return *this;
}

void Widget::setTheme(std::shared_ptr<const Theme> t) {
    theme_ = std::move(t);
    snapStyleTree(*this);
    invalidateLayoutTree();
    markThemeChanged();
}

void Widget::markTree(bool Widget::* due) {
    this->*due = true;
    for (const std::unique_ptr<Widget>& c : children_) c->markTree(due);
}

void Widget::markThemeChanged(bool signal) {
    Context* c = context();
    if (!c || !window_) return;
    markTree(&Widget::themeChangeDue_);
    c->themeWidgetsPending_ = true;
    if (signal) c->themeSignalPending_ = true;
}

Widget& Widget::setFixedTextSize(bool on) {
    if (on == fixedTextSize_) return *this;
    const bool before = fixedTextSize();
    fixedTextSize_ = on;
    if (fixedTextSize() != before) fixedTextSizeChanged();
    return *this;
}

bool Widget::fixedTextSize() const {
    for (const Widget* w = this; w; w = w->parent_)
        if (w->fixedTextSize_) return true;
    return false;
}

float Widget::fontFactor() const {
    const Context* c = context();
    if (!c) return 1.0f;
    return fixedTextSize() ? c->fixedFontFactor() : c->fontFactor();
}

void Widget::fixedTextSizeChanged() {
    // As a text-scale change: styles re-resolve without animating and the subtree lays out again.
    if (Context* c = context()) c->discardPreparedFrame();
    snapStyleTree(*this);
    invalidateLayoutTree();
    markThemeChanged(false);
}

namespace detail {
namespace {
std::atomic<std::uint64_t> layoutDirectionStepCount{0};
}  // namespace
// How many widgets layoutDirection() has asked for a direction of their own (for tests).
std::uint64_t layoutDirectionSteps() { return layoutDirectionStepCount.load(std::memory_order_relaxed); }
}  // namespace detail

Widget& Widget::setLayoutDirection(std::optional<LayoutDirection> d) {
    if (d == layoutDirection_) return *this;
    const LayoutDirection before = layoutDirection();
    layoutDirection_ = d;
    if (Context* c = context(); c && d == LayoutDirection::RightToLeft) c->layoutDirectionUsed_ = true;
    if (exiting() || layoutDirection() != before) layoutDirectionChanged();
    return *this;
}

LayoutDirection Widget::layoutDirection() const {
    const Context* c = context();
    if (c && !c->layoutDirectionUsed_) return LayoutDirection::LeftToRight;
    std::uint64_t steps = 0;
    std::optional<LayoutDirection> found;
    // The way theme() goes, but for dock frames.
    for (detail::SourceWalk w(*this, detail::SourceWalk::By::Direction); w.at() && !found; w.next()) {
        ++steps;
        // One that leaves with an animation is not laid out again, nor what is in it.
        const Widget& at = *w.at();
        found = at.exiting() ? std::optional(at.visual_->exitDirection) : at.layoutDirection_;
    }
    detail::layoutDirectionStepCount.fetch_add(steps, std::memory_order_relaxed);
    if (found) return *found;
    return c ? c->layoutDirection() : LayoutDirection::LeftToRight;
}

Rect Widget::mirrored(Rect r) const { return detail::mirrorIf(detail::rtl(*this), bounds_, r); }

void Widget::layoutDirectionChanged() {
    if (Context* c = context()) {
        c->discardPreparedFrame();
        ++c->layoutTurns_;
    }
    invalidateLayoutTree();
    if (!window_) return;
    for (Window* w : window_->ctx_->windowPtrs_) w->invalidatePopupsOf(*this);  // a dock may float into others
}

void Widget::setTag(std::string t) {
    if (t == tag_) return;
    tag_ = std::move(t);
    snapStyle();
    invalidateLayout();
}

const Theme& Widget::theme() const {
    for (detail::SourceWalk w(*this, detail::SourceWalk::By::Theme); w.at(); w.next())
        if (w.at()->theme_) return *w.at()->theme_;
    if (auto* c = context()) return c->theme();
    static const std::shared_ptr<const Theme> fallback = themes::dark();
    return *fallback;
}

const Style& Widget::style() const {
    if (!style_.resolved) snapStyle();
    return style_.self.current;
}

Style Widget::resolveStyle(std::string_view type, std::string_view tag, WidgetStates states,
                           std::string_view part) const {
    Style s = theme().resolve(type, tag, states, part);
    s.fontSize *= fontFactor();
    return s;
}

const Style& Widget::partStyle(std::size_t i) const {
    // A style first resolved in a base constructor saw the base's (shorter) part list.
    if (!style_.resolved || style_.parts.size() != styleParts().size()) snapStyle();
    assert(i < style_.parts.size() && "partStyle index out of range");
    if (i >= style_.parts.size()) return style_.self.current;
    return style_.parts[i].current;
}

const Style& Widget::slotStyle(detail::PartSlot slot) const {
    return slot == 0 ? style() : partStyle(static_cast<std::size_t>(slot) - 1);
}

namespace {

// A code skin as the StylePatch it applies as: its effects replace the whole Style::effects.
StylePatch patchOf(const PartSkin& k) {
    StylePatch p;
    p.skin = k.skin;
    p.clearSkin = k.clearSkin;
    p.mark = k.mark;
    p.clearMark = k.clearMark;
    p.focusRingSkin = k.focusRingSkin;
    p.clearFocusRingSkin = k.clearFocusRingSkin;
    p.skinTint = k.skinTint;
    p.markTint = k.markTint;
    p.imageFilter = k.imageFilter;
    p.skinFit = k.skinFit;
    if (k.effects) {
        p.clearEffects = true;
        p.spread = k.effects->spread;
        p.colorEffect = k.effects->color;
        p.deform = k.effects->deform;
        p.backdrop = k.effects->backdrop;
        p.shader = k.effects->shader;
        p.isolate = k.effects->isolate;
    }
    return p;
}

void sanitizeImage(std::optional<NineSlice>& n) {
    if (n) detail::sanitize(*n);
}

}  // namespace

Style Widget::resolveSlot(const Theme& th, WidgetStates st, std::size_t slot) const {
    const auto names = styleParts();
    const std::string_view part = slot == 0 || slot > names.size() ? std::string_view{} : names[slot - 1];
    Style s = th.resolve(typeName(), tag_, st, part);
    // The font factor (preset fontScale x system text scale, or fontScale alone in a fixed text
    // size subtree), once per resolved style (after the code skins, which may set a size).
    const float fontScale = fontFactor();
    if (!visual_ || (visual_->skins.empty() && visual_->patches.empty())) {
        if (fontScale != 1.0f) s.fontSize *= fontScale;
        return s;
    }
    // The code skins, then the style patches over them; each by state count, ties in first-set
    // order.
    bool applied = false;
    for (int count = 0; count <= 8; ++count)
        for (const detail::CodeSkin& e : visual_->skins) {
            if (std::size_t{e.slot} != slot || std::popcount(e.states.bits()) != count || !st.hasAll(e.states))
                continue;
            patchOf(e.skin).applyTo(s);
            applied = true;
        }
    for (int count = 0; count <= 8; ++count)
        for (const detail::CodeStylePatch& e : visual_->patches) {
            if (std::size_t{e.slot} != slot || std::popcount(e.states.bits()) != count || !st.hasAll(e.states))
                continue;
            e.patch.applyTo(s);
            applied = true;
        }
    if (applied) {
        sanitizeImage(s.skin);
        sanitizeImage(s.mark);
        sanitizeImage(s.focusRingSkin);
        detail::sanitize(s.effects);
    }
    if (fontScale != 1.0f) s.fontSize *= fontScale;
    return s;
}

void Widget::restartSkinClocks(StyleTrack& t, const Style& next, bool first) const {
    const double now = beginTime();
    if (first || t.to.skin != next.skin) {
        t.skinFromAt = now - t.skinSince;
        t.skinSince = now;
    }
    if (first || t.to.mark != next.mark) {
        t.markFromAt = now - t.markSince;
        t.markSince = now;
    }
    if (first || t.to.focusRingSkin != next.focusRingSkin) t.ringSince = now;
}

void Widget::snapStyle() const { snapStyle(theme()); }

void Widget::snapStyle(const Theme& th) const {
    StyleState& s = style_;
    const bool first = !s.resolved;
    s.resolvedInWindow = window_ != nullptr;
    s.resolvedState = s.fromState = styleState();
    Style next = resolveSlot(th, s.resolvedState, 0);
    restartSkinClocks(s.self, next, first);
    s.self.current = s.self.from = s.self.to = std::move(next);
    s.self.animating = false;
    const auto names = styleParts();
    const std::size_t had = first ? 0 : s.parts.size();
    s.parts.resize(names.size());
    for (std::size_t i = 0; i < names.size(); ++i) {
        StyleTrack& p = s.parts[i];
        Style part = resolveSlot(th, s.resolvedState, i + 1);
        restartSkinClocks(p, part, i >= had);
        p.current = p.from = p.to = std::move(part);
        p.animating = false;
    }
    s.theme = &th;
    s.generation = th.generation();
    s.elapsed = 0;
    s.animating = false;
    s.themeSeconds = 0;
    s.resolved = true;
    // The theme (or the tag) may have changed: the instances this widget's triggers started are
    // restarted by name in the next style phase (never here: style() snaps lazily during
    // measure and paint, where no user code may run).
    if (visual_ && visual_->triggerInstances > 0) visual_->restartPending = true;
    // Animated style values go on top of the fresh theme values.
    if (visual_) visual_->styleApplied = false;
    applyStyleOverrides();
}

void Widget::reresolveSkins() const {
    StyleState& s = style_;
    if (!s.resolved || s.parts.size() != styleParts().size()) return;
    const Theme& th = theme();
    if (&th != s.theme || th.generation() != s.generation) return;  // the next update snaps
    // Animated style values sit in self.current: out while it is rewritten, then back on top.
    unapplyStyleOverrides();
    auto retarget = [&](StyleTrack& t, std::size_t slot) {
        Style next = resolveSlot(th, s.resolvedState, slot);
        restartSkinClocks(t, next, false);
        if (t.animating) {
            t.to = std::move(next);  // the next advance lerps from `from` toward it
        } else {
            t.current = t.from = t.to = std::move(next);
        }
    };
    retarget(s.self, 0);
    for (std::size_t i = 0; i < s.parts.size(); ++i) retarget(s.parts[i], i + 1);
    applyStyleOverrides();
}

void Widget::snapStyleTree(const Widget& w) {
    w.snapStyle();
    for (auto& c : w.children_) snapStyleTree(*c);
}

namespace {
// Gives `to` sameLayout's fields of `from`.
void copyLayout(Style& to, const Style& from) {
    to.padding = from.padding;
    to.fontSize = from.fontSize;
    to.fontFamily = from.fontFamily;
    to.borderWidth = from.borderWidth;
    to.fontWeight = from.fontWeight;
    to.fontItalic = from.fontItalic;
    to.lineHeight = from.lineHeight;
    to.letterSpacing = from.letterSpacing;
}
}  // namespace

void Widget::transitionStyle(const Theme& th, float seconds) {
    StyleState& s = style_;
    if (!s.resolved || s.parts.size() != styleParts().size()) {
        snapStyle(th);
        return;
    }
    // The blend starts from the theme's values underneath the animated style values, and from where
    // a running transition is by now.
    unapplyStyleOverrides();
    takeStyleRest();
    // Resolved in the state last resolved: a state change still pending starts its own
    // transition (and triggers) in the next update.
    auto retarget = [&](StyleTrack& t, std::size_t slot) {
        Style next = resolveSlot(th, s.resolvedState, slot);
        restartSkinClocks(t, next, false);
        copyLayout(t.current, next);  // layout values snap; only paint values blend
        t.from = t.current;
        t.to = std::move(next);
        t.animating = true;
    };
    retarget(s.self, 0);
    for (std::size_t i = 0; i < s.parts.size(); ++i) retarget(s.parts[i], i + 1);
    s.theme = &th;
    s.generation = th.generation();
    s.elapsed = 0;
    s.animating = true;
    s.themeSeconds = seconds;
    // As snapStyle: the triggers' instances restart by name in the next style phase.
    if (visual_ && visual_->triggerInstances > 0) visual_->restartPending = true;
    applyStyleOverrides();
}

bool Widget::takeStyleRest() {
    StyleState& s = style_;
    const Context* c = context();
    if (!c) return false;
    const detail::AnimatorCore& core = c->animator().core();
    const bool due = s.animating && s.begunIn != core.round && core.rest() > 0;
    s.begunIn = core.round;
    return due && advanceStyle(static_cast<float>(core.rest()) * subtreeTimeScale(), false);
}

void Widget::holdStyles(bool on) {
    if (style_.animating) {
        if (on) {
            unapplyStyleOverrides();
            const bool relayout = takeStyleRest();
            applyStyleOverrides();
            if (relayout && drawn()) invalidateLayout();
            else if (relayout) invalidateUndrawnLayout();
        } else {
            style_.begunIn = context()->animator().core().round;
        }
    }
    for (auto& c : children_) c->holdStyles(on);
}

void Widget::transitionStyleTree(Widget& w, float seconds, const Theme* inherited) {
    // The theme theme() would find, as updateStyleTree passes it down.
    const Theme& th = w.theme_ ? *w.theme_ : inherited && !w.themeSource() ? *inherited : w.theme();
    w.transitionStyle(th, seconds);
    for (auto& c : w.children_) transitionStyleTree(*c, seconds, &th);
}

bool Widget::updateStyle(float dt, const Theme& th, bool frozen) {
    StyleState& s = style_;
    // Animated style values: the transition runs on the theme's values underneath, and the
    // overrides are written back on top whichever way this returns.
    unapplyStyleOverrides();
    struct Reapply {
        const Widget& w;
        ~Reapply() { w.applyStyleOverrides(); }
    } reapply{*this};
    if (!s.resolved || s.parts.size() != styleParts().size()) {
        snapStyle(th);
        return false;
    }
    // A different theme object, or this one mutated in place: snap, as setTheme does.
    if (&th != s.theme || th.generation() != s.generation) {
        // Its theme changed under it (an in-place edit, a theme source's change): owed a
        // themeChanged() call, unless it was last resolved outside a window (it is joining one).
        if (Context* c = context(); c && s.resolvedInWindow && window_) {
            themeChangeDue_ = true;
            c->themeWidgetsPending_ = c->themeSignalPending_ = true;
        }
        snapStyle(th);
        invalidateLayout();  // also requests a redraw
        return false;
    }
    const WidgetStates now = styleState();
    if (now == s.resolvedState && !s.animating) return false;
    // What began in this update gets one frame of its time, at most.
    const Context* const ctx = context();
    const std::uint64_t round = ctx ? ctx->animator().core().round : 0;
    const bool snap = ctx && ctx->reducedMotion();
    const float frame = std::min(dt, static_cast<float>(detail::AnimatorCore::kFrameSeconds) * subtreeTimeScale());
    if (ctx && s.begunIn == round) dt = frame;
    bool relayout = false;
    if (now != s.resolvedState) {
        // The state may be an ancestor's (disabled, inheritedStates).
        bool inUpdate = false;
        for (const Widget* w = this; ctx && w && !inUpdate; w = w->parent_) inUpdate = w->stateChangedIn_ == round;
        if (inUpdate) s.begunIn = round;  // for a further update of the round
        if (inUpdate && frame < dt) {
            // The new one starts from where a running one is by now.
            if (s.animating && !snap) relayout = advanceStyle(dt - frame, false);
            dt = frame;
        }
        s.fromState = s.resolvedState;
        s.resolvedState = now;
        s.self.from = s.self.current;
        Style next = resolveSlot(th, now, 0);
        // Enter and leave follow the cascade (the target styles, never interpolated ones): the
        // new style's enter when it differs from the old one's, the old style's leave when it
        // differs from the new one's. Started in the style phase, after the walk.
        // A repeating enter whose state is left stops with revert, after the leave (which may
        // take what it animates, starting from where the loop was).
        const AnimationTriggers& was = s.self.to.triggers;
        const AnimationTriggers& is = next.triggers;
        const bool leave = was.leave && was.leave != is.leave;
        const bool left = was.enter && was.enter != is.enter && visual_ && visual_->triggerInstances > 0;
        const bool enter = is.enter && is.enter != was.enter;
        if (Context* c = context(); c && (leave || left || enter)) {
            auto& queue = c->animator().core().triggerStarts;
            if (leave) queue.push_back({this, was.leave});
            if (left) queue.push_back({this, was.enter, true});
            if (enter) queue.push_back({this, is.enter});
        }
        restartSkinClocks(s.self, next, false);
        s.self.to = std::move(next);
        s.self.animating = true;
        for (std::size_t i = 0; i < s.parts.size(); ++i) {
            StyleTrack& p = s.parts[i];
            p.from = p.current;
            Style part = resolveSlot(th, now, i + 1);
            restartSkinClocks(p, part, false);
            p.to = std::move(part);
            p.animating = true;
        }
        s.elapsed = 0;
        s.animating = true;
        s.themeSeconds = 0;  // a theme transition hands over to the state's own
        if (Context* c = context(); c && drawn()) c->requestRedraw();
    }
    // A frozen subtree (Widget::setTimeScale(0)) holds its transitions where they are, asking
    // for no redraw; reduced motion still snaps them.
    if (frozen && !snap) return false;
    if (advanceStyle(dt, snap)) relayout = true;
    if (!drawn()) {  // it goes on with time, unseen
        if (relayout) invalidateUndrawnLayout();
        return false;
    }
    if (relayout) invalidateLayout();
    if (Context* c = context()) c->requestRedraw();  // current changed, including the final frame
    return s.animating;
}

bool Widget::advanceStyle(float dt, bool snap) {
    StyleState& s = style_;
    s.elapsed += dt;
    bool relayout = false;
    // Advances one track on its own duration, or a theme transition's (with OutCubic). A
    // non-positive or NaN duration snaps, and so does every track under reduced motion. The
    // layout fields are compared before the new value replaces the old (no copy of the old style).
    const bool themed = s.themeSeconds > 0.f;
    auto advance = [&](StyleTrack& t) {
        if (!t.animating) return;
        const float duration = snap ? 0.f : themed ? s.themeSeconds : t.to.transitionSeconds;
        const bool done = !(duration > 0.f) || s.elapsed >= duration;
        if (done) {
            if (!sameLayout(t.current, t.to)) relayout = true;
            t.current = t.to;
        } else {
            const Easing ease = themed ? Easing{Ease::OutCubic} : t.to.transitionEase;
            Style next = lerp(t.from, t.to, ease(s.elapsed / duration));
            if (!sameLayout(t.current, next)) relayout = true;
            t.current = std::move(next);
        }
        t.animating = !done;
    };
    advance(s.self);
    bool any = s.self.animating;
    for (StyleTrack& p : s.parts) {
        advance(p);
        any |= p.animating;
    }
    s.animating = any;
    if (!any) s.themeSeconds = 0;
    return relayout;
}

bool Widget::updateStyleTree(Widget& w, float dt, const Theme* inherited, float scale) {
    // The theme passed down is what theme() would find, without walking the ancestors again.
    const Theme& th = w.theme_ ? *w.theme_ : inherited && !w.themeSource() ? *inherited : w.theme();
    // The subtree time scale (Widget::setTimeScale), without the Animator's: style and theme
    // transitions have never followed Animator::timeScale().
    float sub = scale * w.timeScale_;
    if (!std::isfinite(sub)) sub = std::numeric_limits<float>::max();
    bool animating = w.updateStyle(dt * sub, th, !(sub > 0));
    // A snap (this one or a lazy one since the last update) asked to restart the instances its
    // triggers started: queued for the style phase that follows the walk.
    if (w.visual_ && w.visual_->restartPending) {
        w.visual_->restartPending = false;
        if (Context* c = w.context(); c && w.visual_->triggerInstances > 0)
            c->animator().core().restarts.push_back(&w);
    }
    for (auto& c : w.children_) animating |= updateStyleTree(*c, dt, &th, sub);
    return animating;
}

// Every ancestor, with no early stop: a hidden child may be stale under a fresh parent.
void Widget::invalidateLayout() {
    for (Widget* w = this; w; w = w->parent_) w->measureStale_ = w->arrangeStale_ = true;
    if (window_) {
        window_->layoutDirty_ = true;
        window_->hoverDirty_ = true;
    }
    if (auto* c = context()) c->requestRedraw();
    else tellLabeled();
}

// setVisible(false) marked the hidden widget, and only a measure takes the mark away: while it is
// there, no layout has asked for its size since. The mark on the way up is enough for when it is
// shown, which invalidates from the shown widget on.
void Widget::invalidateUndrawnLayout() {
    for (Widget* w = this; w; w = w->parent_) {
        if (!w->visible_ && w->measureStale_) return;
        w->measureStale_ = w->arrangeStale_ = true;
    }
    invalidateLayout();
}

void Widget::invalidateLayoutTree() {
    auto mark = [](auto& self, Widget& w) -> void {
        w.measureStale_ = w.arrangeStale_ = true;
        for (auto& c : w.children_) self(self, *c);
    };
    mark(mark, *this);
    invalidateLayout();
}

void Widget::syncLayoutEpoch() {
    const std::uint64_t epoch = window_ ? window_->layoutEpoch() : 0;
    if (epoch == layoutEpoch_) return;
    layoutEpoch_ = epoch;
    measureStale_ = arrangeStale_ = true;
}

namespace {
// NaN is +inf, so equal keys compare equal.
float keyOf(float v) { return std::isnan(v) ? std::numeric_limits<float>::infinity() : v; }
}  // namespace

namespace detail {
namespace {
std::atomic<std::uint64_t> measureCallCount{0};
}  // namespace
std::uint64_t measureCalls() { return measureCallCount.load(std::memory_order_relaxed); }
}  // namespace detail

Size Widget::measureCached(Size available) {
    const Size key{keyOf(available.w), keyOf(available.h)};
    syncLayoutEpoch();
    if (measureStale_) {
        measureEntries_ = 0;
        measureStale_ = false;  // before measure(): an invalidation from inside it sticks
    }
    for (std::uint8_t i = 0; i < measureEntries_; ++i) {
        const MeasureEntry e = measureCache_[i];
        if (e.available.w != key.w || e.available.h != key.h) continue;
        if (i != 0) {
            measureCache_[i] = measureCache_[0];
            measureCache_[0] = e;
        }
        return e.result;
    }
    detail::measureCallCount.fetch_add(1, std::memory_order_relaxed);
    Size result = measure(key);
    // The preset's minimum target: every focusable widget, on both axes.
    if (const Context* ctx = context(); ctx && ctx->scalePreset().minTargetSize > 0 && isFocusable()) {
        const float m = ctx->scalePreset().minTargetSize;
        if (!(result.w >= m)) result.w = m;
        if (!(result.h >= m)) result.h = m;
    }
    if (measureStale_) return result;  // invalidated while measuring: do not keep it
    measureCache_[1] = measureCache_[0];
    measureCache_[0] = {key, result};
    measureEntries_ = static_cast<std::uint8_t>(std::min<int>(measureEntries_ + 1, 2));
    return result;
}

void Widget::arrangeCached(Rect r) {
    syncLayoutEpoch();
    if (!arrangeStale_ && r.x == arrangedRect_.x && r.y == arrangedRect_.y && r.w == arrangedRect_.w &&
        r.h == arrangedRect_.h)
        return;
    arrangeStale_ = false;  // before arrange(): an invalidation from inside it sticks
    arrangedRect_ = r;
    arrange(r);
}

void Widget::invalidatePaint() {
    if (auto* c = context()) c->requestRedraw();
    else tellLabeled();
}

void Widget::invalidateDrawnPaint() {
    if (!window_ || drawn()) invalidatePaint();
}

}  // namespace wb
