#include "core/scene.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace scene_editor {

namespace {

constexpr std::array<std::pair<NodeType, std::string_view>, 8> kTypes{{
    {NodeType::Panel, "Panel"},
    {NodeType::Label, "Label"},
    {NodeType::Button, "Button"},
    {NodeType::Checkbox, "Checkbox"},
    {NodeType::Slider, "Slider"},
    {NodeType::ProgressBar, "ProgressBar"},
    {NodeType::TextField, "TextField"},
    {NodeType::Image, "Image"},
}};

constexpr std::array<std::pair<Anchor, std::string_view>, 10> kAnchors{{
    {Anchor::TopLeft, "top-left"},
    {Anchor::Top, "top"},
    {Anchor::TopRight, "top-right"},
    {Anchor::Left, "left"},
    {Anchor::Center, "center"},
    {Anchor::Right, "right"},
    {Anchor::BottomLeft, "bottom-left"},
    {Anchor::Bottom, "bottom"},
    {Anchor::BottomRight, "bottom-right"},
    {Anchor::Stretch, "stretch"},
}};

// The anchor point as fractions of the parent, for the preset anchors.
wb::Vec2 fractions(Anchor a) {
    switch (a) {
    case Anchor::TopLeft: return {0, 0};
    case Anchor::Top: return {0.5f, 0};
    case Anchor::TopRight: return {1, 0};
    case Anchor::Left: return {0, 0.5f};
    case Anchor::Center: return {0.5f, 0.5f};
    case Anchor::Right: return {1, 0.5f};
    case Anchor::BottomLeft: return {0, 1};
    case Anchor::Bottom: return {0.5f, 1};
    case Anchor::BottomRight: return {1, 1};
    case Anchor::Stretch: break;
    }
    return {0, 0};
}

}  // namespace

std::string_view typeName(NodeType type) {
    for (const auto& [t, n] : kTypes)
        if (t == type) return n;
    return "Panel";
}

std::optional<NodeType> parseType(std::string_view name) {
    for (const auto& [t, n] : kTypes)
        if (n == name) return t;
    return std::nullopt;
}

std::string_view anchorName(Anchor anchor) {
    for (const auto& [a, n] : kAnchors)
        if (a == anchor) return n;
    return "top-left";
}

std::optional<Anchor> parseAnchor(std::string_view name) {
    for (const auto& [a, n] : kAnchors)
        if (n == name) return a;
    return std::nullopt;
}

Scene::Scene() : root_(std::make_unique<Node>()) {
    root_->id = newId();
    root_->type = NodeType::Panel;
    root_->name = "Screen";
    root_->anchor = Anchor::Stretch;
}

Node* Scene::find(NodeId id) {
    if (!root_ || id == 0) return nullptr;
    std::vector<Node*> stack{root_.get()};
    while (!stack.empty()) {
        Node* n = stack.back();
        stack.pop_back();
        if (n->id == id) return n;
        for (auto& c : n->children) stack.push_back(c.get());
    }
    return nullptr;
}

NodeId Scene::newId() { return nextId_++; }

void Scene::assignIds(Node& node) {
    if (node.id == 0) node.id = newId();
    for (auto& c : node.children) assignIds(*c);
}

Node& Scene::insert(Node& parent, std::size_t index, std::unique_ptr<Node> node) {
    Node& ref = *node;
    ref.parent = &parent;
    assignIds(ref);
    index = std::min(index, parent.children.size());
    parent.children.insert(parent.children.begin() + static_cast<std::ptrdiff_t>(index), std::move(node));
    return ref;
}

std::unique_ptr<Node> Scene::take(Node& node) {
    if (!node.parent) return nullptr;
    auto& siblings = node.parent->children;
    const auto it = std::ranges::find_if(siblings, [&](const auto& c) { return c.get() == &node; });
    if (it == siblings.end()) return nullptr;
    std::unique_ptr<Node> out = std::move(*it);
    siblings.erase(it);
    out->parent = nullptr;
    return out;
}

std::size_t Scene::indexOf(const Node& node) const {
    if (!node.parent) return 0;
    const auto& siblings = node.parent->children;
    const auto it = std::ranges::find_if(siblings, [&](const auto& c) { return c.get() == &node; });
    return static_cast<std::size_t>(it - siblings.begin());
}

std::unique_ptr<Node> Scene::clone(const Node& node) {
    auto copy = std::make_unique<Node>();
    copy->id = newId();
    copy->type = node.type;
    copy->name = node.name;
    copy->anchor = node.anchor;
    copy->offset = node.offset;
    copy->size = node.size;
    copy->text = node.text;
    copy->value = node.value;
    copy->checked = node.checked;
    copy->enabled = node.enabled;
    copy->visible = node.visible;
    copy->tag = node.tag;
    for (const auto& c : node.children) {
        auto cc = clone(*c);
        cc->parent = copy.get();
        copy->children.push_back(std::move(cc));
    }
    return copy;
}

wb::Rect placeNode(const Node& node, wb::Rect parent) {
    if (node.anchor == Anchor::Stretch)
        return parent.inset({node.offset.x, node.offset.y, node.offset.x, node.offset.y});
    const wb::Vec2 f = fractions(node.anchor);
    return {parent.x + f.x * parent.w - f.x * node.size.x + node.offset.x,
            parent.y + f.y * parent.h - f.y * node.size.y + node.offset.y, node.size.x, node.size.y};
}

wb::Rect nodeRect(const Node& node) {
    return placeNode(node, node.parent ? nodeRect(*node.parent) : designRect);
}

namespace {

Node& add(Scene& scene, Node& parent, NodeType type, std::string name, Anchor anchor, wb::Vec2 offset,
          wb::Vec2 size) {
    auto n = std::make_unique<Node>();
    n->type = type;
    n->name = std::move(name);
    n->anchor = anchor;
    n->offset = offset;
    n->size = size;
    return scene.insert(parent, parent.children.size(), std::move(n));
}

}  // namespace

Scene sampleScene() {
    Scene s;
    Node& root = s.root();
    // The title block, centred at the top: a Top-anchored Label centres its text.
    Node& title = add(s, root, NodeType::Label, "Title", Anchor::Top, {0, 64}, {760, 80});
    title.text = "STARFALL";
    title.tag = "title";
    Node& icon = add(s, root, NodeType::Image, "Icon", Anchor::TopLeft, {24, 24}, {64, 64});
    icon.tag = "logo";
    // The main menu in the middle of the screen.
    Node& menu = add(s, root, NodeType::Panel, "Menu", Anchor::Center, {0, 56}, {320, 248});
    Node& play = add(s, menu, NodeType::Button, "Play", Anchor::Top, {0, 24}, {240, 48});
    play.text = "Play";
    play.tag = "primary";
    add(s, menu, NodeType::Button, "Options", Anchor::Top, {0, 92}, {240, 48}).text = "Options";
    Node& quit = add(s, menu, NodeType::Button, "Quit", Anchor::Top, {0, 160}, {240, 48});
    quit.text = "Quit";
    quit.tag = "danger";
    Node& tagline = add(s, root, NodeType::Label, "Tagline", Anchor::Top, {0, 144}, {760, 32});
    tagline.text = "A journey past the last light";
    tagline.tag = "subtitle";
    // The player's name in the top-right corner, under its caption.
    add(s, root, NodeType::Label, "NameCaption", Anchor::TopRight, {-32, 28}, {240, 24}).text = "Player name";
    Node& name = add(s, root, NodeType::TextField, "PlayerName", Anchor::TopRight, {-32, 56}, {240, 36});
    name.text = "Player 1";
    // The quick settings in the bottom-left corner.
    add(s, root, NodeType::Label, "VolumeCaption", Anchor::BottomLeft, {32, -128}, {240, 24}).text = "Volume";
    Node& vol = add(s, root, NodeType::Slider, "Volume", Anchor::BottomLeft, {32, -100}, {240, 24});
    vol.value = 0.8f;
    Node& full = add(s, root, NodeType::Checkbox, "Fullscreen", Anchor::BottomLeft, {32, -56}, {240, 28});
    full.text = "Fullscreen";
    full.checked = true;
    // What is loading, centred at the bottom edge.
    add(s, root, NodeType::Label, "LoadingCaption", Anchor::Bottom, {0, -48}, {400, 24}).text = "Loading the galaxy...";
    Node& load = add(s, root, NodeType::ProgressBar, "Loading", Anchor::Bottom, {0, -24}, {400, 16});
    load.value = 0.35f;
    return s;
}

}  // namespace scene_editor
