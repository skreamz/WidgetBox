#include <set>

#include <doctest/doctest.h>

#include "core/scene.hpp"

using namespace scene_editor;

namespace {

std::unique_ptr<Node> make(NodeType type, std::string name) {
    auto n = std::make_unique<Node>();
    n->type = type;
    n->name = std::move(name);
    return n;
}

void collect(const Node& n, std::set<NodeId>& ids, int& count) {
    ids.insert(n.id);
    ++count;
    for (const auto& c : n.children) {
        CHECK(c->parent == &n);
        collect(*c, ids, count);
    }
}

}  // namespace

TEST_CASE("a new scene has a stretching Screen root") {
    Scene s;
    CHECK(s.root().type == NodeType::Panel);
    CHECK(s.root().name == "Screen");
    CHECK(s.root().anchor == Anchor::Stretch);
    CHECK(s.root().parent == nullptr);
    CHECK(s.find(s.root().id) == &s.root());
    CHECK(nodeRect(s.root()) == wb::Rect{0, 0, 1280, 720});
}

TEST_CASE("type and anchor names round-trip") {
    for (auto t : {NodeType::Panel, NodeType::Label, NodeType::Button, NodeType::Checkbox, NodeType::Slider,
                   NodeType::ProgressBar, NodeType::TextField, NodeType::Image})
        CHECK(parseType(typeName(t)) == t);
    CHECK(typeName(NodeType::ProgressBar) == "ProgressBar");
    CHECK_FALSE(parseType("Widget"));
    for (int i = 0; i <= static_cast<int>(Anchor::Stretch); ++i)
        CHECK(parseAnchor(anchorName(static_cast<Anchor>(i))) == static_cast<Anchor>(i));
    CHECK(anchorName(Anchor::BottomRight) == "bottom-right");
    CHECK_FALSE(parseAnchor("middle"));
}

TEST_CASE("insert, take, indexOf and clone keep parent links and unique ids") {
    Scene s;
    Node& a = s.insert(s.root(), 0, make(NodeType::Panel, "a"));
    Node& b = s.insert(s.root(), 1, make(NodeType::Button, "b"));
    Node& c = s.insert(a, 0, make(NodeType::Label, "c"));
    Node& front = s.insert(s.root(), 0, make(NodeType::Label, "front"));
    CHECK(a.parent == &s.root());
    CHECK(c.parent == &a);
    CHECK(s.indexOf(front) == 0);
    CHECK(s.indexOf(a) == 1);
    CHECK(s.indexOf(b) == 2);
    CHECK(s.insert(s.root(), 99, make(NodeType::Label, "end")).name == "end");
    CHECK(s.indexOf(*s.root().children.back()) == 3);

    Node* addr = &c;
    auto taken = s.take(a);
    REQUIRE(taken);
    CHECK(taken->parent == nullptr);
    CHECK(s.find(c.id) == nullptr);
    CHECK(&*taken->children[0] == addr);  // the subtree does not move
    const NodeId aid = taken->id;
    Node& back = s.insert(s.root(), 1, std::move(taken));
    CHECK(back.id == aid);
    CHECK(s.find(aid) == &back);
    CHECK(s.indexOf(back) == 1);

    CHECK(s.take(s.root()) == nullptr);

    auto copy = s.clone(back);
    CHECK(copy->parent == nullptr);
    CHECK(copy->name == "a");
    REQUIRE(copy->children.size() == 1);
    CHECK(copy->children[0]->parent == copy.get());
    CHECK(copy->id != back.id);
    CHECK(copy->children[0]->id != c.id);
    s.insert(s.root(), 0, std::move(copy));

    std::set<NodeId> ids;
    int count = 0;
    collect(s.root(), ids, count);
    CHECK(count == 8);
    CHECK(ids.size() == 8);
    CHECK_FALSE(ids.contains(0));
}

TEST_CASE("insert gives ids only to nodes without one") {
    Scene s;
    auto n = make(NodeType::Panel, "n");
    n->id = 4242;
    Node& in = s.insert(s.root(), 0, std::move(n));
    CHECK(in.id == 4242);
}

TEST_CASE("anchorFractions gives each preset anchor's point") {
    CHECK(anchorFractions(Anchor::TopLeft) == wb::Vec2{0, 0});
    CHECK(anchorFractions(Anchor::Top) == wb::Vec2{0.5f, 0});
    CHECK(anchorFractions(Anchor::Right) == wb::Vec2{1, 0.5f});
    CHECK(anchorFractions(Anchor::Bottom) == wb::Vec2{0.5f, 1});
    CHECK(anchorFractions(Anchor::BottomRight) == wb::Vec2{1, 1});
    CHECK(anchorFractions(Anchor::Stretch) == wb::Vec2{0, 0});
}

TEST_CASE("placeNode for every anchor") {
    Node n;
    n.size = {200, 40};
    n.offset = {10, -6};
    const wb::Rect p{100, 50, 1280, 720};
    struct Case {
        Anchor a;
        wb::Rect r;
    };
    const Case cases[] = {
        {Anchor::TopLeft, {110, 44, 200, 40}},
        {Anchor::Top, {100 + 640 - 100 + 10, 50 - 6, 200, 40}},
        {Anchor::TopRight, {100 + 1280 - 200 + 10, 50 - 6, 200, 40}},
        {Anchor::Left, {110, 50 + 360 - 20 - 6, 200, 40}},
        {Anchor::Center, {100 + 640 - 100 + 10, 50 + 360 - 20 - 6, 200, 40}},
        {Anchor::Right, {100 + 1280 - 200 + 10, 50 + 360 - 20 - 6, 200, 40}},
        {Anchor::BottomLeft, {110, 50 + 720 - 40 - 6, 200, 40}},
        {Anchor::Bottom, {100 + 640 - 100 + 10, 50 + 720 - 40 - 6, 200, 40}},
        {Anchor::BottomRight, {100 + 1280 - 200 + 10, 50 + 720 - 40 - 6, 200, 40}},
        {Anchor::Stretch, {110, 44, 1260, 732}},
    };
    for (const auto& c : cases) {
        n.anchor = c.a;
        CAPTURE(anchorName(c.a));
        CHECK(placeNode(n, p) == c.r);
    }
}

TEST_CASE("nodeRect composes placement up the parents") {
    Scene s;
    Node& panel = s.insert(s.root(), 0, make(NodeType::Panel, "panel"));
    panel.anchor = Anchor::Center;
    panel.size = {400, 200};
    Node& button = s.insert(panel, 0, make(NodeType::Button, "button"));
    button.anchor = Anchor::BottomRight;
    button.size = {100, 30};
    button.offset = {-8, -8};
    CHECK(nodeRect(panel) == wb::Rect{440, 260, 400, 200});
    CHECK(nodeRect(button) == wb::Rect{440 + 400 - 100 - 8, 260 + 200 - 30 - 8, 100, 30});
}

TEST_CASE("sampleScene is a populated main menu") {
    Scene s = sampleScene();
    std::set<NodeId> ids;
    int count = 0;
    collect(s.root(), ids, count);
    CHECK(static_cast<std::size_t>(count) == ids.size());
    std::set<NodeType> types;
    std::set<Anchor> anchors;
    for (const auto& id : ids) {
        const Node* n = s.find(id);
        REQUIRE(n);
        types.insert(n->type);
        anchors.insert(n->anchor);
    }
    CHECK(types.size() == 8);
    CHECK(anchors.size() >= 4);
}
