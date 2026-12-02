// ScreenStack: full-size screens with back, focus memory and transitions (Layer 3e).
#include "widgetbox/accessibility.hpp"
#include "widgetbox/screen_stack.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include "widgetbox/context.hpp"

namespace wb {

namespace {

// Whether a visible, enabled descendant of w can take focus.
bool hasFocusableIn(const Widget& w) {
    for (const auto& c : w.children()) {
        if (!c->visible() || !c->enabled()) continue;
        if (c->focusable() || hasFocusableIn(*c)) return true;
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

ScreenStack& ScreenStack::push(Widget& screen) {
    if (&screen == this || indexOnStack(&screen) != npos) return *this;
    finishTransition();  // a popped screen still exiting is hidden first, then shows again below
    if (screen.parent() != this) {
        // Another window's widget (or any widget while the stack is in no window) is not taken.
        if (!window() || screen.window() != window()) return *this;
        if (!screen.moveTo(*this)) return *this;
    } else if (window() && indexOf(screen) + 1 != children().size()) {
        if (!screen.moveTo(*this)) return *this;  // last child: painted and hit above the others
    }
    // A handler run by the move may have pushed it meanwhile.
    if (screen.parent() == this && indexOnStack(&screen) == npos) pushScreen(screen, false);
    return *this;
}

void ScreenStack::pushScreen(Widget& screen, bool owned) {
    // Focus, blurred and appear handlers run below: removals wait for this scope.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    finishTransition();
    Widget* const old = top();
    if (!screen.focusGroup()) screen.setFocusGroup(FocusGroup{});
    screens_.push_back({&screen, owned});
    screen.setVisible(true, transition_.kind == ScreenTransition::Kind::Theme ? Transition::Animated
                                                                              : Transition::Immediate);
    focusTop();  // before the old top hides, so focus never drops out of the stack
    // A created screen is usually filled after the push: focus it once it has content.
    refocusPending_ = true;
    requestAfterLayout();
    if (old && old != &screen) playTransition(old, false, screen, true);
    invalidateLayout();
    if (screen.parent() == this && top() == &screen) pushed.emit(screen);  // last: user code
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
    // Top first.
    std::vector<Entry> gone(screens_.rbegin(), screens_.rend() - static_cast<std::ptrdiff_t>(keep));
    screens_.resize(keep);
    if (Widget* t = top())
        t->setVisible(true, transition_.kind == ScreenTransition::Kind::Theme ? Transition::Animated
                                                                             : Transition::Immediate);
    focusTop();
    for (const Entry& e : gone)
        if (isChild(e.widget)) popped.emit(*e.widget);  // user code
    // The screens between the old top and the target are hidden already; created ones go now.
    for (std::size_t i = 1; i < gone.size(); ++i)
        if (isChild(gone[i].widget) && indexOnStack(gone[i].widget) == npos)
            dismiss(*gone[i].widget, gone[i].owned, Transition::Immediate);
    const Entry& old = gone.front();
    if (isChild(old.widget) && indexOnStack(old.widget) == npos) {
        Widget* const t = top();
        if (t && t != old.widget) playTransition(old.widget, old.owned, *t, false);
        else dismiss(*old.widget, old.owned, Transition::Immediate);
    }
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

void ScreenStack::playTransition(Widget* from, bool fromOwned, Widget& to, bool forward) {
    finishTransition();  // a popped handler may have started one
    const ScreenTransition t = transition_;
    if (t.kind == ScreenTransition::Kind::Theme) {
        dismiss(*from, fromOwned, Transition::Animated);
        // Its disappear trigger plays as a ghost (never hit, focused or laid out); a later push
        // or pop ends it.
        if (from->exiting()) {
            running_ = {from, &to, fromOwned, false, {}};
            transitionActive_ = true;
        }
        return;
    }
    if (!(std::isfinite(t.seconds) && t.seconds > 0) || !window() || from->window() != window()) {
        dismiss(*from, fromOwned, Transition::Immediate);
        return;
    }
    // Drawn, but neither hit nor focused until it hides.
    from->setInputExcluded(true);
    running_ = {from, &to, fromOwned, true, {}};
    transitionActive_ = true;
    const std::uint64_t gen = ++generation_;
    std::weak_ptr<ScreenStack*> weak = self_;
    auto done = [weak, gen](AnimationEnd) {
        const std::shared_ptr<ScreenStack*> s = weak.lock();
        if (s && *s && (*s)->generation_ == gen) (*s)->finishTransition();
    };
    if (t.kind == ScreenTransition::Kind::Slide) {
        // Push: the new screen slides in from the right over the old one, fading in. Pop: the
        // popped screen (above the one below) slides out to the right, fading out.
        AnimationBuilder b = animate(forward ? to : *from);
        b.duration(t.seconds).ease(t.ease);
        if (forward) b.slideFrom(Edge::Right).fade(0, 1);
        else b.slideTo(Edge::Right).fade(1, 0);
        b.onFinish(std::move(done));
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
    Widget* const ex = r.exiting;
    if (!ex || !isChild(ex)) return;
    ex->setInputExcluded(false);
    // A pushed-over screen stays on the stack, hidden; a popped one goes (hidden, or removed when
    // created); one pushed again meanwhile is the top and stays.
    const bool hide = ex != top() && (r.animated || ex->exiting());  // a Theme ghost ends now
    if (hide) {
        if (indexOnStack(ex) != npos) ex->setVisible(false, Transition::Immediate);
        else dismiss(*ex, r.exitingOwned, Transition::Immediate);
    }
    if (r.animated) resetVisual(*ex);
}

Size ScreenStack::measure(Size available) {
    Widget* const t = top();
    return t ? t->measureCached(available) : Size{};
}

void ScreenStack::arrange(Rect r) {
    Widget::arrange(r);
    for (const auto& c : children())
        if (c->visible()) c->arrangeCached(r);
}

bool ScreenStack::handleEvent(const Event& e) {
    if (!backPops_ || screens_.size() <= 1 || !isBackInput(e)) return false;
    pop();
    return true;
}

bool ScreenStack::focusable() const {
    const Widget* const t = top();
    return t && t->visible() && !t->focusable() && !hasFocusableIn(*t);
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
    screens_.erase(screens_.begin() + static_cast<std::ptrdiff_t>(i));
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
    if (out.name.empty() && !screens_.empty() && screens_.back().widget) {
        AccessInfo top;
        screens_.back().widget->describeAccessibilityInto(top);
        out.name = std::move(top.name);
    }
    if (out.name.empty()) out.name = "Screens";
}

// Back's own test and pop (handleEvent).
bool ScreenStack::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    if (action == AccessAction::Activate) return false;
    if (action != AccessAction::Dismiss) return Widget::performAccessibilityAction(action, args);
    if (!enabled() || !backPops_ || screens_.size() <= 1) return false;
    return pop();
}

}  // namespace wb
