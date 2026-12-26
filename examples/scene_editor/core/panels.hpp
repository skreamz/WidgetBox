#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <widgetbox/context.hpp>
#include <widgetbox/dock.hpp>
#include <widgetbox/list_view.hpp>
#include <widgetbox/menu.hpp>
#include <widgetbox/property_grid.hpp>
#include <widgetbox/text_edit.hpp>
#include <widgetbox/theme.hpp>
#include <widgetbox/timer.hpp>
#include <widgetbox/tree_view.hpp>
#include <widgetbox/widgets.hpp>

#include "core/document.hpp"
#include "core/editor.hpp"
#include "core/scene_view.hpp"

// The editor's panels. Each one builds its content into a DockPanel and keeps itself in step
// with the document; the Editor owns them and wires them to its commands.

namespace scene_editor {

/// The drag format a Palette row carries: the node type's name ("Button").
inline constexpr std::string_view kNodeTypeFormat = "scene-editor/node-type";

/// The eight node types as a list. A row dragged onto a SceneView that accepts drops
/// (acceptDrops) adds that node at the drop point; a double click or Enter adds it centred in
/// the selected Panel.
class Palette {
public:
    Palette(Editor& editor, wb::DockPanel& panel);

    wb::ListView& list() { return *list_; }
    /// Makes `view` take Palette rows: a drop adds the node there (not in Play mode).
    void acceptDrops(SceneView& view);
    /// Off in Play mode.
    void setEnabled(bool on);

private:
    Editor& editor_;
    wb::ListView* list_ = nullptr;
};

/// The scene's tree in a TreeView whose item keys are node ids. Rebuilt on every document
/// change, keeping what was expanded; its selection is the document's, both ways. Rows drag to
/// reorder or, dropped on a Panel, to move into it (Document::reparent), and F2 edits a name.
class Hierarchy {
public:
    Hierarchy(Document& document, wb::DockPanel& panel, wb::Menu& contextMenu);
    ~Hierarchy();

    wb::TreeView& tree() { return *tree_; }
    /// Expands every Panel (after a load).
    void expandAll();
    /// Drags and renames are off in Play mode.
    void setPlay(bool play);
    /// Edits the name of the current node, if it is selected, else of the first selected one, in
    /// its row (Document::rename; a refused name keeps the editor open and shows why).
    void rename();
    /// Takes a name still being typed, as Enter does; one that is refused is dropped.
    void commitPending();

private:
    class Model;
    class Tree;

    void sceneChanged();
    void documentSelectionChanged();
    void treeSelectionChanged();
    wb::DropAction dropAction(const wb::DragEvent& e, const wb::DropPosition& pos) const;
    void dropped(const wb::DragEvent& e, const wb::DropPosition& pos);

    Document& doc_;
    std::shared_ptr<Model> model_;
    wb::TreeView* tree_ = nullptr;
    bool syncing_ = false;
    bool play_ = false;
    wb::ScopedConnection changed_, selectionChanged_;
};

/// A PropertyGrid of the selected nodes: the fields their type uses (with several types, the
/// fields they share). Each committed edit is one entry of the document's undo history.
class Inspector {
public:
    /// `written` runs after the grid writes a node (live, also while a value is scrubbed).
    Inspector(Document& document, wb::DockPanel& panel, std::function<void()> written);
    ~Inspector();

    wb::PropertyGrid& grid() { return *grid_; }
    /// Shows the selection's properties: re-reads the values when the same nodes are shown,
    /// else binds the grid to the new ones.
    void rebind();
    /// Lets go of the nodes (before the document loads another scene, which frees them). An edit
    /// in progress is committed to them first.
    void release();
    /// Read-only in Play mode.
    void setPlay(bool play);
    /// Commits what the grid holds uncommitted (text typed in a field, an edit in progress) to the
    /// nodes, as one undo entry. A focused field loses the keyboard.
    void commitPending();

private:
    struct Classes;

    Document& doc_;
    wb::PropertyGrid* grid_ = nullptr;
    wb::Label* heading_ = nullptr;
    std::unique_ptr<Classes> classes_;
    std::vector<Node*> bound_;
    std::vector<NodeType> boundTypes_;
    bool releasing_ = false;
    wb::ScopedConnection changed_, selectionChanged_;
};

/// The skin theme's source in a TextEdit, parsed again 0.3 s after the last edit. A source that
/// parses becomes the theme (given to `apply`); one that does not keeps the last good theme and
/// writes its diagnostics to the log. Primary+S with focus in the panel saves the file; its
/// Reload asks before discarding unsaved edits.
class SkinPanel {
public:
    SkinPanel(wb::Context& ctx, wb::DockPanel& panel, std::string path,
              std::function<void(std::shared_ptr<const wb::Theme>)> apply, std::function<void(std::string)> log);
    ~SkinPanel();

    wb::TextEdit& edit() { return *edit_; }
    const std::shared_ptr<const wb::Theme>& theme() const { return theme_; }
    /// Reads the file into the panel and parses it, without asking.
    bool reload();
    /// Whether the text differs from the file as last read or saved.
    bool modified() const;
    /// Replaces the text and parses it at once.
    bool setSource(std::string text);
    /// Writes the text to the file.
    bool save();

private:
    bool parse(bool announce);
    void markSaved(std::string text);
    void refreshTitle();

    wb::Context& ctx_;
    wb::DockPanel& panel_;
    std::string path_;
    std::function<void(std::shared_ptr<const wb::Theme>)> apply_;
    std::function<void(std::string)> log_;
    std::shared_ptr<const wb::Theme> theme_;
    // The text as last loaded or saved, with '\n' breaks like the editor's text() (a CRLF file's
    // '\r' dropped), and the line ending save() writes: the loaded file's.
    std::string saved_;
    wb::LineEnding fileEnding_ = wb::LineEnding::Lf;
    wb::TextEdit* edit_ = nullptr;
    wb::Label* state_ = nullptr;
    wb::Command* saveCmd_ = nullptr;
    wb::Timer timer_{ctx_};  ///< the reparse debounce; after everything parse() touches
    bool asking_ = false;  ///< the reload question is open
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);  ///< for the dialog's callback
};

}  // namespace scene_editor
