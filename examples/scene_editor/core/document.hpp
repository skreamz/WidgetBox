#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <widgetbox/geometry.hpp>
#include <widgetbox/signal.hpp>
#include <widgetbox/undo.hpp>

#include "core/format.hpp"
#include "core/scene.hpp"

namespace scene_editor {

/// An open scene, its undo history and its selection.
///
/// Every edit below is one undo entry with a label and emits `changed` once. An edit that would
/// change nothing (unknown ids, a move to where the node already is) pushes nothing and emits
/// nothing. Undo and redo of any entry of undo(), including entries other code pushes (a
/// PropertyGrid given undo() with setUndoStack), first drop removed nodes from the selection
/// (emitting `selectionChanged` when that changed it) and then emit `changed`.
///
/// Nodes leave the scene only into an undo entry: a removed node, or an added node whose add was
/// undone, is kept alive by its entry and comes back as the same object, so pointers to it stay
/// valid until the entry is discarded (a new edit after undo, load(), or the stack's limit).
class Document {
public:
    Document();
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;
    ~Document();

    Scene& scene() { return scene_; }
    const Scene& scene() const { return scene_; }
    wb::UndoStack& undo() { return undo_; }

    /// The selected nodes, in the order they were selected; never the root.
    const std::vector<NodeId>& selection() const { return selection_; }
    /// Selects `ids`, dropping unknown ids, repeats and the root. Emits `selectionChanged` when the
    /// selection differs from before.
    void select(std::vector<NodeId> ids);

    /// Whether the history is away from the save point.
    bool modified() const;

    /// After every edit, undo and redo, load() and edited().
    wb::Signal<> changed;
    wb::Signal<> selectionChanged;

    /// Replaces the scene, clears the history and the selection and makes this the save point.
    void load(Scene scene);
    /// Makes the current point of the history the save point.
    void markSaved();

    /// Inserts `node` (and its subtree, all given fresh ids) as child `index` of `parent`, clamped
    /// to the end. Returns the node's id, or 0 when `parent` is unknown or `node` is null.
    NodeId add(NodeId parent, std::size_t index, std::unique_ptr<Node> node);
    /// Removes the nodes and their subtrees. Unknown ids, the root and nodes under another
    /// removed node are ignored.
    void remove(std::vector<NodeId> ids);
    void setGeometry(NodeId id, wb::Vec2 offset, wb::Vec2 size);
    /// Sets the offset and size of several nodes as one entry (a move of the selection).
    void setGeometries(std::vector<std::tuple<NodeId, wb::Vec2, wb::Vec2>> geometry);
    /// Moves `id` to child `index` of `newParent`, where `index` counts the new parent's children
    /// as they are before the move (a drop position) and is clamped to the end. Refuses (returns
    /// false) the root, unknown ids, a parent inside the node's own subtree, and a move that
    /// leaves the node where it is.
    bool reparent(NodeId id, NodeId newParent, std::size_t index);
    /// Why `name` cannot be a node's name, or nullopt when it can: it may not be empty or blank. Two
    /// nodes may share a name (duplicate() makes such nodes).
    static std::optional<std::string> nameProblem(std::string_view name);
    /// Gives a node another name. Refuses (returns false) an unknown id, the root, a name with a
    /// nameProblem, and the name the node already has.
    bool rename(NodeId id, std::string name);
    /// Copies the nodes (with their subtrees) next to each original, moved by +16,+16 (a Stretch
    /// node, whose offset is an inset, is not moved), and selects the copies. Ids are filtered as
    /// for remove(). Returns the copies' ids.
    std::vector<NodeId> duplicate(std::vector<NodeId> ids);
    /// The .wbscene fragment of the nodes (filtered as for remove()), for the clipboard.
    std::string copy(std::vector<NodeId> ids) const;
    /// Adds the nodes of a .wbscene fragment at the end of `parent` (the root when unknown), moved
    /// by +16,+16 as duplicate() moves them, and selects them. Text that is not a fragment changes
    /// nothing and returns the error.
    std::expected<std::vector<NodeId>, FormatError> paste(std::string_view text, NodeId parent);
    /// Called after an edit that pushed its own undo entry (the Inspector's PropertyGrid): emits
    /// `changed`. The label names the edit for the caller's records; nothing is pushed.
    void edited(std::string label);

private:
    class Command;
    class Insert;
    class Remove;
    class Geometry;
    class Move;
    class Rename;

    void push(std::unique_ptr<Command> command);
    /// Pushes an insertion and returns the ids of the nodes it inserted.
    std::vector<NodeId> pushInsert(std::unique_ptr<Insert> command);
    /// Prunes the selection, then emits `changed`.
    void notify();
    void historyChanged();
    /// Drops ids that are no longer in the scene from the selection.
    void prune();
    /// The nodes of `ids` that an edit acts on (see remove()).
    std::vector<Node*> topLevel(const std::vector<NodeId>& ids);

    Scene scene_;
    std::vector<NodeId> selection_;
    wb::UndoStack undo_;
    std::uint64_t revision_ = 0;
    bool loading_ = false;
    wb::ScopedConnection undoChanged_;
};

}  // namespace scene_editor
