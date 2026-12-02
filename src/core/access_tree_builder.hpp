#pragma once

// The accessibility tree's builder (access_tree.cpp): describes windows into an AccessTree,
// compares each build with the last one, runs the flush and routes actions. A friend of Widget,
// Window, Context and AccessTree.

#include <cstddef>
#include <cstdint>
#include <optional>

#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"

namespace wb::detail {

class AccessTreeBuilder {
public:
    // Describes every window of the Context into t (the activation build: no events).
    static void populate(Context& c, AccessTree& t);
    // The flush step of Context::update (inside its DispatchGuard).
    static void flush(Context& c, AccessTree& t);
    // A posted action's run (inside the jobs' DispatchGuard).
    static void runAction(Context& c, AccessNodeId id, AccessAction action, const AccessArgs& args);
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
    // Swaps the buffers and describes win into wt.
    static void build(WindowTree& wt, Window& win);
    // Compares wt's build with its previous one, appending events (and live texts) to t.
    static void diff(Context& c, AccessTree& t, WindowTree& wt);
    // Sends the held values whose throttle window ended; recounts wt.pendingValues.
    static void deliverValues(Context& c, AccessTree& t, WindowTree& wt);
    static std::optional<AccessNodeId> focusOf(const WindowTree& wt, const Window& win);
    static void pushEvent(AccessTree& t, AccessEvent e, std::uint32_t text = AccessTree::kNoText);
    // Copies a live node's "name. value" into a text of t; returns its index.
    static std::uint32_t liveText(AccessTree& t, const AccessInfo& info);
    static void resetInfo(AccessInfo& out);
};

}  // namespace wb::detail
