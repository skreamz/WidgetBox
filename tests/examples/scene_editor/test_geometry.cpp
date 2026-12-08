#include <algorithm>
#include <array>
#include <optional>

#include <doctest/doctest.h>

#include "core/geometry.hpp"
#include "core/scene.hpp"

using namespace scene_editor;

namespace {

void checkRect(wb::Rect a, wb::Rect b) {
    CHECK(a.x == doctest::Approx(b.x));
    CHECK(a.y == doctest::Approx(b.y));
    CHECK(a.w == doctest::Approx(b.w));
    CHECK(a.h == doctest::Approx(b.h));
}

Node node(Anchor anchor, wb::Vec2 offset, wb::Vec2 size) {
    Node n;
    n.type = NodeType::Button;
    n.anchor = anchor;
    n.offset = offset;
    n.size = size;
    return n;
}

// The rectangle `n` gets inside `parent` with geometry `g`.
wb::Rect placed(const Node& n, wb::Rect parent, Geometry g) {
    Node t;
    t.anchor = n.anchor;
    t.offset = g.offset;
    t.size = g.size;
    return placeNode(t, parent);
}

struct Edges {
    bool left, top, right, bottom;
};

Edges movedEdges(Handle h) {
    switch (h) {
    case Handle::N: return {false, true, false, false};
    case Handle::NE: return {false, true, true, false};
    case Handle::E: return {false, false, true, false};
    case Handle::SE: return {false, false, true, true};
    case Handle::S: return {false, false, false, true};
    case Handle::SW: return {true, false, false, true};
    case Handle::W: return {true, false, false, false};
    case Handle::NW: return {true, true, false, false};
    default: return {false, false, false, false};
    }
}

// The rectangle a resize should give: the handle's edges moved by delta, the opposite edges
// fixed, at least 8 wide and high.
wb::Rect expectedResize(wb::Rect r, Handle h, wb::Vec2 d) {
    float x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    const Edges e = movedEdges(h);
    if (e.left) x0 = std::min(x0 + d.x, x1 - 8);
    if (e.right) x1 = std::max(x1 + d.x, x0 + 8);
    if (e.top) y0 = std::min(y0 + d.y, y1 - 8);
    if (e.bottom) y1 = std::max(y1 + d.y, y0 + 8);
    return {x0, y0, x1 - x0, y1 - y0};
}

constexpr std::array kResizeHandles{Handle::N, Handle::NE, Handle::E, Handle::SE,
                                    Handle::S, Handle::SW, Handle::W, Handle::NW};

}  // namespace

TEST_CASE("handleAt finds the eight handles, the body and the outside") {
    const wb::Rect r{100, 100, 200, 100};
    CHECK(handleAt(r, {100, 100}, 8) == Handle::NW);
    CHECK(handleAt(r, {200, 100}, 8) == Handle::N);
    CHECK(handleAt(r, {300, 100}, 8) == Handle::NE);
    CHECK(handleAt(r, {300, 150}, 8) == Handle::E);
    CHECK(handleAt(r, {300, 200}, 8) == Handle::SE);
    CHECK(handleAt(r, {200, 200}, 8) == Handle::S);
    CHECK(handleAt(r, {100, 200}, 8) == Handle::SW);
    CHECK(handleAt(r, {100, 150}, 8) == Handle::W);
    CHECK(handleAt(r, {150, 130}, 8) == Handle::Move);
    CHECK(handleAt(r, {50, 50}, 8) == Handle::None);
    // The squares reach half the handle size out of the rectangle and in.
    CHECK(handleAt(r, {97, 97}, 8) == Handle::NW);
    CHECK(handleAt(r, {303, 153}, 8) == Handle::E);
    CHECK(handleAt(r, {305, 150}, 8) == Handle::None);
    CHECK(handleAt(r, {110, 110}, 8) == Handle::Move);
}

TEST_CASE("dragGeometry Move moves the rectangle and snaps its moved left and top edges to the grid") {
    const Node n = node(Anchor::TopLeft, {10, 10}, {100, 50});
    const Geometry start{n.offset, n.size};
    const Geometry free = dragGeometry(n, designRect, start, Handle::Move, {13, 3}, 0);
    CHECK(free.offset == wb::Vec2{23, 13});
    CHECK(free.size == wb::Vec2{100, 50});
    const Geometry snapped = dragGeometry(n, designRect, start, Handle::Move, {13, 3}, 8);
    CHECK(snapped.offset == wb::Vec2{24, 16});
    CHECK(snapped.size == wb::Vec2{100, 50});

    // A Center node moved sideways: its left edge lands on the grid; its top edge, which did not
    // move, stays off it.
    const Node c = node(Anchor::Center, {0, 0}, {100, 50});
    const Geometry g = dragGeometry(c, designRect, {c.offset, c.size}, Handle::Move, {3, 0}, 8);
    checkRect(placed(c, designRect, g), {592, 335, 100, 50});
}

TEST_CASE("dragGeometry resize snaps only the moved edges") {
    const Node n = node(Anchor::TopLeft, {10, 10}, {100, 50});
    const Geometry g = dragGeometry(n, designRect, {n.offset, n.size}, Handle::E, {3, 0}, 8);
    CHECK(g.offset == wb::Vec2{10, 10});
    CHECK(g.size == wb::Vec2{102, 50});
    const Geometry nw = dragGeometry(n, designRect, {n.offset, n.size}, Handle::NW, {1, 1}, 8);
    checkRect(placed(n, designRect, nw), {8, 8, 102, 52});
}

TEST_CASE("dragGeometry resizes from every handle with the opposite edge fixed, for point anchors") {
    const wb::Rect parent{40, 30, 800, 500};
    constexpr std::array kAnchors{Anchor::TopLeft, Anchor::Center, Anchor::BottomRight, Anchor::Top,
                                  Anchor::Left};
    constexpr std::array<wb::Vec2, 5> kDeltas{{{30, 20}, {-30, -20}, {1000, 1000}, {-1000, -1000}, {-95, 47}}};
    for (Anchor a : kAnchors) {
        const Node n = node(a, {12, -7}, {100, 50});
        const wb::Rect before = placeNode(n, parent);
        for (Handle h : kResizeHandles) {
            for (wb::Vec2 d : kDeltas) {
                CAPTURE(anchorName(a));
                CAPTURE(static_cast<int>(h));
                CAPTURE(d.x);
                CAPTURE(d.y);
                const Geometry g = dragGeometry(n, parent, {n.offset, n.size}, h, d, 0);
                checkRect(placed(n, parent, g), expectedResize(before, h, d));
            }
        }
    }
}

TEST_CASE("dragging the W handle past the E edge leaves 8 units and the E edge where it was") {
    const Node c = node(Anchor::Center, {0, 0}, {100, 50});
    const wb::Rect before = placeNode(c, designRect);
    const Geometry g = dragGeometry(c, designRect, {c.offset, c.size}, Handle::W, {1000, 0}, 0);
    const wb::Rect after = placed(c, designRect, g);
    CHECK(g.size.x == doctest::Approx(8));
    CHECK(after.x + after.w == doctest::Approx(before.x + before.w));
    CHECK(after.y == doctest::Approx(before.y));
    CHECK(after.h == doctest::Approx(before.h));

    // Shrinking below 8 from the S handle of a BottomRight node keeps its top edge.
    const Node br = node(Anchor::BottomRight, {-20, -20}, {60, 40});
    const wb::Rect b = placeNode(br, designRect);
    const Geometry s = dragGeometry(br, designRect, {br.offset, br.size}, Handle::S, {0, -500}, 8);
    const wb::Rect sa = placed(br, designRect, s);
    CHECK(s.size.y == doctest::Approx(8));
    CHECK(sa.y == doctest::Approx(b.y));
}

TEST_CASE("dragGeometry changes a Stretch node's insets and keeps it centred") {
    const wb::Rect parent{0, 0, 400, 200};
    const Node n = node(Anchor::Stretch, {20, 10}, {160, 40});
    const Geometry start{n.offset, n.size};
    // The E edge out by 10: the inset shrinks by 10 on both sides.
    const Geometry e = dragGeometry(n, parent, start, Handle::E, {10, 0}, 0);
    CHECK(e.offset == wb::Vec2{10, 10});
    checkRect(placed(n, parent, e), {10, 10, 380, 180});
    // The N edge down by 15.
    const Geometry nn = dragGeometry(n, parent, start, Handle::N, {0, 15}, 0);
    CHECK(nn.offset == wb::Vec2{20, 25});
    // Far past the opposite edge: 8 wide, centred.
    const Geometry w = dragGeometry(n, parent, start, Handle::W, {1000, 0}, 0);
    checkRect(placed(n, parent, w), {196, 10, 8, 180});
    const Geometry se = dragGeometry(n, parent, start, Handle::SE, {-1000, -1000}, 0);
    checkRect(placed(n, parent, se), {196, 96, 8, 8});
    // Moved edges snap: the W edge to 24 makes the inset 24.
    const Geometry ws = dragGeometry(n, parent, start, Handle::W, {3, 0}, 8);
    CHECK(ws.offset == wb::Vec2{24, 10});
    // Move leaves a Stretch node alone.
    const Geometry m = dragGeometry(n, parent, start, Handle::Move, {50, 50}, 8);
    CHECK(m.offset == start.offset);
    CHECK(m.size == start.size);
}

TEST_CASE("nodeAt finds the topmost visible node, children over parents") {
    Scene s = sampleScene();
    Node& menu = *s.root().children[2];
    Node& play = *menu.children[0];
    REQUIRE(menu.name == "Menu");
    REQUIRE(play.name == "Play");
    const wb::Rect pr = nodeRect(play);
    CHECK(nodeAt(s, {pr.x + 5, pr.y + 5}) == play.id);
    const wb::Rect mr = nodeRect(menu);
    CHECK(nodeAt(s, {mr.x + 2, mr.y + 2}) == menu.id);
    // Empty space is the root, which is never answered.
    CHECK(nodeAt(s, {640, 700}) == std::nullopt);
    CHECK(nodeAt(s, {-5, -5}) == std::nullopt);
    // A later sibling covering an earlier one wins.
    auto over = std::make_unique<Node>();
    over->type = NodeType::Label;
    over->offset = {pr.x - mr.x, pr.y - mr.y};
    over->size = {20, 20};
    const NodeId overId = s.insert(menu, menu.children.size(), std::move(over)).id;
    CHECK(nodeAt(s, {pr.x + 5, pr.y + 5}) == overId);
    // Hiding the menu hides everything in it.
    menu.visible = false;
    CHECK(nodeAt(s, {pr.x + 5, pr.y + 5}) == std::nullopt);
}
