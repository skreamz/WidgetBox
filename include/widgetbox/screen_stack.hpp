#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "widgetbox/animation.hpp"
#include "widgetbox/easing.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup game
/// @{

/// The side a ScreenTransition::Kind::Slide brings a pushed screen in from (a popped screen
/// slides out towards the same side). Start and End follow the stack's layout direction
/// (Widget::layoutDirection): End, the default, is the right side, and the left one right to left.
/// Right and Left are the screen's own sides in both.
enum class SlideFrom : std::uint8_t { Right, Left, Top, Bottom, Start, End };

/// How ScreenStack moves between screens.
/// - Theme plays only the screens' own appear and disappear triggers (Style::triggers): the
///   incoming screen is shown with setVisible(true), the outgoing one hidden with
///   setVisible(false) (a created one removed with remove()), both Transition::Animated.
/// - Fade cross-fades the two screens' opacity.
/// - Slide moves a pushed screen in from the side `from` names (one own width or height away,
///   as slideFrom(Edge)) while it fades in; a pop mirrors it, the popped screen sliding out
///   towards that side while it fades out.
/// Fade and Slide run through the Animator on render transform and opacity only (never a
/// relayout), for `seconds` of animation time shaped by `ease`; a `seconds` that is not
/// positive and finite switches at once. A screen that stays shown (the one below a translucent
/// screen pushed or popped) is neither faded nor moved.
struct ScreenTransition {
    enum class Kind : std::uint8_t { Theme, Fade, Slide } kind = Kind::Theme;
    float seconds = 0.25f;
    Easing ease = Ease::OutCubic;
    /// Slide only: the side a pushed screen comes in from (default End).
    SlideFrom from = SlideFrom::End;
};

/// How one screen sits on a ScreenStack (pushWith, push(Widget&, ScreenOptions), replace).
/// ScreenOptions{} is a plain push: it covers the screens below and plays the stack's
/// transition.
struct ScreenOptions {
    /// False makes the screen translucent: while it is the top, the screens below it, down to
    /// and including the first one that covers, stay visible, laid out and painted, but take no
    /// input and no focus (back and focus stay on the top screen).
    bool coversBelow = true;
    /// Played when this screen is pushed (or replaces the top) instead of the stack's
    /// transition().
    std::optional<ScreenTransition> enter = std::nullopt;
    /// Played when this screen leaves the top by pop() or popTo() instead of the stack's
    /// transition().
    std::optional<ScreenTransition> exit = std::nullopt;
    /// Freezes (Widget::setTimeScale(0)) every screen below this one, shown or hidden, while
    /// this one is on the stack: a pause menu over a HUD, or over an inventory that hides the
    /// game. They stay frozen under further screens pushed over this one. Each gets its saved
    /// scale back when no pausing screen is above it any more, or when the frozen screen itself
    /// leaves the stack or starts an exit; a non-zero scale its owner set while it was frozen is
    /// kept.
    bool pauseBelow = false;
};

/// A stack of full-size screens (menus, settings pages): push one, and back (gamepad B, Escape,
/// Android Back) pops it and returns focus to where it was on the screen below. typeName
/// "ScreenStack".
///
/// Layout: every screen fills the stack, which measures as its top screen. Only the top screen,
/// plus an exiting one during a Fade or Slide, is visible; the screens below are hidden
/// (Transition::Immediate), keep their state, and are neither laid out nor painted. A
/// translucent top (ScreenOptions::coversBelow false) keeps the screens below it shown, down to
/// and including the first that covers: they are laid out and painted under it but take no
/// pointer input and no focus (as an exiting screen). A popup anchored in a screen that takes
/// no input (shown under a translucent top, or exiting during a Fade or Slide) counts as out of
/// view: it closes after the update's last layout round, as under a covering screen, also when
/// code opens it there later. ScreenOptions::pauseBelow sets the time scale of every screen
/// below the pausing one to 0, shown or hidden. While a transition runs, the screens the leaving
/// screen showed below it stay shown until it ends.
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
/// transition finishes the running one first, synchronously, as does a replace. A push or
/// replace plays the new screen's ScreenOptions::enter, a pop or popTo the leaving top's
/// ScreenOptions::exit, each else the stack's transition(). A Slide under way when the stack's layout
/// direction changes ends at once.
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
        pushScreen(screen, true, ScreenOptions{});
        return screen;
    }
    /// push<T>, with the screen's options (translucency, its own enter and exit, pausing below).
    template <class T, class... A>
    T& pushWith(ScreenOptions options, A&&... args) {
        T& screen = add<T>(std::forward<A>(args)...);
        pushScreen(screen, true, std::move(options));
        return screen;
    }
    /// Pushes an existing widget: a child of this stack, or a widget elsewhere in this window,
    /// which moves here (Widget::moveTo) as the last child. It is hidden, not destroyed, when
    /// popped. A no-op for a widget already on the stack, for one in another window (or when the
    /// stack is in no window and the widget is not its child), and when moveTo refuses; moveTo's
    /// std::logic_error propagates (the stack itself, or one of its ancestors). A created screen
    /// that was popped is destroyed: never push it again.
    ScreenStack& push(Widget& screen) { return push(screen, ScreenOptions{}); }
    /// push(Widget&), with the screen's options.
    ScreenStack& push(Widget& screen, ScreenOptions options);
    /// Swaps the top screen for a created screen of type T with one transition (the new
    /// screen's enter, else the stack's): `popped` fires for the old top, then `pushed` for the
    /// new one, and the depth stays the same. The old top exits as a pop's does (a created one
    /// is destroyed after its exit). On an empty stack it is a push.
    template <class T, class... A>
    T& replace(A&&... args) {
        return replaceWith<T>(ScreenOptions{}, std::forward<A>(args)...);
    }
    /// replace<T>, with the new screen's options.
    template <class T, class... A>
    T& replaceWith(ScreenOptions options, A&&... args) {
        T& screen = add<T>(std::forward<A>(args)...);
        replaceScreen(screen, true, std::move(options));
        return screen;
    }
    /// replace<T> with an existing widget, taken as push(Widget&) takes it (a no-op in the same
    /// cases, including a widget already on the stack).
    ScreenStack& replace(Widget& screen, ScreenOptions options = {});
    /// Pops the top screen: `popped` fires for it, the screen below shows and takes focus, and the
    /// popped one exits (its ScreenOptions::exit, else the stack's transition). False, changing
    /// nothing, at a depth of 1 or less.
    bool pop();
    /// Pops every screen above `screen`, top first (one `popped` each), with one transition from
    /// the old top to `screen` (the old top's exit, else the stack's). A no-op when `screen` is
    /// not on the stack or is its top.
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
    /// The transition a push or pop plays when the screen's ScreenOptions name none (default
    /// Theme).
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
    /// Runs the base (an onTick handler), and ends a Theme transition whose translucent screen's
    /// disappear ghost has played, so the screens it kept shown below it hide.
    bool tick(float dt) override;

private:
    struct Entry {
        Widget* widget;
        bool owned;
        ScreenOptions options;
        bool paused = false;    ///< frozen by a pauseBelow screen above it
        float savedScale = 1;   ///< its time scale before that
    };
    /// A running Fade or Slide (or the ghost of a Theme exit).
    struct Running {
        Widget* exiting = nullptr;
        Widget* incoming = nullptr;
        bool exitingOwned = false;
        bool animated = false;  ///< Fade or Slide (a Theme exit is the ghost's own)
        AnimationHandle handle{};
        /// The exiting screen was translucent: the screens it showed below its stack index stay
        /// shown until the transition ends.
        bool exitingCovers = true;
        std::size_t exitingIndex = 0;
        bool slides = false;     ///< a Slide
        bool fromRight = false;  ///< the stack was laid out right to left when it began
    };

    void pushScreen(Widget& screen, bool owned, ScreenOptions options);
    void replaceScreen(Widget& screen, bool owned, ScreenOptions options);
    /// While screen is still the top child (`replacing`: still on the stack, which a popped
    /// handler that pushed another keeps it): UiFeedback::Open, then `pushed` (user code).
    void emitPushed(Widget& screen, bool replacing = false);
    /// Queues an auto-close for every open popup of the window anchored in `screen`.
    void closePopupsIn(Widget& screen);
    /// push(Widget&)'s checks and move: whether `screen` is now a child ready to go on the stack.
    bool adopt(Widget& screen);
    /// Pops entries [keep, depth) (keep >= 1).
    void popAbove(std::size_t keep);
    /// Focuses the top screen (enterFocus), else the stack itself.
    void focusTop();
    /// Plays `t` from `from` (leaving the top) to `to` (the new top, already shown). forward: a
    /// push or replace. fromOwned: `from` is destroyed at the end. fromStays: `from` stays shown
    /// below a translucent `to` (only `to` animates). toShown: `to` was shown already, below a
    /// translucent `from` (only `from` animates). fromCovers and fromIndex: Running's.
    struct Move {
        Widget* from;
        bool fromOwned;
        bool fromStays;
        bool fromCovers;
        std::size_t fromIndex;
        Widget* to;
        bool toShown;
        bool forward;
    };
    void playTransition(const Move& m, const ScreenTransition& t);
    /// Ends the running transition at once: the exiting screen is hidden (or removed) and both
    /// screens' transform and opacity reset.
    void finishTransition();
    /// Fade and Slide reset what they animated on a screen: transform and opacity.
    static void resetVisual(Widget& w);
    /// Hides (or removes) a screen that left the stack, now.
    void dismiss(Widget& w, bool owned, Transition mode);
    bool isChild(const Widget* w) const;
    std::size_t indexOnStack(const Widget* w) const;
    /// The lowest stack index shown while index k is the top shown screen: k, walking down while
    /// the screen there is translucent.
    std::size_t chainStart(std::size_t k) const;
    /// Shows the screens a translucent top keeps shown (input excluded), hides the other screens
    /// below the top (except the exiting one), then syncPause().
    void syncShown();
    /// Freezes the screens a pauseBelow screen above them keeps frozen, and gives the others
    /// their previous time scale back (one that is exiting too). Runs no user code.
    void syncPause();
    /// A screen leaving the stack: its time scale back, input no longer excluded. No user code.
    static void release(Entry& e);

    std::vector<Entry> screens_;
    Running running_;
    bool transitionActive_ = false;
    bool refocusPending_ = false;  ///< afterLayout: focus the top when focus is on the stack or nowhere
    bool endPending_ = false;      ///< afterLayout: a transition's screen left; finish the rest
    bool syncPending_ = false;     ///< afterLayout: a screen left; syncShown
    bool backPops_ = true;
    ScreenTransition transition_{};
    std::uint64_t generation_ = 0;
    /// Watched by the animations' onFinish: the stack may be gone when one runs.
    std::shared_ptr<ScreenStack*> self_;
};

/// @}

}  // namespace wb
