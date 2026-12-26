#pragma once
// Internal: what an accessibility element that outlives a tree (macOS, iOS) stands for. Shared by the
// native module's Apple bridges and the core's tests.
#include <cstdint>
#include <memory>
#include <optional>

#include "widgetbox/accessibility.hpp"

namespace wb {
class Context;
}

namespace wb::detail {

// The widget, or the part of one (a row, a cell, a tab, a day), that a node id named when the binding
// was made. A part is followed through its widget's changes, as the target of a queued action is
// (Widget::accessibilityPartTarget), so what is asked of it later reaches the row that was read,
// whatever number that row has by then.
//
// Host thread only. It keeps no pointer to the widget: it answers "gone" once the row, the model, the
// view, the window or the tree is. A copy stands for the same part. Cost: a bound row or cell is one
// small allocation and one weak reference in its view, which moves its key along on each change of the
// rows (a few instructions per bound part); the view drops the references of released bindings as it
// binds new ones, so it holds at most about twice as many as are alive.
class AccessBinding {
public:
    // Binds to node `id`, as the tree describes it now. A part whose widget changed since that
    // description has no safe meaning: a binding made from the same description stays, else it is unbound
    // (as if gone) until the next bind. May describe a part (user code), as AccessTree::node does.
    void bind(Context& c, AccessNodeId id);
    // The node id it has now; none when gone. Runs no user code.
    std::optional<AccessNodeId> node(Context& c) const;
    // Describes it as it is now into `out`; false when gone. May run user code.
    bool describe(Context& c, AccessInfo& out) const;
    // The actions it lists now (describe's, without copying a widget's texts); none when gone.
    std::optional<AccessActions> actions(Context& c) const;
    // Whether what it was bound to listed the action then.
    bool listed(AccessAction action) const { return listed_.has(action); }
    // For a part, gone or not: the node of its widget, which outlives its rows. None when the widget is
    // gone too, or for a binding to a widget. Runs no user code.
    std::optional<AccessNodeId> owner(Context& c) const;
    // Context::requestAccessibilityAction for it: false when it is gone or does not list the action. A
    // change the tree has not described yet does not matter. May run user code (its description).
    bool request(Context& c, AccessAction action, AccessArgs args = {}) const;

private:
    AccessNodeId id_{};
    std::shared_ptr<AccessPartTarget> target_;  // null: a widget, or a part that is its number
    std::uint64_t partsChange_ = 0;             // the description's that it was bound from
    AccessActions listed_;                      // the description's
    bool bound_ = false;
};

// The actions a client that can read only the shown text may take on a node: without SetText where
// that replaces another text (info.editText), which it cannot read.
AccessActions shownTextActions(const AccessInfo& info);

// Context::requestAccessibilityAction(id, SetText, ...) for such a client. The node is described
// afresh right before the action runs, and must still offer SetText by shownTextActions: a row that
// shows more than is edited by then keeps its text. Runs user code only then.
bool requestShownTextEdit(Context& c, AccessNodeId id, AccessArgs args, std::uint64_t partsChange);

}  // namespace wb::detail
