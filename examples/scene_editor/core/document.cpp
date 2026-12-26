#include "core/document.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace scene_editor {

namespace {

bool contains(const std::vector<NodeId>& ids, NodeId id) { return std::ranges::find(ids, id) != ids.end(); }

/// Whether `node` is `ancestor` or inside its subtree.
bool within(const Node* node, const Node* ancestor) {
    for (; node; node = node->parent)
        if (node == ancestor) return true;
    return false;
}

/// The nodes of `ids` under `node` in document order, leaving out those inside another listed
/// node's subtree (they go, or are copied, with it). `node` itself is never listed.
template <class N>
void collectTop(N& node, const std::vector<NodeId>& ids, std::vector<N*>& out) {
    for (const auto& c : node.children) {
        if (contains(ids, c->id))
            out.push_back(c.get());
        else
            collectTop<N>(*c, ids, out);
    }
}

void clearIds(Node& node) {
    node.id = 0;
    for (auto& c : node.children) clearIds(*c);
}

}  // namespace

/// An entry that edits the document's scene. Commands find their nodes by id, so they never hold
/// a pointer into the scene; the nodes they take out of it they own.
class Document::Command : public wb::UndoCommand {
public:
    Command(Scene& scene, std::string label) : scene_(scene), label_(std::move(label)) {}
    std::string label() const override { return label_; }

protected:
    Scene& scene_;

private:
    std::string label_;
};

/// Inserts nodes, each at an index of a parent or right after a sibling. Undo takes them out
/// again in the reverse order and keeps them for the next redo.
class Document::Insert : public Command {
public:
    struct Item {
        NodeId parent = 0;
        std::size_t index = 0;
        NodeId after = 0;  ///< when not 0: insert right after this sibling (parent and index unused)
        std::unique_ptr<Node> node;
        NodeId id = 0;  ///< known after the first redo
    };

    Insert(Scene& scene, std::string label, std::vector<Item> items)
        : Command(scene, std::move(label)), items_(std::move(items)) {}

    void redo() override {
        for (Item& it : items_) {
            Node* parent;
            std::size_t index;
            if (it.after) {
                Node* sibling = scene_.find(it.after);
                parent = sibling->parent;
                index = scene_.indexOf(*sibling) + 1;
            } else {
                parent = scene_.find(it.parent);
                index = it.index;
            }
            it.id = scene_.insert(*parent, index, std::move(it.node)).id;
        }
    }
    void undo() override {
        for (auto it = items_.rbegin(); it != items_.rend(); ++it) it->node = scene_.take(*scene_.find(it->id));
    }

    std::vector<NodeId> ids() const {
        std::vector<NodeId> out;
        for (const Item& it : items_) out.push_back(it.id);
        return out;
    }

private:
    std::vector<Item> items_;
};

/// Takes nodes out of the scene and keeps them; undo puts the same objects back where they were.
class Document::Remove : public Command {
public:
    Remove(Scene& scene, std::vector<NodeId> ids) : Command(scene, "Delete"), ids_(std::move(ids)) {}

    void redo() override {
        taken_.clear();
        for (NodeId id : ids_) {
            Node& node = *scene_.find(id);
            const NodeId parent = node.parent->id;
            const std::size_t index = scene_.indexOf(node);
            taken_.push_back({parent, index, scene_.take(node)});
        }
    }
    void undo() override {
        for (auto it = taken_.rbegin(); it != taken_.rend(); ++it)
            scene_.insert(*scene_.find(it->parent), it->index, std::move(it->node));
        taken_.clear();
    }

private:
    struct Taken {
        NodeId parent;
        std::size_t index;
        std::unique_ptr<Node> node;
    };
    std::vector<NodeId> ids_;
    std::vector<Taken> taken_;
};

/// Sets the offset and size of nodes.
class Document::Geometry : public Command {
public:
    struct Item {
        NodeId id;
        wb::Vec2 offset[2], size[2];  ///< [0] before, [1] after
    };

    Geometry(Scene& scene, std::string label, std::vector<Item> items)
        : Command(scene, std::move(label)), items_(std::move(items)) {}

    void redo() override { apply(1); }
    void undo() override { apply(0); }

private:
    void apply(int which) {
        for (const Item& it : items_) {
            Node& n = *scene_.find(it.id);
            n.offset = it.offset[which];
            n.size = it.size[which];
        }
    }
    std::vector<Item> items_;
};

/// Moves a node to another place in the tree.
class Document::Move : public Command {
public:
    struct Place {
        NodeId parent;
        std::size_t index;  ///< among the parent's children once the node is taken out
    };

    Move(Scene& scene, NodeId id, Place from, Place to)
        : Command(scene, "Move in Hierarchy"), id_(id), from_(from), to_(to) {}

    void redo() override { moveTo(to_); }
    void undo() override { moveTo(from_); }

private:
    void moveTo(Place p) {
        std::unique_ptr<Node> node = scene_.take(*scene_.find(id_));
        scene_.insert(*scene_.find(p.parent), p.index, std::move(node));
    }
    NodeId id_;
    Place from_, to_;
};

/// Gives a node another name.
class Document::Rename : public Command {
public:
    Rename(Scene& scene, NodeId id, std::string name)
        : Command(scene, "Rename '" + scene.find(id)->name + "'"), id_(id), other_(std::move(name)) {}

    void redo() override { std::swap(scene_.find(id_)->name, other_); }
    void undo() override { redo(); }

private:
    NodeId id_;
    std::string other_;  ///< the name the node does not have now
};

Document::Document() {
    undoChanged_ = undo_.changed.connect([this] { historyChanged(); });
}

Document::~Document() = default;

void Document::select(std::vector<NodeId> ids) {
    std::vector<NodeId> kept;
    for (NodeId id : ids)
        if (id != scene_.root().id && scene_.find(id) && !contains(kept, id)) kept.push_back(id);
    if (kept == selection_) return;
    selection_ = std::move(kept);
    selectionChanged.emit();
}

bool Document::modified() const { return !undo_.isClean(); }

void Document::load(Scene scene) {
    {
        // The clear is announced by load() itself, once the new scene is in.
        struct Reset {
            bool& flag;
            ~Reset() { flag = false; }
        };
        loading_ = true;
        const Reset reset{loading_};
        undo_.clear();  // before the old scene goes: its entries may own nodes of it
    }
    revision_ = undo_.historyRevision();
    undo_.setClean();
    scene_ = std::move(scene);
    selection_.clear();
    selectionChanged.emit();
    changed.emit();
}

void Document::markSaved() { undo_.setClean(); }

void Document::push(std::unique_ptr<Command> command) {
    undo_.push(std::move(command));
    notify();
}

std::vector<NodeId> Document::pushInsert(std::unique_ptr<Insert> command) {
    Insert& insert = *command;
    undo_.push(std::move(command));
    std::vector<NodeId> ids = insert.ids();  // before any handler can touch the stack
    notify();
    return ids;
}

void Document::notify() {
    prune();
    changed.emit();
}

void Document::historyChanged() {
    // Pushes (this document's, emitted by push(), and the Inspector's, emitted by edited()) leave
    // the revision alone; undo, redo and clear move it.
    if (loading_ || undo_.historyRevision() == revision_) return;
    revision_ = undo_.historyRevision();
    notify();
}

void Document::prune() {
    const auto gone = std::ranges::remove_if(selection_, [this](NodeId id) { return !scene_.find(id); });
    if (gone.empty()) return;
    selection_.erase(gone.begin(), gone.end());
    selectionChanged.emit();
}

std::vector<Node*> Document::topLevel(const std::vector<NodeId>& ids) {
    std::vector<Node*> nodes;
    collectTop(scene_.root(), ids, nodes);
    return nodes;
}

NodeId Document::add(NodeId parent, std::size_t index, std::unique_ptr<Node> node) {
    if (!node || !scene_.find(parent)) return 0;
    clearIds(*node);
    const std::string label = "Add " + std::string(typeName(node->type));
    std::vector<Insert::Item> items;
    items.push_back({.parent = parent, .index = index, .node = std::move(node)});
    return pushInsert(std::make_unique<Insert>(scene_, label, std::move(items))).front();
}

void Document::remove(std::vector<NodeId> ids) {
    std::vector<NodeId> kept;
    for (const Node* n : topLevel(ids)) kept.push_back(n->id);
    if (kept.empty()) return;
    push(std::make_unique<Remove>(scene_, std::move(kept)));
}

void Document::setGeometry(NodeId id, wb::Vec2 offset, wb::Vec2 size) { setGeometries({{id, offset, size}}); }

void Document::setGeometries(std::vector<std::tuple<NodeId, wb::Vec2, wb::Vec2>> geometry) {
    std::vector<Geometry::Item> items;
    for (const auto& [id, offset, size] : geometry) {
        const Node* n = scene_.find(id);
        if (!n || (n->offset == offset && n->size == size)) continue;
        if (std::ranges::any_of(items, [&](const Geometry::Item& it) { return it.id == id; })) continue;
        items.push_back({id, {n->offset, offset}, {n->size, size}});
    }
    if (items.empty()) return;
    push(std::make_unique<Geometry>(scene_, "Change Geometry", std::move(items)));
}

bool Document::reparent(NodeId id, NodeId newParent, std::size_t index) {
    Node* node = scene_.find(id);
    Node* parent = scene_.find(newParent);
    if (!node || !parent || !node->parent || within(parent, node)) return false;
    const Move::Place from{node->parent->id, scene_.indexOf(*node)};
    index = std::min(index, parent->children.size());
    // The index counts the children before the move; once the node is out, those after it shift.
    if (parent == node->parent && index > from.index) --index;
    if (parent == node->parent && index == from.index) return false;
    push(std::make_unique<Move>(scene_, id, from, Move::Place{newParent, index}));
    return true;
}

std::optional<std::string> Document::nameProblem(std::string_view name) {
    if (name.find_first_not_of(' ') == std::string_view::npos) return "A name cannot be empty";
    return std::nullopt;
}

bool Document::rename(NodeId id, std::string name) {
    const Node* node = scene_.find(id);
    if (!node || !node->parent || node->name == name || nameProblem(name)) return false;
    push(std::make_unique<Rename>(scene_, id, std::move(name)));
    return true;
}

std::vector<NodeId> Document::duplicate(std::vector<NodeId> ids) {
    std::vector<Insert::Item> items;
    for (const Node* n : topLevel(ids)) {
        std::unique_ptr<Node> copy = scene_.clone(*n);
        // A Stretch node's offset is its inset: moving it would shrink the copy.
        if (copy->anchor != Anchor::Stretch) copy->offset = copy->offset + wb::Vec2{16, 16};
        items.push_back({.after = n->id, .node = std::move(copy)});
    }
    if (items.empty()) return {};
    std::vector<NodeId> copies = pushInsert(std::make_unique<Insert>(scene_, "Duplicate", std::move(items)));
    select(copies);
    return copies;
}

std::string Document::copy(std::vector<NodeId> ids) const {
    std::vector<const Node*> nodes;
    collectTop(scene_.root(), ids, nodes);
    return writeNodes(nodes);
}

std::expected<std::vector<NodeId>, FormatError> Document::paste(std::string_view text, NodeId parent) {
    auto nodes = readNodes(text);
    if (!nodes) return std::unexpected(std::move(nodes.error()));
    if (nodes->empty()) return std::vector<NodeId>{};
    if (!scene_.find(parent)) parent = scene_.root().id;
    std::vector<Insert::Item> items;
    for (auto& n : *nodes) {
        // Moved as a duplicate is, so a paste does not hide the nodes it was copied from.
        if (n->anchor != Anchor::Stretch) n->offset = n->offset + wb::Vec2{16, 16};
        items.push_back({.parent = parent, .index = std::numeric_limits<std::size_t>::max(), .node = std::move(n)});
    }
    std::vector<NodeId> pasted = pushInsert(std::make_unique<Insert>(scene_, "Paste", std::move(items)));
    select(pasted);
    return pasted;
}

void Document::edited(std::string /*label*/) { changed.emit(); }

}  // namespace scene_editor
