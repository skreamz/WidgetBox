#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include <doctest/doctest.h>

#include "core/document.hpp"
#include "core/format.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/property_class.hpp"
#include "widgetbox/property_grid.hpp"

using namespace scene_editor;

namespace {

std::unique_ptr<Node> make(NodeType type, std::string name) {
    auto n = std::make_unique<Node>();
    n->type = type;
    n->name = std::move(name);
    return n;
}

// The first node named `name` under `n`, depth first.
Node* named(Node& n, const std::string& name) {
    if (n.name == name) return &n;
    for (auto& c : n.children)
        if (Node* f = named(*c, name)) return f;
    return nullptr;
}

// A document holding the sample scene, with nothing to undo.
struct Doc {
    Document doc;
    int changes = 0, selections = 0;
    Doc() {
        doc.load(sampleScene());
        doc.changed.connect([this] { ++changes; });
        doc.selectionChanged.connect([this] { ++selections; });
    }
    std::string text() { return writeScene(doc.scene()); }
    NodeId id(const std::string& name) {
        Node* n = named(doc.scene().root(), name);
        REQUIRE(n != nullptr);
        return n->id;
    }
    // Checks that the last entry undoes to `before` and redoes to `after`, twice.
    void roundTrip(const std::string& before, const std::string& after) {
        CHECK(text() == after);
        for (int i = 0; i < 2; ++i) {
            doc.undo().undo();
            CHECK(text() == before);
            doc.undo().redo();
            CHECK(text() == after);
        }
    }
};

}  // namespace

TEST_CASE("load replaces the scene, clears the history and the selection") {
    Doc d;
    CHECK_FALSE(d.doc.modified());
    CHECK_FALSE(d.doc.undo().canUndo());
    d.doc.select({d.doc.scene().root().children.front()->id});
    d.doc.add(d.doc.scene().root().id, 0, make(NodeType::Label, "Extra"));
    CHECK(d.doc.modified());
    const int changes = d.changes, selections = d.selections;
    d.doc.load(Scene{});
    CHECK(d.doc.scene().root().children.empty());
    CHECK(d.doc.selection().empty());
    CHECK_FALSE(d.doc.undo().canUndo());
    CHECK_FALSE(d.doc.modified());
    CHECK(d.changes == changes + 1);
    CHECK(d.selections == selections + 1);
}

TEST_CASE("modified follows the save point") {
    Doc d;
    const NodeId root = d.doc.scene().root().id;
    d.doc.add(root, 0, make(NodeType::Label, "A"));
    CHECK(d.doc.modified());
    d.doc.markSaved();
    CHECK_FALSE(d.doc.modified());
    d.doc.add(root, 0, make(NodeType::Label, "B"));
    CHECK(d.doc.modified());
    d.doc.undo().undo();
    CHECK_FALSE(d.doc.modified());
    d.doc.undo().undo();
    CHECK(d.doc.modified());
}

TEST_CASE("select drops unknown ids, duplicates and the root") {
    Doc d;
    const NodeId a = d.doc.scene().root().children.front()->id;
    d.doc.select({a, 99999, d.doc.scene().root().id, a});
    CHECK(d.doc.selection() == std::vector<NodeId>{a});
    CHECK(d.selections == 1);
    d.doc.select({a});
    CHECK(d.selections == 1);  // unchanged: nothing emitted
}

TEST_CASE("add is one undoable entry that keeps the same node alive") {
    Doc d;
    const std::string before = d.text();
    const int changes = d.changes;
    auto n = make(NodeType::Button, "Fresh");
    n->id = 4242;  // replaced: a node added is given a fresh id
    Node* raw = n.get();
    const NodeId id = d.doc.add(d.doc.scene().root().id, 1, std::move(n));
    CHECK(id != 0);
    CHECK(id != 4242);
    CHECK(d.doc.scene().find(id) == raw);
    CHECK(d.doc.scene().indexOf(*raw) == 1);
    CHECK(d.changes == changes + 1);
    CHECK(d.doc.undo().count() == 1);
    CHECK_FALSE(d.doc.undo().undoLabel().empty());
    d.roundTrip(before, writeScene(d.doc.scene()));
    CHECK(d.doc.scene().find(id) == raw);
    CHECK(d.changes == changes + 5);  // the add, two undos and two redos
}

TEST_CASE("add to an unknown parent does nothing") {
    Doc d;
    CHECK(d.doc.add(99999, 0, make(NodeType::Label, "X")) == 0);
    CHECK_FALSE(d.doc.undo().canUndo());
    CHECK(d.changes == 0);
}

TEST_CASE("remove restores the very same nodes at their places") {
    Doc d;
    const std::string before = d.text();
    Node& root = d.doc.scene().root();
    REQUIRE(root.children.size() >= 3);
    Node* first = root.children[0].get();
    Node* third = root.children[2].get();
    Node* child = third->children.empty() ? nullptr : third->children.front().get();
    // The child is dropped: its ancestor goes with the subtree.
    std::vector<NodeId> ids{third->id, first->id, root.id};
    if (child) ids.push_back(child->id);
    d.doc.remove(ids);
    CHECK(d.doc.scene().find(first->id) == nullptr);
    CHECK(d.doc.scene().find(third->id) == nullptr);
    CHECK(d.doc.undo().count() == 1);
    const std::string after = d.text();
    d.roundTrip(before, after);
    d.doc.undo().undo();
    CHECK(root.children[0].get() == first);
    CHECK(root.children[2].get() == third);
    CHECK(first->parent == &root);
    REQUIRE(child != nullptr);
    CHECK(third->children.front().get() == child);
    CHECK(child->parent == third);
}

TEST_CASE("remove of the root or of nothing pushes nothing") {
    Doc d;
    d.doc.remove({d.doc.scene().root().id, 99999});
    d.doc.remove({});
    CHECK_FALSE(d.doc.undo().canUndo());
    CHECK(d.changes == 0);
}

TEST_CASE("remove prunes the selection") {
    Doc d;
    Node& root = d.doc.scene().root();
    const NodeId a = root.children[0]->id, b = root.children[1]->id;
    d.doc.select({a, b});
    d.doc.remove({a});
    CHECK(d.doc.selection() == std::vector<NodeId>{b});
}

TEST_CASE("setGeometry and setGeometries are one entry each") {
    Doc d;
    const std::string before = d.text();
    Node& root = d.doc.scene().root();
    Node& a = *root.children[0];
    Node& b = *root.children[1];
    d.doc.setGeometry(a.id, {12, 34}, {56, 78});
    CHECK(a.offset == wb::Vec2{12, 34});
    CHECK(a.size == wb::Vec2{56, 78});
    d.roundTrip(before, d.text());

    const std::string mid = d.text();
    d.doc.setGeometries({{a.id, {1, 2}, {30, 40}}, {b.id, {5, 6}, {70, 80}}});
    CHECK(d.doc.undo().count() == 2);
    CHECK(b.offset == wb::Vec2{5, 6});
    d.roundTrip(mid, d.text());

    // Unchanged geometry pushes nothing.
    d.doc.setGeometry(a.id, a.offset, a.size);
    CHECK(d.doc.undo().count() == 2);
}

TEST_CASE("reparent moves a node and refuses its own subtree") {
    Doc d;
    Node& root = d.doc.scene().root();
    Node* panel = nullptr;
    for (auto& c : root.children)
        if (!c->children.empty()) panel = c.get();
    REQUIRE(panel != nullptr);
    Node* inner = panel->children.front().get();

    CHECK_FALSE(d.doc.reparent(panel->id, panel->id, 0));
    CHECK_FALSE(d.doc.reparent(panel->id, inner->id, 0));
    CHECK_FALSE(d.doc.reparent(root.id, panel->id, 0));
    CHECK_FALSE(d.doc.undo().canUndo());

    const std::string before = d.text();
    CHECK(d.doc.reparent(inner->id, root.id, 0));
    CHECK(inner->parent == &root);
    CHECK(root.children.front().get() == inner);
    d.roundTrip(before, d.text());
    d.doc.undo().undo();
    CHECK(inner->parent == panel);
}

TEST_CASE("reparent within the same parent counts the index before the move") {
    Doc d;
    Node& root = d.doc.scene().root();
    REQUIRE(root.children.size() >= 3);
    Node* a = root.children[0].get();
    Node* b = root.children[1].get();
    const std::string before = d.text();
    CHECK(d.doc.reparent(a->id, root.id, 2));  // drop between b and the third
    CHECK(root.children[0].get() == b);
    CHECK(root.children[1].get() == a);
    d.roundTrip(before, d.text());
    // A move to where the node already is pushes nothing.
    const std::size_t count = d.doc.undo().count();
    CHECK_FALSE(d.doc.reparent(a->id, root.id, 1));
    CHECK_FALSE(d.doc.reparent(a->id, root.id, 2));
    CHECK(d.doc.undo().count() == count);
}

TEST_CASE("duplicate puts offset copies next to the originals and selects them") {
    Doc d;
    Node& root = d.doc.scene().root();
    Node* a = root.children[0].get();
    Node* b = root.children[1].get();
    const std::string before = d.text();
    const auto copies = d.doc.duplicate({a->id, b->id});
    REQUIRE(copies.size() == 2);
    CHECK(d.doc.selection() == copies);
    CHECK(root.children[1]->id == copies[0]);
    CHECK(root.children[3]->id == copies[1]);
    CHECK(root.children[1]->offset == a->offset + wb::Vec2{16, 16});
    CHECK(root.children[1]->name == a->name);
    CHECK(d.doc.undo().count() == 1);
    d.roundTrip(before, d.text());
    d.doc.undo().undo();
    CHECK(d.doc.selection().empty());
}

TEST_CASE("a duplicated Stretch node keeps its insets") {
    Doc d;
    Node& root = d.doc.scene().root();
    Node* a = root.children[0].get();
    a->anchor = Anchor::Stretch;
    a->offset = {10, 20};
    const auto copies = d.doc.duplicate({a->id});
    REQUIRE(copies.size() == 1);
    const Node* copy = d.doc.scene().find(copies[0]);
    REQUIRE(copy);
    CHECK(copy->offset == wb::Vec2{10, 20});
    CHECK(nodeRect(*copy) == nodeRect(*a));
}

TEST_CASE("pasted nodes land 16 units down and right of the copied ones, Stretch nodes where they were") {
    Doc d;
    Node& root = d.doc.scene().root();
    Node* a = root.children[0].get();
    Node* b = root.children[1].get();
    b->anchor = Anchor::Stretch;
    b->offset = {4, 4};
    const std::string fragment = d.doc.copy({a->id, b->id});
    auto pasted = d.doc.paste(fragment, root.id);
    REQUIRE(pasted.has_value());
    REQUIRE(pasted->size() == 2);
    CHECK(d.doc.scene().find((*pasted)[0])->offset == a->offset + wb::Vec2{16, 16});
    CHECK(d.doc.scene().find((*pasted)[1])->offset == wb::Vec2{4, 4});
}

TEST_CASE("copy writes a fragment that paste reads back under a parent") {
    Doc d;
    Node& root = d.doc.scene().root();
    Node* a = root.children[0].get();
    const std::string fragment = d.doc.copy({a->id, root.id});
    const Node* const one[] = {a};
    CHECK(fragment == writeNodes(one));

    const std::string before = d.text();
    const std::size_t n = root.children.size();
    auto pasted = d.doc.paste(fragment, root.id);
    REQUIRE(pasted.has_value());
    REQUIRE(pasted->size() == 1);
    CHECK(root.children.size() == n + 1);
    CHECK(root.children.back()->id == pasted->front());
    CHECK(root.children.back()->name == a->name);
    CHECK(d.doc.selection() == *pasted);
    CHECK(d.doc.undo().count() == 1);
    d.roundTrip(before, d.text());
}

TEST_CASE("paste of text that is not a fragment reports and pushes nothing") {
    Doc d;
    const std::string before = d.text();
    auto r = d.doc.paste("hello", d.doc.scene().root().id);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().line == 1);
    CHECK_FALSE(d.doc.undo().canUndo());
    CHECK(d.text() == before);
    CHECK(d.changes == 0);
}

TEST_CASE("edited emits changed and pushes nothing") {
    Doc d;
    d.doc.edited("Text");
    CHECK(d.changes == 1);
    CHECK_FALSE(d.doc.undo().canUndo());
}

TEST_CASE("undo of a selected node's add prunes the selection") {
    Doc d;
    const NodeId keep = d.doc.scene().root().children.front()->id;
    const NodeId id = d.doc.add(d.doc.scene().root().id, 0, make(NodeType::Label, "New"));
    d.doc.select({keep, id});
    std::vector<NodeId> seenAtChange;
    d.doc.changed.connect([&] { seenAtChange = d.doc.selection(); });
    const int selections = d.selections;
    d.doc.undo().undo();
    CHECK(d.doc.selection() == std::vector<NodeId>{keep});
    CHECK(d.selections == selections + 1);
    CHECK(seenAtChange == std::vector<NodeId>{keep});  // pruned before the views rebuild
    d.doc.undo().redo();
    CHECK(d.doc.selection() == std::vector<NodeId>{keep});
}

TEST_CASE("a node deleted, restored, edited in a PropertyGrid and undone twice") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 800}});
    auto& grid = win.root().add<wb::PropertyGrid>();
    wb::PropertyClass<Node> cls;
    cls.field("name", &Node::name).field("text", &Node::text).field("offset", &Node::offset);

    Doc d;
    grid.setUndoStack(&d.doc.undo());
    // As the Inspector does: show the selected nodes whenever the document changes.
    auto inspect = [&] {
        std::vector<Node*> nodes;
        for (NodeId id : d.doc.selection()) nodes.push_back(d.doc.scene().find(id));
        grid.setProperties(cls.bind(nodes));
        ctx.update(0);
    };
    d.doc.changed.connect(inspect);
    d.doc.selectionChanged.connect(inspect);

    const std::string start = d.text();
    auto fresh = make(NodeType::Label, "Title");
    fresh->text = "Old";
    Node* node = fresh.get();
    const NodeId id = d.doc.add(d.doc.scene().root().id, 0, std::move(fresh));
    const std::string added = d.text();
    d.doc.select({id});

    d.doc.remove({id});
    CHECK(d.doc.selection().empty());
    d.doc.undo().undo();
    CHECK(d.doc.scene().find(id) == node);
    CHECK(d.text() == added);

    d.doc.select({id});
    wb::PropertyRow* row = grid.rowFor({"text"});
    REQUIRE(row != nullptr);
    row->context().apply(wb::PropertyValue{std::string("New")});
    d.doc.edited("Text");
    CHECK(node->text == "New");
    CHECK(d.doc.modified());

    d.doc.undo().undo();  // the grid's entry
    CHECK(node->text == "Old");
    CHECK(d.text() == added);
    CHECK(d.doc.selection() == std::vector<NodeId>{id});
    d.doc.undo().undo();  // the add
    CHECK(d.text() == start);
    CHECK(d.doc.selection().empty());
    CHECK(grid.properties().objects == 0);  // the Inspector no longer shows the node
    CHECK(node->text == "Old");  // held by the add entry, still alive

    d.doc.undo().redo();
    d.doc.undo().redo();
    CHECK(d.doc.scene().find(id) == node);
    CHECK(node->text == "New");
    CHECK(d.doc.modified());
}
