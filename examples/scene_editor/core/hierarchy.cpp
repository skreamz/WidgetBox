#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include <widgetbox/drag_drop.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/item_selection.hpp>

#include "core/panels.hpp"

namespace scene_editor {

/// The document's scene as a tree model: an item's key is its node's id, and the top level
/// holds the root alone. Nodes are looked up in the scene on every call, so the model never
/// holds a node pointer that a load could leave dangling; `reset` follows every document change.
class Hierarchy::Model final : public wb::TreeModel {
public:
    explicit Model(Document& doc) : doc_(doc) {}

    std::size_t childCount(wb::ItemKey parent) const override {
        if (parent == wb::kRootItem) return 1;
        const Node* n = doc_.scene().find(parent);
        return n ? n->children.size() : 0;
    }
    wb::ItemKey child(wb::ItemKey parent, std::size_t index) const override {
        if (parent == wb::kRootItem) return doc_.scene().root().id;
        const Node* n = doc_.scene().find(parent);
        return n && index < n->children.size() ? n->children[index]->id : wb::kRootItem;
    }
    std::string text(wb::ItemKey item, std::size_t) const override {
        const Node* n = doc_.scene().find(item);
        if (!n) return {};
        return n->name + "  (" + std::string(typeName(n->type)) + ")";
    }
    std::optional<bool> hasItem(wb::ItemKey key) const override {
        return key == wb::kRootItem || doc_.scene().find(key) != nullptr;
    }
    // A node's name is edited in place, as one undo entry; the root keeps its own.
    bool canEdit(wb::ItemKey item, std::size_t) const override {
        const Node* n = doc_.scene().find(item);
        return n && n->parent;
    }
    std::optional<std::string> commitEdit(wb::ItemKey item, std::size_t, std::string text) override {
        if (std::optional<std::string> problem = Document::nameProblem(text)) return problem;
        doc_.rename(item, std::move(text));
        return std::nullopt;
    }

private:
    Document& doc_;
};

/// The rows show "Play  (Button)"; an edit starts from the name alone.
class Hierarchy::Tree final : public wb::TreeView {
public:
    explicit Tree(Document& doc) : doc_(doc) {}

protected:
    std::string editText(wb::ItemKey item, std::size_t) const override {
        const Node* n = doc_.scene().find(item);
        return n ? n->name : std::string{};
    }

private:
    Document& doc_;
};

Hierarchy::Hierarchy(Document& document, wb::DockPanel& panel, wb::Menu& contextMenu)
    : doc_(document), model_(std::make_shared<Model>(document)) {
    tree_ = &panel.add<Tree>(document);
    tree_->setModel(model_);
    tree_->setSelectionMode(wb::SelectionMode::Multi);
    tree_->setAccessibleName("Hierarchy");
    tree_->setExpandOnDoubleClick(true);
    tree_->setDragEnabled(true).setDropEnabled(true);
    tree_->setEditable(true);
    tree_->setContextMenu(&contextMenu);
    tree_->layout().stretch = 1;
    tree_->setDropFilter([this](const wb::DragEvent& e, const wb::DropPosition& p) { return dropAction(e, p); });
    tree_->onDropped([this](const wb::DragEvent& e, const wb::DropPosition& p, wb::DropAction) { dropped(e, p); });
    tree_->onSelectionChanged([this] { treeSelectionChanged(); });
    changed_ = doc_.changed.connect([this] { sceneChanged(); });
    selectionChanged_ = doc_.selectionChanged.connect([this] { documentSelectionChanged(); });
    expandAll();
}

Hierarchy::~Hierarchy() = default;

void Hierarchy::expandAll() { tree_->expand(doc_.scene().root().id, true); }

void Hierarchy::setPlay(bool play) {
    play_ = play;
    tree_->setDragEnabled(!play);
    tree_->setEditable(!play);
}

void Hierarchy::rename() {
    const auto& selection = doc_.selection();
    if (play_ || selection.empty()) return;
    const std::optional<wb::ItemKey> current = tree_->current();
    const NodeId id =
        current && std::ranges::find(selection, *current) != selection.end() ? *current : selection.front();
    tree_->beginEdit(id);  // its row is shown: the selection's parents are open
}

void Hierarchy::commitPending() {
    if (!tree_->commitEditor()) tree_->cancelEditor();
}

void Hierarchy::sceneChanged() {
    // The whole tree is read again (the view keeps the expansion by key); the selection and the
    // current row, which a reset clears, are put back.
    const std::optional<wb::ItemKey> current = tree_->current();
    syncing_ = true;
    model_->reset.emit();
    tree_->expand(doc_.scene().root().id);
    if (current && doc_.scene().find(*current)) tree_->setCurrent(*current);
    syncing_ = false;
    documentSelectionChanged();
}

void Hierarchy::documentSelectionChanged() {
    if (syncing_) return;
    syncing_ = true;
    wb::ItemSelection selection;
    for (NodeId id : doc_.selection()) {
        selection.add(id, id);
        // Show the selected nodes: their parents expand.
        if (const Node* n = doc_.scene().find(id))
            for (const Node* p = n->parent; p; p = p->parent) tree_->expand(p->id);
    }
    if (!std::ranges::equal(tree_->selection().ranges(), selection.ranges())) tree_->setSelection(selection);
    // The current row moves to the selection (and into view) only when it is not part of it, so
    // a click or a Shift range in the tree keeps its anchor.
    const auto& sel = doc_.selection();
    const std::optional<wb::ItemKey> current = tree_->current();
    if (!sel.empty() && (!current || std::ranges::find(sel, *current) == sel.end())) {
        tree_->setCurrent(sel.front());
        for (std::size_t i = 0; i < tree_->count(); ++i)
            if (tree_->keyOfIndex(i) == sel.front()) tree_->scrollToIndex(i);
    }
    syncing_ = false;
}

void Hierarchy::treeSelectionChanged() {
    if (syncing_) return;
    std::vector<NodeId> ids;
    for (const wb::ItemSelection::Range& r : tree_->selection().ranges())
        for (wb::ItemKey k = r.first; k <= r.last && ids.size() < 100000; ++k) ids.push_back(k);
    // The document drops the root, which cannot be selected; the tree follows it.
    syncing_ = true;
    doc_.select(std::move(ids));
    syncing_ = false;
    documentSelectionChanged();
}

wb::DropAction Hierarchy::dropAction(const wb::DragEvent& e, const wb::DropPosition& p) const {
    if (play_) return wb::DropAction::Ignore;
    const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
    if (!items || items->view != tree_ || items->keys.empty()) return wb::DropAction::Ignore;
    const NodeId root = doc_.scene().root().id;
    if (std::ranges::find(items->keys, root) != items->keys.end()) return wb::DropAction::Ignore;
    // Nothing goes into a dragged node's own subtree (the tree refuses its shown rows too).
    const NodeId into = p.kind == wb::DropPosition::Kind::OnItem ? p.item : p.parent;
    for (const Node* a = doc_.scene().find(into); a; a = a->parent)
        if (std::ranges::find(items->keys, a->id) != items->keys.end()) return wb::DropAction::Ignore;
    if (p.kind == wb::DropPosition::Kind::OnItem) {
        // Only a Panel holds children.
        const Node* target = doc_.scene().find(p.item);
        return target && target->type == NodeType::Panel ? wb::DropAction::Move : wb::DropAction::Ignore;
    }
    // Nothing goes beside the root.
    return p.parent == wb::kRootItem ? wb::DropAction::Ignore : wb::DropAction::Move;
}

void Hierarchy::dropped(const wb::DragEvent& e, const wb::DropPosition& p) {
    const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
    if (!items) return;
    const bool onItem = p.kind == wb::DropPosition::Kind::OnItem;
    const NodeId parent = onItem ? p.item : p.parent;
    Node* target = doc_.scene().find(parent);
    if (!target) return;
    std::size_t index = onItem ? target->children.size() : p.index;
    // The dragged nodes that are not inside another dragged node, in the order they were shown.
    std::vector<NodeId> ids;
    for (wb::ItemKey k : items->keys) {
        const Node* n = doc_.scene().find(k);
        if (!n) continue;
        bool nested = false;
        for (const Node* a = n->parent; a && !nested; a = a->parent)
            nested = std::ranges::find(items->keys, a->id) != items->keys.end();
        if (!nested) ids.push_back(k);
    }
    if (ids.empty()) return;
    // One undo entry for the whole drop. Each node goes right after the one before it.
    auto macro = doc_.undo().macro("Move in Hierarchy");
    for (NodeId id : ids) {
        doc_.reparent(id, parent, index);
        const Node* moved = doc_.scene().find(id);
        if (moved && moved->parent == target) index = doc_.scene().indexOf(*moved) + 1;
    }
}

}  // namespace scene_editor
