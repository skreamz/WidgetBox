// Internal: focus neighbours, focus groups and focus memory (Widget::focusNav_), and the
// searches spatial navigation runs inside a group (focus_nav.cpp).
#pragma once

#include <array>
#include <optional>
#include <vector>

#include "widgetbox/geometry.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb::detail {

struct FocusNav {
    // A neighbour for one direction: a watched target, or a block.
    struct Link {
        Widget* target = nullptr;
        bool blocked = false;
        ScopedConnection gone;  // target->destroyed: forget it
    };
    std::array<Link, 4> links;  // indexed by NavDirection
    std::optional<FocusGroup> group;
    std::optional<int> playerScope;  // Widget::setPlayerScope
    // The widget last focused inside a remembering group. This FocusNav is linked into that
    // widget's rememberedBy_ list (memPrev, memNext), so ~Widget forgets it; nothing allocates.
    Widget* memory = nullptr;
    FocusNav* memPrev = nullptr;
    FocusNav* memNext = nullptr;

    FocusNav() = default;
    FocusNav(const FocusNav&) = delete;
    FocusNav& operator=(const FocusNav&) = delete;
    ~FocusNav();

    // Makes w (null: none) the memory, moving this FocusNav to w's list.
    void remember(Widget* w) noexcept;
    // ~Widget: clears the memory of every focus group that remembers w.
    static void forgetRemembered(Widget& w) noexcept;
};

// Whether any widget, in any window or none, scopes a player (Widget::setPlayerScope): with
// none, a pad event never looks for a scope.
bool anyPlayerScopes() noexcept;

// The direction of a unit axis vector (arrows, D-pad): the one place Vec2 maps to NavDirection.
NavDirection navDirectionOf(Vec2 dir);

// The innermost focus group at or above w (null: none, the window).
Widget* innermostFocusGroup(Widget* w);

// `list` holds the drawn focus order (Window::navigateSpatial filters it).

// Today's spatial search over `list`, limited to `group`'s subtree (null: all):
// window-space centres, candidates other than `from`, the 90 degree cone around `dir`, the
// lowest primary + 2 * perp. Null when nothing qualifies.
Widget* coneWinner(const std::vector<Widget*>& list, const Widget& from, const Widget* group, Vec2 dir);

// FocusWrap::Wrap inside `group`: among its candidates whose window-space extent across
// `dir` overlaps from's, the one farthest against `dir` (smallest primary; ties: smaller perp,
// then focus order); with none overlapping, the lowest primary + 2 * perp over the group.
Widget* wrapWinner(const std::vector<Widget*>& list, const Widget& from, const Widget& group, Vec2 dir);

}  // namespace wb::detail
