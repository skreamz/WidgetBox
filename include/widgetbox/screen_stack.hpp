#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "widgetbox/animation.hpp"
#include "widgetbox/easing.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup game
/// @{

/// How ScreenStack moves between screens.
/// - Theme plays only the screens' own appear and disappear triggers (Style::triggers): the
///   incoming screen is shown with setVisible(true), the outgoing one hidden with
///   setVisible(false) (a created one removed with remove()), both Transition::Animated.
/// - Fade cross-fades the two screens' opacity.
/// - Slide moves a pushed screen in from the right (slideFrom(Edge::Right)) while it fades in; a
///   pop mirrors it, the popped screen sliding out to the right while it fades out.
/// Fade and Slide run through the Animator on render transform and opacity only (never a
/// relayout), for `seconds` of animation time shaped by `ease`; a `seconds` that is not
/// positive and finite switches at once.
struct ScreenTransition {
    enum class Kind : std::uint8_t { Theme, Fade, Slide } kind = Kind::Theme;
    float seconds = 0.25f;
    Easing ease = Ease::OutCubic;
};

/// A stack of full-size screens (menus, settings pages): push one, and back (gamepad B, Escape,
/// Android Back) pops it and returns focus to where it was on the screen below. typeName
/// "ScreenStack".
///
/// Layout: every screen fills the stack, which measures as its top screen. Only the top screen,
/// plus an exiting one during a Fade or Slide, is visible; the screens below are hidden
/// (Transition::Immediate), keep their state, and are neither laid out nor painted.
///
/// Focus: a screen pushed without a focus group gets FocusGroup{} (remembering), so its focus
/// memory lives on the screen. Push and pop focus the new top through Widget::enterFocus(): a
/// popped-to screen returns to the widget it last focused (else its first Tab stop). While the
/// top screen has no focusable descendant the stack itself is focusable (and skips Tab), and push
/// and pop focus it, so back input still reaches it. When focus leaves the stack for nowhere (the
/// top's focused widget hidden, disabled or removed, or Window::clearFocus), the next layout
/// focuses the top again (enterFocus), else the stack.
///
/// Back: with backPops() and a depth above 1, a back input bubbled to the stack is consumed and
/// pops: a gamepad B down that is not a repeat, Escape with no modifiers that is not a repeat,
/// and Key::Back that is not a repeat. At depth 1 nothing is consumed, so bindings and
/// Window::backRequested still see it. Open popups, dialogs and drags take back first (the
/// window dismisses them before routing by focus).
///
/// Transitions: during a Fade or Slide the exiting screen is drawn but takes no pointer input and
/// no focus (its subtree is skipped by hit-testing and focus); it is hidden (Immediate, a created
/// one removed) when its animation ends, its transform and opacity reset. A push or pop during a
/// transition finishes the running one first, synchronously.
///
/// Screens are children of the stack. A child that is not on the stack is laid out and painted
/// as the stack's other children are (it fills the stack while visible); keep such children
/// hidden or push them. A screen removed or moved away by other code leaves the stack (no
/// popped); when it was the top, the screen below shows, and takes focus after the next layout
/// when focus went nowhere.
class ScreenStack : public Widget {
public:
    ScreenStack();
    ~ScreenStack() override;

    /// Creates a screen of type T as the last child and pushes it. It is destroyed when popped
    /// (after its exit, if one plays).
    template <class T, class... A>
    T& push(A&&... args) {
        T& screen = add<T>(std::forward<A>(args)...);
        pushScreen(screen, true);
        return screen;
    }
    /// Pushes an existing widget: a child of this stack, or a widget elsewhere in this window,
    /// which moves here (Widget::moveTo) as the last child. It is hidden, not destroyed, when
    /// popped. A no-op for a widget already on the stack, for one in another window (or when the
    /// stack is in no window and the widget is not its child), and when moveTo refuses; moveTo's
    /// std::logic_error propagates (the stack itself, or one of its ancestors). A created screen
    /// that was popped is destroyed: never push it again.
    ScreenStack& push(Widget& screen);
    /// Pops the top screen: `popped` fires for it, the screen below shows and takes focus, and the
    /// popped one exits. False, changing nothing, at a depth of 1 or less.
    bool pop();
    /// Pops every screen above `screen`, top first (one `popped` each), with one transition from
    /// the old top to `screen`. A no-op when `screen` is not on the stack or is its top.
    void popTo(Widget& screen);

    /// The top screen (null when empty) and how many screens are on the stack.
    Widget* top() const { return screens_.empty() ? nullptr : screens_.back().widget; }
    std::size_t depth() const { return screens_.size(); }

    /// Whether back input pops (default true).
    ScreenStack& setBackPops(bool on) {
        backPops_ = on;
        return *this;
    }
    bool backPops() const { return backPops_; }
    /// The transition the next push or pop plays (default Theme).
    ScreenStack& setTransition(ScreenTransition t) {
        transition_ = t;
        return *this;
    }
    const ScreenTransition& transition() const { return transition_; }

    /// After a screen became the top by a push (it is shown and focused).
    Signal<Widget&> pushed;
    /// For each popped screen, top first, after the new top took focus and before a created
    /// screen is destroyed.
    Signal<Widget&> popped;

    std::string_view typeName() const override { return "ScreenStack"; }
    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    /// True while the top screen has no focusable descendant that is visible and enabled.
    bool focusable() const override;

protected:
    bool skipsTab() const override { return true; }
    /// AccessRole Group, named by its label, else the top screen's accessible name (its
    /// setAccessibleName, else label(), else its described name), else
    /// "Screens". Dismiss while enabled, backPops() and depth() > 1: it pops, as back does.
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    void childDetached(Widget& child) override;
    void afterLayout() override;
    void focusWithinChanged(bool inside) override;

private:
    struct Entry {
        Widget* widget;
        bool owned;
    };
    /// A running Fade or Slide (or the ghost of a Theme exit).
    struct Running {
        Widget* exiting = nullptr;
        Widget* incoming = nullptr;
        bool exitingOwned = false;
        bool animated = false;  ///< Fade or Slide (a Theme exit is the ghost's own)
        AnimationHandle handle{};
    };

    void pushScreen(Widget& screen, bool owned);
    /// Pops entries [keep, depth) (keep >= 1).
    void popAbove(std::size_t keep);
    /// Focuses the top screen (enterFocus), else the stack itself.
    void focusTop();
    /// Plays the move from `from` (leaving; null for none) to `to` (the new top, already shown).
    /// forward: a push. fromOwned: `from` is destroyed at the end.
    void playTransition(Widget* from, bool fromOwned, Widget& to, bool forward);
    /// Ends the running transition at once: the exiting screen is hidden (or removed) and both
    /// screens' transform and opacity reset.
    void finishTransition();
    /// Fade and Slide reset what they animated on a screen: transform and opacity.
    static void resetVisual(Widget& w);
    /// Hides (or removes) a screen that left the stack, now.
    void dismiss(Widget& w, bool owned, Transition mode);
    bool isChild(const Widget* w) const;
    std::size_t indexOnStack(const Widget* w) const;

    std::vector<Entry> screens_;
    Running running_;
    bool transitionActive_ = false;
    bool refocusPending_ = false;  ///< afterLayout: focus the top when focus is on the stack or nowhere
    bool endPending_ = false;      ///< afterLayout: a transition's screen left; finish the rest
    bool backPops_ = true;
    ScreenTransition transition_{};
    std::uint64_t generation_ = 0;
    /// Watched by the animations' onFinish: the stack may be gone when one runs.
    std::shared_ptr<ScreenStack*> self_;
};

/// @}

}  // namespace wb
