// ScreenStack: full-size screens with back, focus memory and transitions (Layer 3e).
#include "widgetbox/accessibility.hpp"
#include "widgetbox/screen_stack.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include "access_tree_builder.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/popup.hpp"

namespace wb {

namespace {

// Whether a visible, enabled descendant of w can take focus.
bool hasFocusableIn(const Widget& w) {
    for (const auto& c : w.children()) {
        if (!c->visible() || !c->enabled()) continue;
        if (c->isFocusable() || hasFocusableIn(*c)) return true;
    }
    return false;
}

// Gamepad B down, Escape with no modifiers, Key::Back; never a repeat.
bool isBackInput(const Event& e) {
    if (auto* g = std::get_if<GamepadEvent>(&e)) return g->down && !g->repeat && g->button == GamepadButton::B;
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (!k->down || k->repeat) return false;
        if (k->key == Key::Back) return true;
        const Modifiers& m = k->mods;
        return k->key == Key::Escape && !m.shift && !m.ctrl && !m.alt && !m.super;
    }
    return false;
}

}  // namespace

ScreenStack::ScreenStack() : self_(std::make_shared<ScreenStack*>(this)) { setHitTestVisible(false); }

ScreenStack::~ScreenStack() = default;

bool ScreenStack::isChild(const Widget* w) const {
    const auto kids = children();
    return std::any_of(kids.begin(), kids.end(), [w](const std::unique_ptr<Widget>& c) { return c.get() == w; });
}

std::size_t ScreenStack::indexOnStack(const Widget* w) const {
    const auto it = std::find_if(screens_.begin(), screens_.end(), [w](const Entry& e) { return e.widget == w; });
    return it == screens_.end() ? npos : static_cast<std::size_t>(it - screens_.begin());
}

bool ScreenStack::adopt(Widget& screen) {
    if (screen.parent() != this) {
        // Another window's widget (or any widget while the stack is in no window) is not taken.
        if (!window() || screen.window() != window()) return false;
        if (!screen.moveTo(*this)) return false;
    } else if (window() && indexOf(screen) + 1 != children().size()) {
        if (!screen.moveTo(*this)) return false;  // last child: painted and hit above the others
    }
    // A handler run by the move may have pushed it meanwhile.
    return screen.parent() == this && indexOnStack(&screen) == npos;
}

ScreenStack& ScreenStack::push(Widget& screen, ScreenOptions options) {
    if (&screen == this || indexOnStack(&screen) != npos) return *this;
    finishTransition();  // a popped screen still exiting is hidden first, then shows again below
    if (adopt(screen)) pushScreen(screen, false, std::move(options));
    return *this;
}

ScreenStack& ScreenStack::replace(Widget& screen, ScreenOptions options) {
    if (&screen == this || indexOnStack(&screen) != npos) return *this;
    finishTransition();
    if (adopt(screen)) replaceScreen(screen, false, std::move(options));
    return *this;
}

namespace {

Transition showMode(const ScreenTransition& t) {
    return t.kind == ScreenTransition::Kind::Theme ? Transition::Animated : Transition::Immediate;
}

// The side of the screen that `from` names in a layout from the right, or from the left.
Edge edgeOf(SlideFrom from, bool rtl) {
    switch (from) {
        case SlideFrom::Start: return rtl ? Edge::Right : Edge::Left;
        case SlideFrom::End: return rtl ? Edge::Left : Edge::Right;
        case SlideFrom::Left: return Edge::Left;
        case SlideFrom::Top: return Edge::Top;
        case SlideFrom::Bottom: return Edge::Bottom;
        case SlideFrom::Right: break;
    }
    return Edge::Right;
}

}  // namespace

void ScreenStack::pushScreen(Widget& screen, bool owned, ScreenOptions options) {
    // Focus, blurred and appear handlers run below: removals wait for this scope.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    finishTransition();
    Widget* const old = top();
    const bool oldCovers = screens_.empty() || screens_.back().options.coversBelow;
    const ScreenTransition t = options.enter.value_or(transition_);
    const bool covers = options.coversBelow;
    if (!screen.focusGroup()) screen.setFocusGroup(FocusGroup{});
    screens_.push_back({&screen, owned, std::move(options)});
    screen.setVisible(true, showMode(t));
    focusTop();  // before the old top hides (or loses input), so focus never drops out of the stack
    // A created screen is usually filled after the push: focus it once it has content.
    refocusPending_ = true;
    requestAfterLayout();
    if (old && old != &screen)
        playTransition({old, false, !covers, oldCovers, screens_.size() - 2, &screen, false, true}, t);
    syncShown();
    invalidateLayout();
    emitPushed(screen);
}

void ScreenStack::emitPushed(Widget& screen, bool replacing) {
    // Last: user code. The caller's scope keeps the screen alive; each signal checks again. A
    // replacing screen that a popped handler pushed another over is still announced.
    auto announced = [&] {
        return screen.parent() == this && (replacing ? indexOnStack(&screen) != npos : top() == &screen);
    };
    if (!announced()) return;
    if (Context* c = context()) c->emitFeedback(UiFeedback::Open, &screen);
    if (announced()) pushed.emit(screen);
}

void ScreenStack::replaceScreen(Widget& screen, bool owned, ScreenOptions options) {
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    finishTransition();
    if (screens_.empty()) {
        pushScreen(screen, owned, std::move(options));
        return;
    }
    Entry old = screens_.back();
    screens_.pop_back();
    release(old);
    const std::size_t index = screens_.size();
    const ScreenTransition t = options.enter.value_or(transition_);
    if (!screen.focusGroup()) screen.setFocusGroup(FocusGroup{});
    screens_.push_back({&screen, owned, std::move(options)});
    screen.setVisible(true, showMode(t));
    focusTop();
    refocusPending_ = true;
    requestAfterLayout();
    if (isChild(old.widget)) {
        if (Context* c = context()) c->emitFeedback(UiFeedback::Close, old.widget);  // user code
        if (isChild(old.widget)) popped.emit(*old.widget);
    }
    if (isChild(old.widget) && indexOnStack(old.widget) == npos) {
        Widget* const to = top();
        if (to && to != old.widget)
            playTransition({old.widget, old.owned, false, old.options.coversBelow, index, to, false, true}, t);
        else dismiss(*old.widget, old.owned, Transition::Immediate);
    }
    syncShown();
    invalidateLayout();
    emitPushed(screen, true);
}

bool ScreenStack::pop() {
    if (screens_.size() <= 1) return false;
    popAbove(screens_.size() - 1);
    return true;
}

void ScreenStack::popTo(Widget& screen) {
    const std::size_t i = indexOnStack(&screen);
    if (i == npos || i + 1 >= screens_.size()) return;
    popAbove(i + 1);
}

void ScreenStack::popAbove(std::size_t keep) {
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    finishTransition();
    if (keep == 0 || keep >= screens_.size()) return;
    const std::size_t oldIndex = screens_.size() - 1;
    // Top first.
    std::vector<Entry> gone(screens_.rbegin(), screens_.rend() - static_cast<std::ptrdiff_t>(keep));
    screens_.resize(keep);
    // Frozen ones thaw before they exit: an exit on a frozen subtree would never end.
    for (Entry& e : gone) release(e);
    const ScreenTransition t = gone.front().options.exit.value_or(transition_);
    Widget* const to = top();
    // Shown already below a translucent top: it neither fades in nor appears again.
    const bool toShown = to && to->visible() && !to->exiting();
    if (to) {
        to->setInputExcluded(false);  // focus may enter it now
        to->setVisible(true, showMode(t));
    }
    focusTop();
    // One Close, for the screen that was on top (a popTo is one moment), then the signals.
    if (isChild(gone.front().widget))
        if (Context* c = context()) c->emitFeedback(UiFeedback::Close, gone.front().widget);  // user code
    for (const Entry& e : gone)
        if (isChild(e.widget)) popped.emit(*e.widget);  // user code
    // The screens between the old top and the target are hidden (or shown below a translucent
    // top); they go now, created ones removed.
    for (std::size_t i = 1; i < gone.size(); ++i)
        if (isChild(gone[i].widget) && indexOnStack(gone[i].widget) == npos)
            dismiss(*gone[i].widget, gone[i].owned, Transition::Immediate);
    const Entry& old = gone.front();
    if (isChild(old.widget) && indexOnStack(old.widget) == npos) {
        Widget* const now = top();
        if (now && now != old.widget)
            playTransition({old.widget, old.owned, false, old.options.coversBelow, oldIndex, now,
                            now == to && toShown, false},
                           t);
        else dismiss(*old.widget, old.owned, Transition::Immediate);
    }
    syncShown();
    invalidateLayout();
}

void ScreenStack::focusTop() {
    Widget* const t = top();
    if (!t || !window()) return;
    if (t->enterFocus()) return;
    focus();  // focusable while the top has nothing to focus
}

void ScreenStack::dismiss(Widget& w, bool owned, Transition mode) {
    if (owned) w.remove(mode);
    else w.setVisible(false, mode);
}

void ScreenStack::resetVisual(Widget& w) {
    w.setRenderTransform(RenderTransform{});
    w.setOpacity(1.f);
}

std::size_t ScreenStack::chainStart(std::size_t k) const {
    while (k > 0 && !screens_[k].options.coversBelow) --k;
    return k;
}

void ScreenStack::release(Entry& e) {
    if (e.paused) {
        e.paused = false;
        // A non-zero scale its owner set while it was frozen is kept.
        if (e.widget->timeScale() == 0.f) e.widget->setTimeScale(e.savedScale);
    }
    e.widget->setInputExcluded(false);
}

void ScreenStack::closePopupsIn(Widget& screen) {
    // Shown under a translucent top, as a hidden screen would: its popups close after the
    // update's last layout round (an auto-close, so no user code runs here).
    Window* const win = window();
    if (!win) return;
    bool any = false;
    for (Popup* p : win->popups_) {
        const Widget* a = p->isOpen() ? p->anchor() : nullptr;
        if (a && (a == &screen || screen.isAncestorOf(*a))) {
            win->markAutoClose(*p, true);
            any = true;
        }
    }
    if (any) invalidateLayout();
}

void ScreenStack::syncShown() {
    const std::size_t n = screens_.size();
    if (n == 0) return;
    std::size_t lowest = chainStart(n - 1);
    Widget* const ex = transitionActive_ ? running_.exiting : nullptr;
    // A translucent screen leaving keeps what it showed below it until its transition ends: a
    // Fade or Slide until its animation's end, a Theme ghost while it still plays (tick() ends
    // the transition when it has played).
    if (ex && !running_.exitingCovers && running_.exitingIndex > 0 && (running_.animated || ex->exiting()))
        lowest = std::min(lowest, chainStart(std::min(running_.exitingIndex, n) - 1));
    for (std::size_t i = 0; i + 1 < n; ++i) {
        Widget& w = *screens_[i].widget;
        if (&w == ex) continue;
        if (i >= lowest) {
            if (!w.inputExcluded_) closePopupsIn(w);
            w.setInputExcluded(true);  // drawn under the top, never hit or focused
            if (!w.visible()) w.setVisible(true, Transition::Immediate);
        } else {
            w.setInputExcluded(false);
            if (w.visible()) w.setVisible(false, Transition::Immediate);
        }
    }
    if (Widget* const t = screens_.back().widget; t != ex) t->setInputExcluded(false);
    syncPause();
}

void ScreenStack::syncPause() {
    // Screen i is frozen when any pauseBelow screen j > i is on the stack above it (shown or
    // hidden): every screen below the highest pausing screen.
    std::size_t floor = npos;
    for (std::size_t i = screens_.size(); i-- > 0;) {
        if (i + 1 < screens_.size() && screens_[i + 1].options.pauseBelow) floor = 0;
        Entry& e = screens_[i];
        // One exiting (hidden or removed by other code) thaws, so its exit ends.
        const bool want = floor != npos && i >= floor && !e.widget->exiting();
        if (want == e.paused) continue;
        if (want) {
            e.savedScale = e.widget->timeScale();
            e.paused = true;
            e.widget->setTimeScale(0.f);
        } else {
            e.paused = false;
            if (e.widget->timeScale() == 0.f) e.widget->setTimeScale(e.savedScale);
        }
    }
}

void ScreenStack::playTransition(const Move& m, const ScreenTransition& t) {
    finishTransition();  // a popped handler may have started one
    Widget* const from = m.from;
    Widget& to = *m.to;
    const bool timed = std::isfinite(t.seconds) && t.seconds > 0;
    const std::uint64_t gen = ++generation_;
    std::weak_ptr<ScreenStack*> weak = self_;
    auto done = [weak, gen](AnimationEnd) {
        const std::shared_ptr<ScreenStack*> s = weak.lock();
        if (s && *s && (*s)->generation_ == gen) (*s)->finishTransition();
    };
    if (m.fromStays) {
        // A translucent screen pushed: `from` stays shown below it, and only `to` moves.
        if (t.kind == ScreenTransition::Kind::Theme || !timed || !window() || to.window() != window()) return;
        running_ = {nullptr, &to, false, true, {}, true, 0, t.kind == ScreenTransition::Kind::Slide, detail::rtl(*this)};
        transitionActive_ = true;
        AnimationBuilder b = animate(to);
        b.duration(t.seconds).ease(t.ease);
        if (t.kind == ScreenTransition::Kind::Slide) b.slideFrom(edgeOf(t.from, running_.fromRight));
        b.fade(0, 1).onFinish(std::move(done));
        running_.handle = b.start();
        return;
    }
    if (t.kind == ScreenTransition::Kind::Theme) {
        dismiss(*from, m.fromOwned, Transition::Animated);
        // Its disappear trigger plays as a ghost (never hit, focused or laid out); a later push
        // or pop ends it.
        if (from->exiting()) {
            running_ = {from, &to, m.fromOwned, false, {}, m.fromCovers, m.fromIndex};
            transitionActive_ = true;
            // Nothing tells the stack when the ghost has played, and a translucent one keeps
            // screens below it shown until then: tick() watches it.
            if (!m.fromCovers) startTicking();
        }
        return;
    }
    if (!timed || !window() || from->window() != window()) {
        dismiss(*from, m.fromOwned, Transition::Immediate);
        return;
    }
    // Drawn, but neither hit nor focused until it hides.
    from->setInputExcluded(true);
    running_ = {from, &to, m.fromOwned, true, {}, m.fromCovers, m.fromIndex, t.kind == ScreenTransition::Kind::Slide,
                detail::rtl(*this)};
    transitionActive_ = true;
    if (t.kind == ScreenTransition::Kind::Slide) {
        // Push: the new screen slides in from `t.from` over the old one, fading in. Pop: the
        // popped screen (above the one below) slides out towards that side, fading out.
        AnimationBuilder b = animate(m.forward ? to : *from);
        b.duration(t.seconds).ease(t.ease);
        if (m.forward) b.slideFrom(edgeOf(t.from, running_.fromRight)).fade(0, 1);
        else b.slideTo(edgeOf(t.from, running_.fromRight)).fade(1, 0);
        b.onFinish(std::move(done));
        running_.handle = b.start();
    } else if (m.toShown) {
        // `to` was shown below the leaving translucent screen: only that one fades out.
        AnimationBuilder b = animate(*from);
        b.duration(t.seconds).ease(t.ease).fade(1, 0).onFinish(std::move(done));
        running_.handle = b.start();
    } else {
        AnimationBuilder b = animate(to);
        b.duration(t.seconds).ease(t.ease).fade(0, 1).with(*from).fade(1, 0).onFinish(std::move(done));
        running_.handle = b.start();
    }
}

void ScreenStack::finishTransition() {
    endPending_ = false;
    if (!transitionActive_) return;
    transitionActive_ = false;
    ++generation_;  // the animation's onFinish (the next update) is stale now
    Running r = std::exchange(running_, Running{});
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    if (r.animated) {
        r.handle.finish();
        if (r.incoming && isChild(r.incoming)) resetVisual(*r.incoming);
    }
    if (Widget* const ex = r.exiting; ex && isChild(ex)) {
        ex->setInputExcluded(false);
        // A pushed-over screen stays on the stack, hidden; a popped one goes (hidden, or removed
        // when created); one pushed again meanwhile is the top and stays.
        const bool hide = ex != top() && (r.animated || ex->exiting());  // a Theme ghost ends now
        if (hide) {
            if (indexOnStack(ex) != npos) ex->setVisible(false, Transition::Immediate);
            else dismiss(*ex, r.exitingOwned, Transition::Immediate);
        }
        if (r.animated) resetVisual(*ex);
    }
    syncShown();  // what the leaving screen kept shown below it hides now
}

Size ScreenStack::measure(Size available) {
    Widget* const t = top();
    return t ? t->measureCached(available) : Size{};
}

void ScreenStack::arrange(Rect r) {
    // A frozen screen hidden or removed by other code (its layout invalidated) thaws, so its
    // exit ends.
    syncPause();
    Widget::arrange(r);
    // The direction changed under a slide: it ends at rest, after this layout (hiding a screen may run
    // user code).
    if (transitionActive_ && running_.slides && running_.fromRight != detail::rtl(*this)) {
        endPending_ = true;
        requestAfterLayout();
    }
    for (const auto& c : children())
        if (c->visible()) c->arrangeCached(r);
}

bool ScreenStack::handleEvent(const Event& e) {
    if (!backPops_ || screens_.size() <= 1 || !isBackInput(e)) return false;
    // A consumed back: Back, then the pop's Close; a removal waits for the pop.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) {
        guard.emplace(*c);
        c->emitFeedback(UiFeedback::Back, this);
    }
    pop();
    return true;
}

bool ScreenStack::focusable() const {
    const Widget* const t = top();
    return t && t->visible() && !t->isFocusable() && !hasFocusableIn(*t);
}

void ScreenStack::childDetached(Widget& child) {
    // Runs no user code: what needs some waits for afterLayout.
    if (transitionActive_ && (running_.exiting == &child || running_.incoming == &child)) {
        if (running_.animated) {
            running_.handle.stop();  // a Hold fill on transform and opacity: no host setter runs
            resetVisual(child);
        }
        child.setInputExcluded(false);
        if (running_.exiting == &child) running_.exiting = nullptr;
        if (running_.incoming == &child) running_.incoming = nullptr;
        endPending_ = true;
        requestAfterLayout();
    }
    const std::size_t i = indexOnStack(&child);
    if (i == npos) return;
    const bool wasTop = i + 1 == screens_.size();
    release(screens_[i]);  // its own time scale back, wherever it goes
    screens_.erase(screens_.begin() + static_cast<std::ptrdiff_t>(i));
    syncPause();  // the screens a leaving pauseBelow screen froze thaw now
    // Which screens a translucent top shows may change: settled after the layout (hiding one
    // may run user code).
    syncPending_ = true;
    requestAfterLayout();
    // Hidden by this stack while below the top: a screen moved elsewhere shows again (showing
    // runs no user code).
    if (!child.visible() && !child.exiting()) child.setVisible(true, Transition::Immediate);
    if (wasTop) {
        if (Widget* t = top(); t && !t->visible()) t->setVisible(true, Transition::Immediate);
        refocusPending_ = true;
        requestAfterLayout();
    }
    invalidateLayout();
}

bool ScreenStack::tick(float dt) {
    const bool more = Widget::tick(dt);  // an onTick handler set on the stack
    if (!transitionActive_ || running_.animated || running_.exitingCovers || !running_.exiting) return more;
    if (running_.exiting->exiting()) return true;  // the ghost still plays
    finishTransition();                            // it has: the screens it kept shown hide
    return more;
}

void ScreenStack::focusWithinChanged(bool inside) {
    // Runs no user code. Focus left the stack's subtree (the top screen's focused widget hidden,
    // disabled or removed, or clearFocus): when it went nowhere, afterLayout refocuses the top
    // (or the stack itself), so back input keeps reaching the stack.
    if (inside) return;
    refocusPending_ = true;
    requestAfterLayout();
}

void ScreenStack::afterLayout() {
    if (endPending_) finishTransition();
    if (std::exchange(syncPending_, false)) syncShown();
    if (!std::exchange(refocusPending_, false)) return;
    Window* const win = window();
    if (!win) return;
    const Widget* const f = win->focusedWidget();
    if (!f || f == this) focusTop();
}

// --- Accessibility ---------------------------------------------------------------------------

void ScreenStack::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.role = AccessRole::Group;
    out.actions.remove(AccessAction::Activate);  // activate() does nothing
    if (enabled() && backPops_ && screens_.size() > 1) out.actions.add(AccessAction::Dismiss);
    // Named by its top screen (a screen named with setAccessibleName or label()), else "Screens".
    if (out.name.empty() && !screens_.empty() && screens_.back().widget)
        detail::AccessTreeBuilder::nameInto(*screens_.back().widget, out.name);
    if (out.name.empty()) out.name = detail::stringsOf(*this).get(StringId::ScreensName);
}

// Back's own test and pop (handleEvent).
bool ScreenStack::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    if (action == AccessAction::Activate) return false;
    if (action != AccessAction::Dismiss) return Widget::performAccessibilityAction(action, args);
    if (!enabled() || !backPops_ || screens_.size() <= 1) return false;
    return pop();
}

}  // namespace wb
