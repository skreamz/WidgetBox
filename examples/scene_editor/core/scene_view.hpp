#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <widgetbox/layout.hpp>
#include <widgetbox/signal.hpp>
#include <widgetbox/theme.hpp>
#include <widgetbox/widget.hpp>

#include "core/document.hpp"
#include "core/geometry.hpp"

namespace wb {
class Image;
}

namespace scene_editor {

/// The design surface: a Document's scene built as live widgets.
///
/// The scene's 1280x720 design area is scaled uniformly to fit the view, centred, with the rest
/// of the view as a letterbox. Each node becomes its widget (a Panel holds a Canvas for its
/// children), placed by anchors and offsets so that it lands exactly where placeNode puts it, with
/// the node's text, value, check state, tag, enabled and visible applied. A Label anchored in the
/// middle column (Top, Center, Bottom) centres its text in its rectangle. Image nodes show the
/// texture named "icon/star" through the Context's texture resolver, or nothing without one. The
/// widgets are rebuilt whenever the document changes.
///
/// Edit mode (the default): the view takes every pointer event over it, and Tab and spatial
/// navigation pass over the scene widgets, so no scene widget reacts. A press selects the topmost
/// node under it (with Primary, Ctrl or Cmd, it adds or removes that node instead), and dragging
/// moves the selection; with exactly one node selected, dragging one of its handles resizes it.
/// A move of several nodes snaps the first and shifts the rest by the same distance, keeping
/// their spacing. A drag shows live and becomes one undo entry at the release; Escape during it
/// (or cancelDrag()) puts everything back. With the view focused, the arrow keys move the
/// selection by one unit (with Shift, by kGrid units, snapping or not), and Delete or Backspace
/// removes it. The view paints the grid (faintly, and not across the controls: every node but
/// Panels and Labels), the selection outline and the handles over the scene in its own (editor)
/// theme.
///
/// Play mode: the scene widgets take input and focus as they would in a game, and `activity`
/// reports what the user did to them (a TextField once per commit: Enter, or focus leaving after
/// an edit). The document is not edited in play mode. Switching mode rebuilds the scene from the
/// document; entering edit mode moves focus held inside the scene to the view.
///
/// The document must outlive the view.
class SceneView : public wb::Widget {
public:
    /// The side of a resize handle, in layout units on screen at any view scale.
    static constexpr float kHandleSize = 8;
    /// The grid's spacing in design units.
    static constexpr float kGrid = 8;

    explicit SceneView(Document& document);
    ~SceneView() override;

    Document& document() { return doc_; }

    /// Switches between play mode (true) and edit mode. An unfinished drag is cancelled.
    void setPlay(bool play);
    bool play() const { return play_; }

    /// Shows the grid and snaps drags to it. On by default.
    void setGrid(bool on);
    bool grid() const { return grid_ && snap_; }
    /// Shows or hides the grid alone.
    void setGridVisible(bool on);
    bool gridVisible() const { return grid_; }
    /// Snaps drags to the grid, whether it shows or not.
    void setSnap(bool on);
    bool snapping() const { return snap_; }

    /// The theme of the scene's widgets (themes::dark() by default). The selection overlay and
    /// the letterbox keep the view's own theme.
    void setSceneTheme(std::shared_ptr<const wb::Theme> theme);

    /// Rebuilds the scene widgets from the document.
    void rebuild();

    /// Whether a move or resize drag is in progress (the pointer is held).
    bool dragging() const { return dragging_; }
    /// Ends a drag in progress without an undo entry, putting the nodes back where it started
    /// (as Escape does). Does nothing without one.
    void cancelDrag();

    /// View units per design unit, as last laid out.
    float viewScale() const { return scale_; }
    /// Converts between design space and this view's frame, as last laid out.
    ///@{
    wb::Vec2 designToView(wb::Vec2 p) const;
    wb::Rect designToView(wb::Rect r) const;
    wb::Vec2 viewToDesign(wb::Vec2 p) const;
    ///@}

    /// The widget built for a node, or null.
    wb::Widget* widgetFor(NodeId id) const;

    /// What the user did in play mode, such as "Button 'Play' clicked" or "Slider 'Volume' 0.62".
    wb::Signal<std::string> activity;

    std::string_view typeName() const override { return "SceneView"; }
    void arrange(wb::Rect r) override;
    bool handleEvent(const wb::Event& e) override;
    bool focusable() const override { return !play_; }
    wb::Role role() const override { return wb::Role::Panel; }
    bool claimsPointerAt(wb::Vec2 p, wb::PointerType type) const override;
    wb::PlatformBackend::Cursor cursor() const override;

protected:
    void paintContent(wb::Painter& p) override;
    void paintOverChildren(wb::Painter& p) override;
    bool clipsChildren() const override { return true; }
    void afterLayout() override;

private:
    struct DragItem {
        NodeId id;
        Geometry start;
    };

    wb::Widget& build(wb::Widget& parent, const Node& node);
    void connectActivity(wb::Widget& w, const Node& node);
    /// Copies a node's offset and size into its widget's layout.
    void place(NodeId id);
    void press(const wb::PointerEvent& e);
    void dragTo(wb::Vec2 viewPoint);
    void release();
    void nudge(wb::Vec2 by);
    bool primaryHeld(const wb::Modifiers& m) const;
    /// The single selected node's rectangle in the view, when exactly one visible node is selected.
    std::optional<wb::Rect> handleRect() const;
    float snap() const { return snap_ ? kGrid : 0; }

    Document& doc_;
    wb::Canvas* stage_ = nullptr;
    std::unordered_map<NodeId, wb::Widget*> widgets_;
    std::vector<wb::Image*> images_;
    bool texturePending_ = false;
    bool play_ = false;
    bool grid_ = true;
    bool snap_ = true;
    float scale_ = 1;
    wb::Vec2 origin_{};  ///< where the design area's top-left is, in the view's frame

    bool dragging_ = false;
    bool dragMoved_ = false;
    Handle dragHandle_ = Handle::None;
    Handle hoverHandle_ = Handle::None;  ///< for the cursor
    wb::Vec2 dragStart_{};  ///< the press, in the view's frame
    std::vector<DragItem> dragItems_;

    wb::ScopedConnection changed_, selectionChanged_;
};

}  // namespace scene_editor
