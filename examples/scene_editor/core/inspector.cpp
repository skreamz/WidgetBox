#include <algorithm>
#include <cstdint>
#include <format>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <widgetbox/property.hpp>
#include <widgetbox/property_class.hpp>
#include <widgetbox/text_field.hpp>

#include "core/geometry.hpp"
#include "core/panels.hpp"

namespace scene_editor {

namespace {

constexpr Anchor kAnchors[] = {Anchor::TopLeft,    Anchor::Top,    Anchor::TopRight,    Anchor::Left,
                               Anchor::Center,     Anchor::Right,  Anchor::BottomLeft,  Anchor::Bottom,
                               Anchor::BottomRight, Anchor::Stretch};

std::vector<wb::EnumItem> anchorItems() {
    std::vector<wb::EnumItem> items;
    for (Anchor a : kAnchors) items.push_back({std::string(anchorName(a)), static_cast<std::int64_t>(a)});
    return items;
}

// The anchor's point as fractions of the parent, as placeNode uses it.
wb::Vec2 fractions(Anchor a) {
    const auto i = static_cast<int>(a);
    return {static_cast<float>(i % 3) * 0.5f, static_cast<float>(i / 3) * 0.5f};
}

/// Sets the node's anchor and moves its offset so that it stays where it is in its parent. A
/// Stretch node (or a node becoming one) keeps its offset: its insets have no fixed rectangle.
void setAnchor(Node& n, Anchor anchor) {
    if (anchor == n.anchor) return;
    if (!n.parent || anchor == Anchor::Stretch || n.anchor == Anchor::Stretch) {
        n.anchor = anchor;
        return;
    }
    const wb::Rect r = nodeRect(n), parent = nodeRect(*n.parent);
    const wb::Vec2 f = fractions(anchor);
    n.anchor = anchor;
    n.offset = {r.x - parent.x - f.x * (parent.w - r.w), r.y - parent.y - f.y * (parent.h - r.h)};
}

bool usesText(NodeType t) {
    return t == NodeType::Label || t == NodeType::Button || t == NodeType::Checkbox || t == NodeType::TextField;
}
bool usesValue(NodeType t) { return t == NodeType::Slider || t == NodeType::ProgressBar; }

}  // namespace

/// One PropertyClass per node type, and one with the fields every type has (for a selection of
/// several types). Every setter calls `written`.
struct Inspector::Classes {
    std::map<NodeType, wb::PropertyClass<Node>> byType;
    wb::PropertyClass<Node> common;

    explicit Classes(const std::function<void()>& written) {
        constexpr NodeType all[] = {NodeType::Panel,  NodeType::Label,       NodeType::Button,    NodeType::Checkbox,
                                    NodeType::Slider, NodeType::ProgressBar, NodeType::TextField, NodeType::Image};
        for (NodeType t : all) byType.emplace(t, build(t, written));
        common = build(std::nullopt, written);
    }

    static wb::PropertyClass<Node> build(std::optional<NodeType> type, const std::function<void()>& written) {
        // A setter that writes `member` from the value and tells the editor.
        auto setter = [written]<class M>(M Node::*member) {
            return [written, member](Node& n, const wb::PropertyValue& v) {
                if constexpr (std::is_same_v<M, std::string>) n.*member = std::get<std::string>(v);
                else if constexpr (std::is_same_v<M, bool>) n.*member = std::get<bool>(v);
                else if constexpr (std::is_same_v<M, float>) n.*member = static_cast<float>(std::get<double>(v));
                else {
                    const wb::PropertyVector& p = std::get<wb::PropertyVector>(v);
                    n.*member = wb::Vec2{static_cast<float>(p.v[0]), static_cast<float>(p.v[1])};
                }
                written();
            };
        };
        auto vec = [](wb::Vec2 v) { return wb::PropertyValue(wb::PropertyVector{{v.x, v.y, 0, 0}, 2}); };

        wb::PropertyClass<Node> c;
        c.property("name", wb::PropertyType::String, [](const Node& n) { return wb::PropertyValue(n.name); },
                   setter(&Node::name), {.category = "Node", .tooltip = "The node's name in the scene file (F2)"});
        c.property("type", wb::PropertyType::String,
                   [](const Node& n) { return wb::PropertyValue(std::string(typeName(n.type))); }, {},
                   {.category = "Node"});
        c.property(
            "anchor", wb::PropertyType::Enum,
            [](const Node& n) { return wb::PropertyValue(static_cast<std::int64_t>(n.anchor)); },
            [written](Node& n, const wb::PropertyValue& v) {
                setAnchor(n, static_cast<Anchor>(std::get<std::int64_t>(v)));
                written();
            },
            {.category = "Layout",
             .tooltip = "The point of the parent the node is placed from; the node stays where it is",
             .enumItems = anchorItems()});
        c.property("offset", wb::PropertyType::Vector, [vec](const Node& n) { return vec(n.offset); },
                   setter(&Node::offset),
                   {.category = "Layout",
                    .tooltip = "From the anchor point; for Stretch, the inset on each side",
                    .decimals = 0});
        c.property("size", wb::PropertyType::Vector, [vec](const Node& n) { return vec(n.size); }, setter(&Node::size),
                   {.category = "Layout",
                    .tooltip = "Unused by Stretch, which fills its parent",
                    .minimum = kMinNodeSize,
                    .decimals = 0,
                    .componentLabels = {"W", "H", "", ""}});
        if (type && usesText(*type))
            c.property("text", wb::PropertyType::String, [](const Node& n) { return wb::PropertyValue(n.text); },
                       setter(&Node::text), {.category = "Content"});
        if (type && usesValue(*type))
            c.property("value", wb::PropertyType::Float,
                       [](const Node& n) { return wb::PropertyValue(static_cast<double>(n.value)); },
                       setter(&Node::value),
                       {.category = "Content", .minimum = 0, .maximum = 1, .step = 0.05, .decimals = 2});
        if (type == NodeType::Checkbox)
            c.property("checked", wb::PropertyType::Bool, [](const Node& n) { return wb::PropertyValue(n.checked); },
                       setter(&Node::checked), {.category = "Content"});
        c.property("enabled", wb::PropertyType::Bool, [](const Node& n) { return wb::PropertyValue(n.enabled); },
                   setter(&Node::enabled), {.category = "State"});
        c.property("visible", wb::PropertyType::Bool, [](const Node& n) { return wb::PropertyValue(n.visible); },
                   setter(&Node::visible), {.category = "State"});
        wb::PropertyMeta tagMeta{.category = "State", .tooltip = "The widget's style tag: the theme's Type.tag rules"};
        if (type == NodeType::Button) tagMeta.suggestions = {"", "primary", "danger"};
        c.property("tag", wb::PropertyType::String, [](const Node& n) { return wb::PropertyValue(n.tag); },
                   setter(&Node::tag), std::move(tagMeta));
        return c;
    }
};

Inspector::Inspector(Document& document, wb::DockPanel& panel, std::function<void()> written)
    : doc_(document), classes_(std::make_unique<Classes>(written)) {
    auto& body = panel.add<wb::Column>();
    body.setSpacing(6).setPadding({6, 6, 6, 6});
    body.layout().stretch = 1;
    heading_ = &body.add<wb::Label>("");
    heading_->setWrap(true);
    grid_ = &body.add<wb::PropertyGrid>();
    grid_->setAccessibleName("Inspector");
    grid_->setUndoStack(&doc_.undo());
    grid_->layout().stretch = 1;
    // A committed edit pushed its own undo entry; the document tells everyone else.
    grid_->onEditEnded([this](const wb::PropertyEdit& e, bool committed) {
        if (committed) doc_.edited(e.label);
    });
    changed_ = doc_.changed.connect([this] { rebind(); });
    selectionChanged_ = doc_.selectionChanged.connect([this] { rebind(); });
    rebind();
}

Inspector::~Inspector() = default;

void Inspector::rebind() {
    if (releasing_) return;
    std::vector<Node*> nodes;
    std::vector<NodeType> types;
    for (NodeId id : doc_.selection())
        if (Node* n = doc_.scene().find(id)) {
            nodes.push_back(n);
            if (std::ranges::find(types, n->type) == types.end()) types.push_back(n->type);
        }
    if (nodes.size() == 1)
        heading_->setText(std::format("{} '{}'", typeName(nodes.front()->type), nodes.front()->name));
    else if (nodes.empty())
        heading_->setText("Nothing selected: click a node on the canvas or in the Hierarchy");
    else
        heading_->setText(std::format("{} nodes selected: an edit changes them all", nodes.size()));
    if (nodes == bound_ && types == boundTypes_ && !nodes.empty()) {
        grid_->refresh();
        return;
    }
    // With nothing selected only the hint shows: no rows of empty values.
    grid_->setVisible(!nodes.empty(), wb::Transition::Immediate);
    if (nodes.empty()) {
        bound_.clear();
        boundTypes_.clear();
        grid_->setProperties({});
        return;
    }
    const wb::PropertyClass<Node>& cls = types.size() == 1 ? classes_->byType.at(types.front()) : classes_->common;
    bound_ = nodes;
    boundTypes_ = types;
    grid_->setProperties(cls.bind(std::move(nodes)));
}

void Inspector::release() {
    // Committing an edit in progress emits the document's `changed`: the grid stays empty.
    releasing_ = true;
    bound_.clear();
    boundTypes_.clear();
    grid_->setProperties({});
    grid_->setVisible(false, wb::Transition::Immediate);
    releasing_ = false;
}

void Inspector::setPlay(bool play) { grid_->setReadOnly(play); }

void Inspector::commitPending() {
    // A text field commits what it holds when it loses focus; the grid runs that commit, and any
    // edit still open, before it lays its rows out again.
    if (wb::Window* w = grid_->window()) {
        for (const wb::Widget* f = w->focusedWidget(); f; f = f->parent()) {
            if (f == grid_) {
                w->clearFocus();
                break;
            }
        }
    }
    grid_->rebuild();
}

bool Inspector::focusName() {
    if (bound_.empty()) return false;
    wb::PropertyRow* row = grid_->rowFor({"name"});
    if (!row || !row->editor()) return false;
    wb::TextField* field = dynamic_cast<wb::TextField*>(row->editor());
    if (!field) {
        for (const auto& c : row->editor()->children())
            if ((field = dynamic_cast<wb::TextField*>(c.get()))) break;
    }
    if (!field) return false;
    field->focus();
    field->selectAll();
    return true;
}

}  // namespace scene_editor
