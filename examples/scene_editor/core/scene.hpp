#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <widgetbox/geometry.hpp>

namespace scene_editor {

/// The kinds of widget a scene node stands for.
enum class NodeType { Panel, Label, Button, Checkbox, Slider, ProgressBar, TextField, Image };

/// The WidgetBox type name of a node type, such as "Button".
std::string_view typeName(NodeType type);
/// The node type with that WidgetBox type name, or nothing.
std::optional<NodeType> parseType(std::string_view name);

/// Where a node sits in its parent. The preset anchors pin the node's own point at the same
/// fraction of itself to that fraction of the parent; Stretch fills the parent.
enum class Anchor { TopLeft, Top, TopRight, Left, Center, Right, BottomLeft, Bottom, BottomRight, Stretch };

/// A preset anchor's point as fractions of a rectangle's width and height: {0, 0} top-left,
/// {0.5, 1} bottom middle. Stretch has no point: {0, 0}.
wb::Vec2 anchorFractions(Anchor anchor);
/// The file-format name of an anchor, such as "top-left".
std::string_view anchorName(Anchor anchor);
/// The anchor with that file-format name, or nothing.
std::optional<Anchor> parseAnchor(std::string_view name);

using NodeId = std::uint64_t;

/// One widget of a scene. Nodes are heap-allocated and never move while they are alive, so an
/// address stays valid until the node is destroyed.
struct Node {
    NodeId id = 0;
    NodeType type = NodeType::Panel;
    std::string name;
    Anchor anchor = Anchor::TopLeft;
    wb::Vec2 offset{};
    wb::Vec2 size{160, 40};
    std::string text;
    float value = 0.5f;
    bool checked = false;
    bool enabled = true;
    bool visible = true;
    std::string tag;
    Node* parent = nullptr;
    std::vector<std::unique_ptr<Node>> children;
};

/// A tree of nodes under a root Panel named "Screen" that stretches over the design area.
///
/// A Label anchored in the middle column (Top, Center, Bottom) shows its text centred in the
/// editor's canvases; wb::Label has no text alignment, so a game that builds the scene with plain
/// wb::Label widgets shows that text left-aligned.
class Scene {
public:
    Scene();
    Scene(Scene&&) noexcept = default;
    Scene& operator=(Scene&&) noexcept = default;
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    Node& root() { return *root_; }
    const Node& root() const { return *root_; }
    /// The node with that id, or null.
    Node* find(NodeId id);
    /// An id no node of this scene has had.
    NodeId newId();
    /// Inserts `node` as child `index` of `parent` (clamped to the end), gives every node of its
    /// subtree that has id 0 a fresh id, and returns it.
    Node& insert(Node& parent, std::size_t index, std::unique_ptr<Node> node);
    /// Detaches `node` and its subtree and returns it. The root cannot be taken: null.
    std::unique_ptr<Node> take(Node& node);
    /// The position of `node` among its parent's children (0 for the root).
    std::size_t indexOf(const Node& node) const;
    /// A deep copy of `node` with fresh ids and no parent.
    std::unique_ptr<Node> clone(const Node& node);

private:
    void assignIds(Node& node);

    std::unique_ptr<Node> root_;
    NodeId nextId_ = 1;
};

/// The size of the design area the root fills, in layout units.
inline constexpr wb::Rect designRect{0, 0, 1280, 720};

/// The rectangle of `node` inside `parent`: the node's anchor point sits at the same point of
/// the parent, moved by the offset. Stretch fills the parent inset by the offset (x left and
/// right, y top and bottom) and ignores the size.
wb::Rect placeNode(const Node& node, wb::Rect parent);
/// The rectangle of `node` in design space (the root is designRect).
wb::Rect nodeRect(const Node& node);

/// A game main menu that uses several anchors.
Scene sampleScene();

}  // namespace scene_editor
