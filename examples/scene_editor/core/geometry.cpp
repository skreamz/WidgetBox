#include "core/geometry.hpp"

#include <algorithm>
#include <cmath>

namespace scene_editor {

namespace {

struct Edges {
    bool left = false, top = false, right = false, bottom = false;
};

Edges edgesOf(Handle h) {
    switch (h) {
    case Handle::N: return {.top = true};
    case Handle::NE: return {.top = true, .right = true};
    case Handle::E: return {.right = true};
    case Handle::SE: return {.right = true, .bottom = true};
    case Handle::S: return {.bottom = true};
    case Handle::SW: return {.left = true, .bottom = true};
    case Handle::W: return {.left = true};
    case Handle::NW: return {.left = true, .top = true};
    case Handle::None:
    case Handle::Move: break;
    }
    return {};
}

float snapTo(float v, float grid) { return grid > 0 ? std::round(v / grid) * grid : v; }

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

// The rectangle of a node with this anchor and geometry inside `parent`.
wb::Rect placed(Anchor anchor, wb::Rect parent, Geometry g) {
    Node n;
    n.anchor = anchor;
    n.offset = g.offset;
    n.size = g.size;
    return placeNode(n, parent);
}

// A Stretch node's inset on one axis after its edges moved: [lo, hi] is the parent's span, a and
// b the node's edges. The edge that moved sets the inset; at least kMinNodeSize stays.
float stretchInset(float lo, float hi, float a, float b, bool lowMoved, bool highMoved, float start) {
    if (!lowMoved && !highMoved) return start;
    const float inset = lowMoved ? a - lo : hi - b;
    return std::min(inset, ((hi - lo) - kMinNodeSize) / 2);
}

std::optional<NodeId> topmost(const Node& n, wb::Vec2 p) {
    if (!n.visible) return std::nullopt;
    for (auto it = n.children.rbegin(); it != n.children.rend(); ++it)
        if (auto hit = topmost(**it, p)) return hit;
    if (n.parent && nodeRect(n).contains(p)) return n.id;
    return std::nullopt;
}

}  // namespace

Handle handleAt(wb::Rect r, wb::Vec2 p, float handleSize) {
    const float h = handleSize / 2;
    const auto near = [&](float px, float py) { return std::abs(p.x - px) <= h && std::abs(p.y - py) <= h; };
    const float x0 = r.x, x1 = r.x + r.w, xm = r.x + r.w / 2;
    const float y0 = r.y, y1 = r.y + r.h, ym = r.y + r.h / 2;
    if (near(x0, y0)) return Handle::NW;
    if (near(x1, y0)) return Handle::NE;
    if (near(x1, y1)) return Handle::SE;
    if (near(x0, y1)) return Handle::SW;
    if (near(xm, y0)) return Handle::N;
    if (near(x1, ym)) return Handle::E;
    if (near(xm, y1)) return Handle::S;
    if (near(x0, ym)) return Handle::W;
    if (r.contains(p)) return Handle::Move;
    return Handle::None;
}

Geometry dragGeometry(const Node& node, wb::Rect parent, Geometry start, Handle handle, wb::Vec2 delta,
                      float grid) {
    const wb::Rect r = placed(node.anchor, parent, start);
    float x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;

    if (handle == Handle::None) return start;
    if (handle == Handle::Move) {
        if (node.anchor == Anchor::Stretch) return start;
        if (delta.x != 0) x0 = snapTo(x0 + delta.x, grid);
        if (delta.y != 0) y0 = snapTo(y0 + delta.y, grid);
        x1 = x0 + r.w;
        y1 = y0 + r.h;
    } else {
        const Edges e = edgesOf(handle);
        // Snap first, then clamp against the fixed opposite edge, so the clamp always wins.
        if (e.left) x0 = std::min(snapTo(x0 + delta.x, grid), x1 - kMinNodeSize);
        if (e.right) x1 = std::max(snapTo(x1 + delta.x, grid), x0 + kMinNodeSize);
        if (e.top) y0 = std::min(snapTo(y0 + delta.y, grid), y1 - kMinNodeSize);
        if (e.bottom) y1 = std::max(snapTo(y1 + delta.y, grid), y0 + kMinNodeSize);
        if (node.anchor == Anchor::Stretch) {
            return {{stretchInset(parent.x, parent.x + parent.w, x0, x1, e.left, e.right, start.offset.x),
                     stretchInset(parent.y, parent.y + parent.h, y0, y1, e.top, e.bottom, start.offset.y)},
                    start.size};
        }
    }

    // Back into the anchor: placeNode puts the left edge at
    // parent.x + f.x * parent.w - f.x * w + offset.x.
    const wb::Vec2 size{x1 - x0, y1 - y0};
    const wb::Vec2 f = fractions(node.anchor);
    return {{x0 - (parent.x + f.x * parent.w - f.x * size.x), y0 - (parent.y + f.y * parent.h - f.y * size.y)},
            size};
}

std::optional<NodeId> nodeAt(const Scene& scene, wb::Vec2 designPoint) {
    return topmost(scene.root(), designPoint);
}

}  // namespace scene_editor
