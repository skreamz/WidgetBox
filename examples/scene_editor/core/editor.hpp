#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <widgetbox/command.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/geometry.hpp>
#include <widgetbox/signal.hpp>
#include <widgetbox/theme.hpp>
#include <widgetbox/undo.hpp>

#include "core/document.hpp"
#include "core/scene.hpp"

namespace wb {
class DockSpace;
class FileSystem;
class Label;
class ListView;
class PropertyGrid;
class TextEdit;
class TreeView;
}  // namespace wb

namespace scene_editor {

class Hierarchy;
class Inspector;
class Palette;
class SceneView;
class SkinPanel;

/// Which canvases the Canvas panel shows: the scene in the plain dark theme, in the skin, or
/// both side by side (the editor starts with Both).
enum class Look { Plain, Skinned, Both };

struct EditorOptions {
    /// The file system Open... and Save As... browse. The scenes themselves are read and written
    /// as native files.
    std::shared_ptr<wb::FileSystem> files;
    /// The skin theme the skinned canvas shows and the Skin panel edits (and saves).
    std::string skinPath;
    /// File > Quit, once unsaved changes are confirmed; the window's close handler runs the same
    /// question (the editor sets it, and clears it when destroyed). Without it Quit is disabled
    /// and the window's close is left to its owner.
    std::function<void()> quit;
};

/// The scene editor: a game-screen designer whose design surface is the scene built as live
/// widgets.
///
/// It fills the window's root with a menu bar (File, Edit, View, Look), a toolbar of the same
/// commands, a DockSpace and a status line, and sets the Context's theme to
/// themes::editorDark(). The panels:
/// - Palette: the eight node types. Drag one onto a canvas to add it centred at the drop point,
///   inside the topmost Panel there (or the root); double-click (or Enter) adds it centred in
///   the selected Panel, else in the root.
/// - Hierarchy: the scene's tree, its selection the document's (both ways). Drag rows to
///   reorder them or drop them on a Panel to move them into it. F2 edits the selected node's
///   name in its row.
/// - Canvas: one SceneView per look (the plain one in themes::dark() with the skin's title and
///   subtitle text sizes, the skinned one in the skin), sharing the document and its selection.
/// - Inspector: a PropertyGrid of the selected nodes, with the fields their type uses; with
///   several selected, an edit writes them all. Each edit is one entry of the document's undo
///   history.
/// - Skin: the skin file's source. 0.3 s after the last edit it is parsed again: a theme that
///   parses replaces the skinned canvas's theme; one that does not keeps the last good theme and
///   lists its diagnostics, with their lines, in the Console. Primary+S in it saves the file.
/// - Console: what the editor did, every load, save, paste and skin problem with its line, and
///   what the user did to the scene in Play mode.
///
/// The window's title is "<file or Untitled>[*] — WidgetBox Scene Editor", the star while the
/// scene has unsaved changes. New and Open... ask before discarding them; Quit, and closing the
/// window when EditorOptions::quit is set, also ask about unsaved skin edits. Every file command
/// first commits text typed in the Inspector, and every command first cancels a canvas drag in
/// progress.
///
/// The Context's texture resolver must answer the skin's names (SkinArt) before the editor is
/// built. The window must outlive the editor.
class Editor {
public:
    Editor(wb::Window& window, EditorOptions options);
    ~Editor();
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;

    Document& document() { return doc_; }
    wb::Window& window() { return window_; }

    /// Replaces the scene with an empty screen, without asking (File > New asks first).
    void newScene();
    /// Reads a .wbscene file and makes it the scene. A file that cannot be read, or is not a
    /// scene, changes nothing: false, and the Console names the problem and its line.
    bool openFile(std::string path);
    /// Writes the scene to `path`, which becomes the document's file. False (and a Console line)
    /// when it cannot be written.
    bool saveFile(std::string path);
    /// The scene's file, empty until it is opened or saved.
    const std::string& path() const { return path_; }

    void setLook(Look look);
    Look look() const { return look_; }
    /// Play mode: the canvases' widgets take input as in a game and report it to the Console;
    /// the Palette, the Hierarchy's drags, the Inspector and the edit commands (undo and redo
    /// too) are off.
    void setPlay(bool play);
    bool play() const { return play_; }

    /// Replaces the Skin panel's text and parses it at once. True when it parsed and the skinned
    /// canvas now shows it; false keeps the last good theme (the diagnostics go to the Console).
    bool setSkinSource(std::string text);
    /// The theme the skinned canvas shows: the last skin source that parsed.
    const std::shared_ptr<const wb::Theme>& skinTheme() const;

    /// Appends a line to the Console.
    void log(std::string_view line);
    /// Everything the Console holds, one line per message.
    const std::string& consoleText() const { return console_; }

    std::string title() const;
    /// After every change of title() (also set as the window's title).
    wb::Signal<std::string> titleChanged;

    /// Adds a node of `type` with its defaults, centred on `designPoint` inside the topmost
    /// visible Panel there (or the root), and selects it. Its id, or 0 in Play mode.
    NodeId addNodeAt(NodeType type, wb::Vec2 designPoint);
    /// Adds a node of `type` centred in the selected Panel (the first selected node that is one),
    /// else in the root, and selects it. Its id, or 0 in Play mode.
    NodeId addNode(NodeType type);

    /// The parts, for the tour and tests.
    ///@{
    wb::Command& command(std::string_view id) const;
    wb::DockSpace& dockSpace() const { return *dock_; }
    SceneView& plainView() const { return *plainView_; }
    SceneView& skinnedView() const { return *skinnedView_; }
    wb::ListView& palette() const;
    wb::TreeView& hierarchy() const;
    wb::PropertyGrid& inspector() const;
    wb::TextEdit& skinEditor() const;
    wb::TextEdit& consoleView() const { return *consoleView_; }
    ///@}

private:
    /// Registers a command of this editor (removed with it); `keys` as Shortcut::parse reads them.
    wb::Command& addCommand(std::string id, std::string label, std::string_view keys = {});
    void buildCommands();
    void buildChrome();
    void refreshTitle();
    /// File > Quit, also the window's close: asks about an unsaved scene or skin, then quits.
    void quit();
    /// Runs `then` now, or after the user agreed to discard the scene's unsaved changes (and
    /// the skin's, with `skinToo`). The Inspector's uncommitted text counts. Does nothing while
    /// the question is already open.
    void confirmDiscard(std::string action, bool skinToo, std::function<void()> then);
    /// Ends any canvas drag in progress, putting its nodes back.
    void cancelDrags();
    void showFileDialog(bool save);
    /// The Panel new nodes go into without a drop point: the first selected Panel, else the root.
    Node& targetPanel();
    NodeId insertCentred(NodeType type, Node& parent, wb::Vec2 designPoint);
    void copySelection();
    void paste();
    void setClipboard(std::string text);
    std::string clipboard();
    void refreshCommands();
    /// Takes what is being typed into the scene: a name in the Hierarchy, a value in the Inspector.
    void commitPending();
    /// Loads `scene` as the document (the Inspector lets go of the old nodes first).
    void loadScene(Scene scene);

    wb::Window& window_;
    wb::Context& ctx_;
    EditorOptions options_;
    Document doc_;
    std::string path_;
    std::string console_;
    std::string clipboard_;  ///< without a platform clipboard (headless)
    std::string folder_;     ///< where the file dialogs start
    Look look_ = Look::Both;
    bool play_ = false;
    bool asking_ = false;  ///< a discard question is open
    std::string lastTitle_;

    std::vector<std::string> commandIds_;
    std::vector<wb::Widget*> overlays_;  ///< the menus, removed with the editor
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);  ///< for dialog callbacks
    wb::UndoBinding undoBinding_;

    wb::Widget* page_ = nullptr;
    wb::DockSpace* dock_ = nullptr;
    SceneView* plainView_ = nullptr;
    SceneView* skinnedView_ = nullptr;
    wb::Widget* plainPane_ = nullptr;
    wb::Widget* skinnedPane_ = nullptr;
    wb::TextEdit* consoleView_ = nullptr;
    wb::Label* status_ = nullptr;
    wb::Label* modeLabel_ = nullptr;

    std::unique_ptr<Palette> palette_;
    std::unique_ptr<Hierarchy> hierarchy_;
    std::unique_ptr<Inspector> inspector_;
    std::unique_ptr<SkinPanel> skin_;

    wb::ScopedConnection changed_, selectionChanged_, clean_;
};

/// A scripted walk through the editor along the user's paths (input events and commands): a
/// Button dragged from the Palette onto the canvas, moved, undone and redone, its text set in
/// the Inspector, the looks, Play mode and a click, a broken and a fixed skin, and a save, New
/// and open that round-trip the file (written in `tmpDir`). Prints each step to stdout and each
/// failed check to stderr, and what a user could not do (a TestDriverError, which ends the tour);
/// 0 when every check passed.
int runTour(Editor& editor, std::string tmpDir);

}  // namespace scene_editor
