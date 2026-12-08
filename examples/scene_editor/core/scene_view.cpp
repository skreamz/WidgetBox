#include "core/scene_view.hpp"

#include <algorithm>
#include <format>
#include <memory>
#include <tuple>
#include <utility>

#include <widgetbox/context.hpp>
#include <widgetbox/painter.hpp>
#include <widgetbox/skin.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/transform.hpp>
#include <widgetbox/widgets.hpp>

namespace scene_editor {

namespace {

/// The texture every Image node shows, looked up through the Context's texture resolver.
constexpr std::string_view kImageTexture = "icon/star";

/// A Panel whose one child (the Canvas holding the node's children) covers its whole rectangle,
/// whatever padding the theme gives panels: children are placed against the panel's edges, as
/// placeNode places them.
class ScenePanel final : public wb::Panel {
public:
    void arrange(wb::Rect r) override {
        wb::Widget::arrange(r);
        for (const auto& c : children())
            if (c->visible()) c->arrangeCached(r);
    }
};

// The anchor point as fractions of the parent (as placeNode uses them).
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

// Canvas layout params that put a widget where placeNode puts the node. A Canvas places a child
// from anchors (fractions of its rect) plus offsets for each edge.
void applyPlacement(wb::Widget& w, const Node& n) {
    wb::LayoutParams& lp = w.layout();
    if (n.anchor == Anchor::Stretch) {
        // Inset by the offset on both sides of each axis. The preferred size only matters when
        // the insets cross (an empty rect, as placeNode gives).
        lp.anchors = {0, 0, 1, 1};
        lp.offsets = {n.offset.x, n.offset.y, -n.offset.x, -n.offset.y};
        lp.preferred = wb::Size{0, 0};
        return;
    }
    const wb::Vec2 f = fractions(n.anchor);
    const float left = n.offset.x - f.x * n.size.x, top = n.offset.y - f.y * n.size.y;
    lp.anchors = {f.x, f.y, f.x, f.y};
    lp.offsets = {left, top, left + n.size.x, top + n.size.y};
    lp.preferred = wb::Size{n.size.x, n.size.y};
}

// The rectangle of `n` inside `parent` with geometry `g` instead of its own.
wb::Rect placedWith(const Node& n, wb::Rect parent, Geometry g) {
    Node t;
    t.anchor = n.anchor;
    t.offset = g.offset;
    t.size = g.size;
    return placeNode(t, parent);
}

/// A scene widget that takes keyboard focus only in play mode: in edit mode Tab and spatial
/// navigation pass over it, without changing how it looks. The view rebuilds its widgets when
/// the mode changes, so the flag is fixed for the widget's life.
template <class W>
class SceneWidget final : public W {
public:
    template <class... A>
    explicit SceneWidget(bool play, A&&... args) : W(std::forward<A>(args)...), play_(play) {}
    bool focusable() const override { return play_ && W::focusable(); }

private:
    bool play_;
};

/// A Label whose text sits toward its anchor's column: centred for the anchors in the middle
/// column (Top, Center, Bottom), at the left otherwise. Its rectangle stays the node's.
class SceneLabel final : public wb::Label {
public:
    SceneLabel(std::string text, bool centred) : wb::Label(std::move(text)), centred_(centred) {}

protected:
    void paintContent(wb::Painter& p) override {
        const wb::Rect b = bounds();
        const float shift = centred_ ? std::max(0.f, (b.w - measure({b.w, b.h}).w) / 2) : 0.f;
        if (shift <= 0) {
            wb::Label::paintContent(p);
            return;
        }
        p.pushTransform(wb::Affine2::translation({shift, 0}));
        wb::Label::paintContent(p);
        p.popTransform();
    }

private:
    bool centred_;
};

/// The part of [from, to) that no interval of `cuts` covers, as segments.
template <class F>
void segmentsOutside(float from, float to, std::vector<std::pair<float, float>>& cuts, F&& draw) {
    std::ranges::sort(cuts);
    float at = from;
    for (const auto& [a, b] : cuts) {
        if (b <= at) continue;
        if (a >= to) break;
        if (a > at) draw(at, a);
        at = std::max(at, b);
    }
    if (at < to) draw(at, to);
}

bool effectivelyVisible(const Node& n) {
    for (const Node* p = &n; p; p = p->parent)
        if (!p->visible) return false;
    return true;
}

// The nodes of `ids` that are in the scene and have no ancestor among them: moving a parent
// already moves its children.
std::vector<Node*> topLevel(Scene& scene, const std::vector<NodeId>& ids) {
    std::vector<Node*> nodes;
    for (NodeId id : ids)
        if (Node* n = scene.find(id); n && n->parent) nodes.push_back(n);
    std::vector<Node*> out;
    for (Node* n : nodes) {
        bool nested = false;
        for (const Node* p = n->parent; p && !nested; p = p->parent)
            nested = std::ranges::find(nodes, p) != nodes.end();
        if (!nested) out.push_back(n);
    }
    return out;
}

wb::PlatformBackend::Cursor cursorFor(Handle h) {
    using C = wb::PlatformBackend::Cursor;
    switch (h) {
    case Handle::N:
    case Handle::S: return C::ResizeV;
    case Handle::E:
    case Handle::W: return C::ResizeH;
    case Handle::NW:
    case Handle::SE: return C::ResizeNWSE;
    case Handle::NE:
    case Handle::SW: return C::ResizeNESW;
    case Handle::None:
    case Handle::Move: break;
    }
    return C::Arrow;
}

wb::Color withAlpha(wb::Color c, std::uint8_t a) { return {c.r, c.g, c.b, a}; }

}  // namespace

SceneView::SceneView(Document& document) : doc_(document) {
    stage_ = &add<wb::Canvas>();
    stage_->setTheme(wb::themes::dark());
    changed_ = doc_.changed.connect([this] {
        // The owner cancels a drag before it edits the document (the Editor does, for every
        // command); an edit that arrives during one anyway ends it where it is, and the scene is
        // rebuilt from the document as it now is.
        dragging_ = false;
        dragItems_.clear();
        rebuild();
    });
    selectionChanged_ = doc_.selectionChanged.connect([this] { invalidatePaint(); });
    rebuild();
}

SceneView::~SceneView() = default;

void SceneView::setPlay(bool play) {
    if (play == play_) return;
    if (dragging_) cancelDrag();
    play_ = play;
    hoverHandle_ = Handle::None;
    // Focus inside the scene moves to the view, which edit mode keys go to.
    if (!play_ && window()) {
        for (const wb::Widget* f = window()->focusedWidget(); f; f = f->parent()) {
            if (f == stage_) {
                focus();
                break;
            }
        }
    }
    // The widgets are built for the mode (which of them take focus). Leaving play mode also puts
    // back what play changed (a slider dragged, a box ticked): they show the document again.
    rebuild();
    invalidatePaint();
}

void SceneView::setGrid(bool on) {
    grid_ = on;
    snap_ = on;
    invalidatePaint();
}

void SceneView::setGridVisible(bool on) {
    grid_ = on;
    invalidatePaint();
}

void SceneView::setSnap(bool on) { snap_ = on; }

void SceneView::setSceneTheme(std::shared_ptr<const wb::Theme> theme) { stage_->setTheme(std::move(theme)); }

void SceneView::rebuild() {
    std::vector<wb::Widget*> old;
    for (const auto& c : stage_->children()) old.push_back(c.get());
    for (wb::Widget* w : old) w->remove(wb::Transition::Immediate);
    widgets_.clear();
    images_.clear();
    build(*stage_, doc_.scene().root());
    texturePending_ = !images_.empty();
    invalidateLayout();
    invalidatePaint();
}

wb::Widget& SceneView::build(wb::Widget& parent, const Node& node) {
    wb::Widget* w = nullptr;
    switch (node.type) {
    case NodeType::Panel: {
        auto& panel = parent.add<ScenePanel>();
        auto& inner = panel.add<wb::Canvas>();
        for (const auto& c : node.children) build(inner, *c);
        w = &panel;
        break;
    }
    case NodeType::Label: {
        const bool middle = node.anchor == Anchor::Top || node.anchor == Anchor::Center || node.anchor == Anchor::Bottom;
        w = &parent.add<SceneLabel>(node.text, middle);
        break;
    }
    case NodeType::Button: w = &parent.add<SceneWidget<wb::Button>>(play_, node.text); break;
    case NodeType::Checkbox: w = &parent.add<SceneWidget<wb::Checkbox>>(play_, node.text, node.checked); break;
    case NodeType::Slider: w = &parent.add<SceneWidget<wb::Slider>>(play_, 0.f, 1.f, node.value); break;
    case NodeType::ProgressBar: w = &parent.add<wb::ProgressBar>().setValue(node.value); break;
    case NodeType::TextField: w = &parent.add<SceneWidget<wb::TextField>>(play_, node.text); break;
    case NodeType::Image: {
        // Shows nothing until the texture resolves (afterLayout); its size is the node's.
        auto& image = parent.add<wb::Image>(wb::TextureId::Invalid, wb::Size{node.size.x, node.size.y});
        images_.push_back(&image);
        w = &image;
        break;
    }
    }
    w->setTag(node.tag);
    w->setAccessibleName(node.name);
    w->setEnabled(node.enabled);
    w->setVisible(node.visible, wb::Transition::Immediate);
    applyPlacement(*w, node);
    connectActivity(*w, node);
    widgets_[node.id] = w;
    return *w;
}

void SceneView::connectActivity(wb::Widget& w, const Node& node) {
    const std::string name = node.name;
    const auto report = [this](std::string text) {
        if (play_) activity.emit(text);
    };
    switch (node.type) {
    case NodeType::Button:
        static_cast<wb::Button&>(w).clicked.connect(
            [report, name] { report(std::format("Button '{}' clicked", name)); });
        break;
    case NodeType::Checkbox:
        static_cast<wb::Checkbox&>(w).toggled.connect(
            [report, name](bool on) { report(std::format("Checkbox '{}' {}", name, on ? "on" : "off")); });
        break;
    case NodeType::Slider:
        static_cast<wb::Slider&>(w).changed.connect(
            [report, name](float v) { report(std::format("Slider '{}' {:.2f}", name, v)); });
        break;
    case NodeType::TextField: {
        // Reported once per commit: Enter, or focus leaving after an edit.
        auto& field = static_cast<wb::TextField&>(w);
        auto edited = std::make_shared<bool>(false);
        field.changed.connect([edited](const std::string&) { *edited = true; });
        field.submitted.connect([report, name, edited](const std::string& t) {
            *edited = false;
            report(std::format("TextField '{}' {}", name, t));
        });
        field.blurred.connect([report, name, edited, &field] {
            if (!*edited) return;
            *edited = false;
            report(std::format("TextField '{}' {}", name, field.text()));
        });
        break;
    }
    case NodeType::Panel:
    case NodeType::Label:
    case NodeType::ProgressBar:
    case NodeType::Image: break;
    }
}

void SceneView::place(NodeId id) {
    const Node* n = doc_.scene().find(id);
    const auto it = widgets_.find(id);
    if (!n || it == widgets_.end()) return;
    applyPlacement(*it->second, *n);
}

wb::Vec2 SceneView::designToView(wb::Vec2 p) const { return origin_ + p * scale_; }

wb::Rect SceneView::designToView(wb::Rect r) const {
    const wb::Vec2 a = designToView(wb::Vec2{r.x, r.y});
    return {a.x, a.y, r.w * scale_, r.h * scale_};
}

wb::Vec2 SceneView::viewToDesign(wb::Vec2 p) const { return (p - origin_) * (1 / scale_); }

wb::Widget* SceneView::widgetFor(NodeId id) const {
    const auto it = widgets_.find(id);
    return it == widgets_.end() ? nullptr : it->second;
}

void SceneView::arrange(wb::Rect r) {
    Widget::arrange(r);
    const float s = std::min(r.w / designRect.w, r.h / designRect.h);
    scale_ = s > 1e-4f ? s : 1e-4f;
    origin_ = {r.x + (r.w - designRect.w * scale_) / 2, r.y + (r.h - designRect.h * scale_) / 2};
    // The stage is laid out at the design size and drawn scaled: input reaches its widgets mapped
    // back through the same transform.
    stage_->setRenderTransform({.translate = origin_ - wb::Vec2{r.x, r.y}, .scale = {scale_, scale_}, .origin = {0, 0}});
    stage_->arrangeCached({r.x, r.y, designRect.w, designRect.h});
    if (texturePending_) requestAfterLayout();
}

void SceneView::afterLayout() {
    if (!texturePending_) return;
    texturePending_ = false;
    wb::Context* ctx = context();
    if (!ctx) return;
    const wb::TextureRef* ref = ctx->lookupTexture(ctx->textureName(kImageTexture));
    if (!ref) {
        const auto [name, resolved] = ctx->resolveTextureName(kImageTexture);
        if (resolved) ref = ctx->lookupTexture(name);
    }
    if (!ref) return;
    const wb::Rect reg = ref->region;
    const bool whole = reg.w <= 0 || reg.h <= 0 || ref->textureSize.w <= 0 || ref->textureSize.h <= 0;
    const wb::Rect uv = whole ? wb::Rect{0, 0, 1, 1}
                              : wb::Rect{reg.x / ref->textureSize.w, reg.y / ref->textureSize.h,
                                         reg.w / ref->textureSize.w, reg.h / ref->textureSize.h};
    const wb::Size natural = whole ? ref->textureSize : wb::Size{reg.w, reg.h};
    const float density = ref->density > 0 ? ref->density : 1;
    for (wb::Image* image : images_)
        image->setTexture(ref->texture, {natural.w / density, natural.h / density}, uv);
}

bool SceneView::claimsPointerAt(wb::Vec2, wb::PointerType) const { return !play_; }

wb::PlatformBackend::Cursor SceneView::cursor() const {
    if (play_) return wb::PlatformBackend::Cursor::Arrow;
    return cursorFor(dragging_ ? dragHandle_ : hoverHandle_);
}

bool SceneView::primaryHeld(const wb::Modifiers& m) const {
    const wb::Context* ctx = context();
    return ctx && ctx->appleModifiers() ? m.super : m.ctrl;
}

std::optional<wb::Rect> SceneView::handleRect() const {
    const auto& sel = doc_.selection();
    if (sel.size() != 1) return std::nullopt;
    const Node* n = doc_.scene().find(sel.front());
    // The root fills the design area and cannot be moved or resized: it has no handles.
    if (!n || !n->parent || !effectivelyVisible(*n)) return std::nullopt;
    return designToView(nodeRect(*n));
}

bool SceneView::handleEvent(const wb::Event& e) {
    if (play_) return false;
    if (const auto* p = std::get_if<wb::PointerEvent>(&e)) {
        switch (p->action) {
        case wb::PointerAction::Down:
            if (p->button == 0 && !dragging_) press(*p);
            return true;
        case wb::PointerAction::Move:
            if (dragging_) {
                dragTo(p->pos);
            } else {
                const auto r = handleRect();
                Handle h = r ? handleAt(*r, p->pos, kHandleSize) : Handle::None;
                if (h == Handle::Move) h = Handle::None;
                if (h != hoverHandle_) {
                    hoverHandle_ = h;
                    refreshCursor();
                }
            }
            return true;
        case wb::PointerAction::Up:
            if (dragging_) release();
            return true;
        case wb::PointerAction::Cancel:
            if (dragging_) cancelDrag();
            return true;
        case wb::PointerAction::Leave:
            hoverHandle_ = Handle::None;
            return false;
        }
        return false;
    }
    if (const auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down) {
        if (k->key == wb::Key::Escape && dragging_) {
            cancelDrag();
            return true;
        }
        if (dragging_ || doc_.selection().empty()) return false;
        const float step = k->mods.shift ? kGrid : 1;
        switch (k->key) {
        case wb::Key::Left: nudge({-step, 0}); return true;
        case wb::Key::Right: nudge({step, 0}); return true;
        case wb::Key::Up: nudge({0, -step}); return true;
        case wb::Key::Down: nudge({0, step}); return true;
        case wb::Key::Delete:
        case wb::Key::Backspace: doc_.remove(doc_.selection()); return true;
        default: return false;
        }
    }
    return false;
}

void SceneView::press(const wb::PointerEvent& e) {
    const bool primary = primaryHeld(e.mods);
    Handle handle = Handle::Move;
    std::vector<NodeId> ids;
    const auto hr = handleRect();
    const Handle onHandle = hr && !primary ? handleAt(*hr, e.pos, kHandleSize) : Handle::None;
    if (onHandle != Handle::None && onHandle != Handle::Move) {
        handle = onHandle;
        ids = doc_.selection();
    } else {
        const auto hit = nodeAt(doc_.scene(), viewToDesign(e.pos));
        std::vector<NodeId> sel = doc_.selection();
        if (primary) {
            // Primary toggles the node in the selection and starts no drag.
            if (!hit) return;
            if (const auto it = std::ranges::find(sel, *hit); it != sel.end()) sel.erase(it);
            else sel.push_back(*hit);
            doc_.select(std::move(sel));
            return;
        }
        if (!hit) {
            doc_.select({});
            return;
        }
        // A press on a selected node drags the whole selection; on another node, selects it.
        if (std::ranges::find(sel, *hit) == sel.end()) doc_.select({*hit});
        ids = doc_.selection();
    }
    dragItems_.clear();
    for (const Node* n : topLevel(doc_.scene(), ids)) dragItems_.push_back({n->id, {n->offset, n->size}});
    if (dragItems_.empty()) return;
    dragging_ = true;
    dragMoved_ = false;
    dragHandle_ = handle;
    dragStart_ = e.pos;
    refreshCursor();
}

void SceneView::dragTo(wb::Vec2 viewPoint) {
    const wb::Vec2 delta = (viewPoint - dragStart_) * (1 / scale_);
    if (!dragMoved_ && delta == wb::Vec2{}) return;
    dragMoved_ = true;
    // A move snaps one node (the first that can move) and shifts every node by the distance that
    // node went, so the selection keeps its spacing. A resize has one node.
    wb::Vec2 shift = delta;
    float grid = snap();
    if (dragHandle_ == Handle::Move && grid > 0) {
        for (const DragItem& item : dragItems_) {
            const Node* n = doc_.scene().find(item.id);
            if (!n || !n->parent || n->anchor == Anchor::Stretch) continue;
            const wb::Rect parent = nodeRect(*n->parent);
            const Geometry g = dragGeometry(*n, parent, item.start, Handle::Move, delta, grid);
            const wb::Rect from = placedWith(*n, parent, item.start), to = placedWith(*n, parent, g);
            shift = {to.x - from.x, to.y - from.y};
            break;
        }
        grid = 0;
    }
    // Applied to the nodes directly, without an undo entry: the release records the whole drag.
    for (const DragItem& item : dragItems_) {
        Node* n = doc_.scene().find(item.id);
        if (!n || !n->parent) continue;
        const Geometry g = dragGeometry(*n, nodeRect(*n->parent), item.start, dragHandle_, shift, grid);
        n->offset = g.offset;
        n->size = g.size;
        place(item.id);
    }
    invalidatePaint();
}

void SceneView::release() {
    std::vector<std::tuple<NodeId, wb::Vec2, wb::Vec2>> finals;
    for (const DragItem& item : dragItems_) {
        Node* n = doc_.scene().find(item.id);
        if (!n) continue;
        finals.emplace_back(item.id, n->offset, n->size);
        // Back to the start, so the entry records the start as its "before".
        n->offset = item.start.offset;
        n->size = item.start.size;
    }
    const bool moved = dragMoved_;
    dragging_ = false;
    dragItems_.clear();
    refreshCursor();
    if (moved) doc_.setGeometries(std::move(finals));
    invalidatePaint();
}

void SceneView::cancelDrag() {
    for (const DragItem& item : dragItems_) {
        Node* n = doc_.scene().find(item.id);
        if (!n) continue;
        n->offset = item.start.offset;
        n->size = item.start.size;
        place(item.id);
    }
    dragging_ = false;
    dragItems_.clear();
    refreshCursor();
    invalidatePaint();
}

void SceneView::nudge(wb::Vec2 by) {
    std::vector<std::tuple<NodeId, wb::Vec2, wb::Vec2>> geometry;
    // A Stretch node's offset is its inset, not a position: it does not move.
    for (const Node* n : topLevel(doc_.scene(), doc_.selection()))
        if (n->anchor != Anchor::Stretch) geometry.emplace_back(n->id, n->offset + by, n->size);
    doc_.setGeometries(std::move(geometry));
}

void SceneView::paintContent(wb::Painter& p) {
    // The letterbox around the design area.
    p.fillRect(bounds(), theme().tokens().palette.background);
}

void SceneView::paintOverChildren(wb::Painter& p) {
    if (play_) return;
    const auto& palette = theme().tokens().palette;
    const wb::Rect area = designToView(designRect);
    if (grid_) {
        // Every grid line while they are at least 4 units apart on screen, else every second,
        // fourth, ... line. Faint, and never across a control: the lines stop at every visible
        // node other than a Panel or a Label (whose boxes are mostly empty space), so the
        // widgets read clearly through the grid.
        float step = kGrid;
        while (step * scale_ < 4) step *= 2;
        const wb::Color line = withAlpha(palette.text, 12);
        std::vector<wb::Rect> controls;
        const auto collect = [&](const auto& self, const Node& n) -> void {
            if (!n.visible) return;
            if (n.parent && n.type != NodeType::Panel && n.type != NodeType::Label) controls.push_back(designToView(nodeRect(n)));
            for (const auto& c : n.children) self(self, *c);
        };
        collect(collect, doc_.scene().root());
        std::vector<std::pair<float, float>> cuts;
        for (float x = step; x < designRect.w; x += step) {
            const float vx = designToView(wb::Vec2{x, 0}).x;
            cuts.clear();
            for (const wb::Rect& r : controls)
                if (vx >= r.x && vx < r.x + r.w) cuts.emplace_back(r.y, r.y + r.h);
            segmentsOutside(area.y, area.y + area.h, cuts, [&](float a, float b) { p.fillRect({vx, a, 1, b - a}, line); });
        }
        for (float y = step; y < designRect.h; y += step) {
            const float vy = designToView(wb::Vec2{0, y}).y;
            cuts.clear();
            for (const wb::Rect& r : controls)
                if (vy >= r.y && vy < r.y + r.h) cuts.emplace_back(r.x, r.x + r.w);
            segmentsOutside(area.x, area.x + area.w, cuts, [&](float a, float b) { p.fillRect({a, vy, b - a, 1}, line); });
        }
    }
    for (NodeId id : doc_.selection()) {
        const Node* n = doc_.scene().find(id);
        if (!n || !effectivelyVisible(*n)) continue;
        p.strokeRoundedRect(designToView(nodeRect(*n)), 0, 1.5f, palette.primary);
    }
    if (const auto r = handleRect()) {
        const float h = kHandleSize / 2;
        const float xs[3] = {r->x, r->x + r->w / 2, r->x + r->w};
        const float ys[3] = {r->y, r->y + r->h / 2, r->y + r->h};
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                if (i == 1 && j == 1) continue;
                const wb::Rect sq{xs[i] - h, ys[j] - h, kHandleSize, kHandleSize};
                p.fillRect(sq, palette.primary);
                p.fillRect(sq.inset({1.5f, 1.5f, 1.5f, 1.5f}), palette.surface);
            }
        }
    }
}

}  // namespace scene_editor
