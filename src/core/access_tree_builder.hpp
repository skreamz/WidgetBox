#pragma once

// The accessibility tree's builder (access_tree.cpp): describes windows into an AccessTree,
// compares each build with the last one, runs the flush and routes actions. A friend of Widget,
// Window, Context and AccessTree.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"

namespace wb::detail {

class AccessTreeBuilder {
public:
    // Describes every window of the Context into t (the activation build: no events).
    static void populate(Context& c, AccessTree& t);
    // The flush step of Context::update (inside its DispatchGuard).
    static void flush(Context& c, AccessTree& t);
    // A posted action's run (inside the jobs' DispatchGuard). With a target it runs on the part
    // that is the target now, wherever id's part went. byShownText: see requestShownTextEdit.
    static void runAction(Context& c, AccessNodeId id, const AccessPartTarget* target, AccessAction action,
                          const AccessArgs& args, bool byShownText = false);
    // Whether Context::requestAccessibilityAction may post the action; binds a part to its item.
    static bool mayRequest(const AccessTree& t, AccessNodeId id, AccessAction action, std::uint64_t partsChange,
                           std::shared_ptr<AccessPartTarget>& target);
    // ~Widget (Context::forget): the widget's nodes forget it.
    static void widgetGone(AccessTree& t, const Widget& w);
    // Describes window w into t, with no comparison and no events (dumpAccessibilityTree).
    static void describeOnce(AccessTree& t, Window& w);
    // AccessTree::node: describes part id.part (1-based) of the owner slot's widget into a node
    // kept until the next flush, or null when the widget is gone or the part is past its limit.
    static const AccessNode* describePart(AccessTree& t, AccessNodeId id);
    // Whether part `part` (1-based) is below w's accessibilityPartLimit() now.
    static bool partInRange(const Widget& w, std::uint32_t part);
    // Whether id's owner is alive and id.part is in range now (requestAccessibilityAction).
    static bool partAlive(const AccessTree& t, AccessNodeId id);
    // Whether the part numbers of id's owner still name what the last build described
    // (Widget::accessibilityPartsChange).
    static bool partsDescribed(const AccessTree& t, AccessNodeId id);
    // Binds part id.part of the owner to its item (Widget::accessibilityPartTarget); may be null.
    static std::shared_ptr<AccessPartTarget> partTarget(const AccessTree& t, AccessNodeId id);
    // The widget of a node or part, while its node is in the tree; else null.
    static Widget* ownerOf(const AccessTree& t, AccessNodeId id);
    // w's Widget::accessibilityPartsChange().
    static std::uint64_t partsChangeOf(const Widget& w);
    // AccessBinding: the part of w a target is now, 1-based (0: gone, or past the limit).
    static std::uint32_t partOf(const Widget& w, const AccessPartTarget& target);
    // AccessBinding: describes part `part` (1-based, in range) of w afresh into `out`.
    static void describePartNow(Context& c, const Widget& w, std::uint32_t part, AccessInfo& out);
    // TestDriver: what shows of part `part` (1-based, in range) inside w's bounds(), in w's frame.
    static Rect partRect(const Widget& w, std::uint32_t part);
    // TestDriver: whether `hit` (w or inside it) lies on part `part` of w: it is w itself, or in a
    // child that belongs to the part or to one that the part holds (a widget in the row or its cell).
    // False for a child of another part, or of w alone.
    static bool partHolds(const Widget& w, std::uint32_t part, const Widget& hit);
    // TestDriver: Widget::accessibilityPartTakesPress of part `part` (1-based, in range).
    static bool partTakesPress(const Widget& w, std::uint32_t part, Vec2 p, PointerType type);
    // TestDriver: Widget::scrollIntoView for a part. It scrolls what is around w, not w itself.
    static void revealPart(const Widget& w, std::uint32_t part);
    // Posts an action (requestAccessibilityAction, AccessBinding), checked already.
    static void postAction(Context& c, AccessNodeId id, std::shared_ptr<AccessPartTarget> target,
                           AccessAction action, AccessArgs args, bool byShownText = false);
    // Assigns w's accessible name to `out` (keeping out's capacity), for a widget named after
    // another (a Popup after its anchor, a DateField's text field after the DateField): its
    // setAccessibleName override, else its label's name (labelNameInto), else its label(), else
    // (only then) the name of a full description into a reused scratch AccessInfo, so a
    // re-describe allocates nothing once the scratch has grown. That holds for a call and one nested
    // in its description; from the third level on, each uses a local AccessInfo, which may allocate.
    // Host thread.
    static void nameInto(const Widget& w, std::string& out);
    // Assigns the name of the widget that labels w (Widget::setLabeledBy) to `out` and gives
    // true. False, with `out` as it was, when w has no label or the label no name, and inside
    // another call: a link is followed one step. Allocates nothing once warm. Host thread.
    static bool labelNameInto(const Widget& w, std::string& out);
    // The name that the app gave w (setAccessibleName, else its label's name, else label()) into
    // `out`, left alone and false without one.
    static bool givenNameInto(const Widget& w, std::string& out);
    // How many texts Context::announce has taken: a count to compare. 0 with no tree.
    static std::uint64_t announcements(const Context& c);
    // Whether w gets a root: not a Preview, not a world screen.
    static bool isOsWindow(const Window& w);

private:
    using Slot = AccessTree::Slot;
    using WindowTree = AccessTree::WindowTree;
    using IndexEntry = AccessTree::IndexEntry;
    // The state of one window's walk (build).
    struct Walk {
        WindowTree& wt;
        Window& win;
        const Widget* modal;
    };
    static std::uint32_t newSlot(WindowTree& wt);
    static void addChildren(Walk& k, Widget& w, std::uint32_t parent, bool inRegion);
    static void addWidget(Walk& k, Widget& x, std::uint32_t parent, bool inRegion);
    // With accessibilityHidesChildren(): walks w's shown descendants (w is `owner` or inside it);
    // one that owner.accessibilityPartOfChild maps to a built part joins that part's node with
    // its subtree, one mapped to -1 is walked through, any other is left out.
    static void addPartChildren(Walk& k, Widget& owner, Widget& w, std::uint32_t firstSlot, int firstPart,
                                int parts, bool inRegion);
    // Swaps the buffers and describes win into wt, with the world screens that hang under it.
    // Exception-safe: when a description throws, wt is left empty (count 0, no index) and not
    // built, and the exception propagates.
    static void build(Context& c, WindowTree& wt, Window& win);
    // build's walk: the root, the world screens hanging here, the children and the overlay.
    static void describeWindow(Context& c, WindowTree& wt, Window& win);
    // Describes world screen window x under wt's root (slot 0).
    static void addWorld(WindowTree& wt, Window& x);
    // The OS window whose tree world screen window x hangs under: its projection's host when
    // that is an OS window of c, else c's first OS window; null when x is not a world screen's
    // window, or c has no OS window (x then keeps its own root).
    static Window* hostOf(Context& c, const Window& x);
    // A rect in window x's units, as a node of window `tree`'s tree: itself in its own window;
    // a world screen's projected into its host (empty when off screen or without a projection).
    static Rect place(const Window& x, WindowId tree, Rect r);
    // A node rect: r (in w's own frame: its bounds, a part's rect) clipped to w.visibleBounds()
    // (the clipping ancestors and window x's rect), mapped to window x (mapRectToWindow) and
    // placed; empty when nothing of it shows.
    static Rect visibleRect(const Window& x, WindowId tree, const Widget& w, Rect r);
    // Refreshes wt.attached from the world screens hanging under host, clearing their
    // accessibilityChanged_; whether anything changed (a flag, the set, a modal or a focus).
    static bool syncAttached(Context& c, WindowTree& wt, Window& host);
    // Compares wt's build with its previous one, appending events (and live texts) to t.
    static void diff(Context& c, AccessTree& t, WindowTree& wt);
    // Sends the held values whose throttle window ended; recounts wt.pendingValues.
    static void deliverValues(Context& c, AccessTree& t, WindowTree& wt);
    // The focused node: of the world screen holding the input redirect when it hangs here and
    // has a focused widget, else of win.
    static std::optional<AccessNodeId> focusOf(Context& c, const WindowTree& wt, const Window& win);
    static void pushEvent(AccessTree& t, AccessEvent e, std::uint32_t text = AccessTree::kNoText);
    // Copies a live node's "name. value" into a text of t; returns its index.
    static std::uint32_t liveText(AccessTree& t, const AccessInfo& info);
    static void resetInfo(AccessInfo& out);
};

// Adds `then` to a spoken text: after a full stop, or a space where the text ends in a punctuation mark
// of its own, in any script. An empty `then` adds nothing.
void joinSpoken(std::string& text, std::string_view then);

}  // namespace wb::detail
