#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/geometry.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

/// @addtogroup editor
/// @{

/// @file
/// The plain-data model of a dock space: a tree of splits and tab stacks for the main area,
/// floating areas, closed panels and per-panel state strings. Panels are named by string ids
/// (the model keeps ids no panel is registered for: placeholders). Every change goes through the
/// operations below, which leave the layout normalised; DockSpace rebuilds its widgets from it.

/// Where a panel goes relative to a target node: into it as a tab (Center, stacks only) or
/// beside it. Left means before the target and Right after it, in the order of the split's children; Top
/// and Bottom are what they say. A layout does not know the layout direction. Left to right, before is
/// the left side. In a right-to-left layout (Widget::layoutDirection) the first child is at the right,
/// so before is the right side: dockPanelAt(layout, "tree", scene, DockSide::Left) puts the tree left of
/// the scene in one and right of it in the other, and the saved text is the same.
enum class DockSide { Center, Left, Right, Top, Bottom };

/// A runtime node identity, unique within a layout (DockLayout::nextId), never saved: parsing
/// assigns fresh ids.
using DockNodeId = std::uint64_t;

/// The deepest tree (in nodes along one root-to-leaf path, the root counting 1) the parser
/// accepts; operations whose result would be deeper are refused, so every saved layout parses.
inline constexpr int kMaxDockDepth = 64;

/// A node of a dock tree: a Tabs stack of panels, or a Split of child nodes.
struct DockNode {
    enum class Kind { Tabs, Split };
    Kind kind = Kind::Tabs;
    DockNodeId id = 0;
    /// Split: Horizontal lays the children side by side, from the side where the layout starts; Vertical
    /// stacks them.
    Orientation orientation = Orientation::Horizontal;
    /// Split: the children and one weight per child (normalised: positive, summing to 1).
    std::vector<DockNode> children;
    std::vector<float> weights;
    /// Tabs: the panel ids in tab order and the current one.
    std::vector<std::string> panels;
    std::string current;
};

/// A floating area: its tree and rect in main-window layout units, a real place in either layout
/// direction. osWindow and desktopPos: an
/// OS-window float and its desktop position, kept through parse, serialise and operations.
struct DockFloatState {
    DockNode root;
    Rect rect;
    bool osWindow = false;
    std::optional<Vec2> desktopPos{};
};

/// A dock space's whole arrangement (see the file overview): the main tree, floating areas,
/// closed panels and the panels' saved state. serializeDockLayout writes it as text.
struct DockLayout {
    /// The main area's tree; an empty Tabs node is the empty dock space.
    DockNode main;
    /// Floating areas, back to front.
    std::vector<DockFloatState> floats;
    /// Closed panels (in no tree), in closing order.
    std::vector<std::string> closed;
    /// The panel shown maximised (in the main tree), or empty.
    std::string maximized;
    /// The host's state string per panel id (DockPanel's saver output), written as `state=`.
    /// Operations never change it.
    std::map<std::string, std::string> panelState;
    DockNodeId nextId = 1;
};

/// A parse diagnostic: its 1-based line, a message, and whether it is only a warning (an
/// unknown keyword skipped, a newer version). Warnings never fail a parse.
struct DockParseError {
    int line = 0;
    std::string message;
    bool warning = false;
};

/// The layout as text (UTF-8, one item per line, two spaces of indentation per tree level):
///   ```{.unparsed}
///   dock 1
///   main
///     split horizontal|vertical <weight> ...     (one weight per child, four decimals)
///       tabs [current=<id>]
///         panel <id> [state=<string>]
///   float x=<int> y=<int> w=<int> h=<int> [os] [desktop=<int>,<int>]
///     <one node>
///   closed <id> [state=<string>]
///   maximized <id>
///   ```
/// Ids and strings are bare when they are non-empty runs of [A-Za-z0-9_.:/-], else
/// double-quoted with the escapes \\\" \\\\ and \\n. Floats are written back to front.
std::string serializeDockLayout(const DockLayout& layout);

/// Parses serializeDockLayout's format. `#` comments (a line or the rest of one, outside quotes)
/// and blank lines are ignored, a UTF-8 BOM and CR before LF are accepted. Unknown keys
/// (key=value) and extra words are ignored; an unknown keyword skips its line and the lines
/// indented below it with a warning; a version above 1 parses with a warning (and there a child
/// line of a split with an unknown keyword is a child kind this version does not know: skipped
/// with its weight, with a warning). Errors (no leading
/// `dock` line, bad indentation, a bad or missing number, a weight count that differs from the
/// children, nesting deeper than kMaxDockDepth, a known keyword out of place such as a `panel`
/// outside `tabs`, a bad quoted string) make it return nullopt. Every diagnostic is appended to
/// `errors` with its line (at most 100 errors and 100 warnings per parse, capped apart, so a
/// refused parse always reports an error). The result has fresh node ids and is
/// normalised.
std::optional<DockLayout> parseDockLayout(std::string_view text,
                                          std::vector<DockParseError>* errors = nullptr);

/// Normalises in place: empty stacks are removed (the main root may stay an empty stack), splits
/// with no children are removed and those with one are replaced by it, a split child with its
/// parent's orientation is flattened into it (its children's weights scaled by its weight),
/// weights that are missing, not finite or not positive become the mean of the valid ones (1 when
/// none is) and then sum to 1, a `current` not in its stack becomes its first panel, an empty
/// panel id or one seen before (main tree depth first, then floats in order) is dropped, `closed`
/// entries that are empty, repeated or in a tree are dropped, a `maximized` not in the main tree
/// is cleared, floats with no panel are removed, and nodes with id 0 or a repeated id get fresh
/// ids (nextId stays above every id).
void normalizeDock(DockLayout& layout);

/// The node with that id in the main tree or a float; nullptr when there is none.
const DockNode* findDockNode(const DockLayout& layout, DockNodeId id);

/// Where a panel is: the float (an index into DockLayout::floats; nullopt: the main tree), its
/// stack's id and its tab index.
struct DockLocation {
    std::optional<std::size_t> floatIndex{};
    DockNodeId stack = 0;
    std::size_t index = 0;
};
std::optional<DockLocation> findDockPanel(const DockLayout& layout, std::string_view id);

// The operations. Each returns false and leaves the layout unchanged when it is refused, and
// leaves it normalised when it succeeds. panelState is never changed.

/// Takes the panel out of its tree (an emptied stack goes, a one-child split collapses) or out of
/// `closed`. False when it is in neither.
bool removeDockPanel(DockLayout& layout, std::string_view id);

/// Moves the panels (in order, `current`, else the first id, current) into one stack at `target`
/// (a node of the main tree or a float): Center inserts them into the target stack before its tab
/// `tabIndex` (an index among the stack's tabs as they are before the move, as
/// TabBar::insertionIndexAt gives it; npos or past the end: the end); a side places a new stack
/// beside the target node (a stack or a split): as a sibling before (Left/Top) or after
/// (Right/Bottom) it when its parent split has the matching orientation (Left/Right: Horizontal),
/// taking `fraction` of its weight, otherwise wrapping the target in a new split with the new
/// stack getting `fraction`. `fraction` is clamped to [0.05, 0.95] (NaN: 0.5). The panels are
/// first taken out of wherever they are (trees or `closed`); an id not yet in the layout is
/// added. Refused: no ids, an empty or repeated id, an unknown target, Center on a split, a target
/// (stack or split) holding only moved panels (its own stack), a result deeper than kMaxDockDepth.
bool dockPanelsAt(DockLayout& layout, std::span<const std::string> ids, DockNodeId target,
                  DockSide side, std::size_t tabIndex = static_cast<std::size_t>(-1),
                  float fraction = 0.5f, std::string_view current = {});
bool dockPanelAt(DockLayout& layout, std::string_view id, DockNodeId target, DockSide side,
                 std::size_t tabIndex = static_cast<std::size_t>(-1), float fraction = 0.5f);

/// Moves the panels into one stack in a new float (the front one) at `rect`. Refused: no ids, an
/// empty or repeated id.
bool floatDockPanels(DockLayout& layout, std::span<const std::string> ids, Rect rect,
                     bool osWindow = false, std::string_view current = {});
bool floatDockPanel(DockLayout& layout, std::string_view id, Rect rect, bool osWindow = false);

/// Docks float `floatIndex` at `target` and removes it: Center merges every panel of the float
/// (depth first) into the target stack at its end, the float's current panel (of its first stack)
/// becoming current; a side places the float's whole tree as dockPanelsAt places a new stack.
/// Refused: a bad index, an unknown target, a target inside that float, Center on a split, a
/// result deeper than kMaxDockDepth.
bool dockFloatAt(DockLayout& layout, std::size_t floatIndex, DockNodeId target, DockSide side,
                 float fraction = 0.5f);

/// @}

}  // namespace wb
