#include <set>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "core/format.hpp"

using namespace scene_editor;

namespace {

FormatError fails(std::string_view text) {
    auto r = readScene(text);
    REQUIRE_FALSE(r);
    return r.error();
}

}  // namespace

TEST_CASE("a sample scene round-trips to identical text") {
    const std::string text = writeScene(sampleScene());
    auto read = readScene(text);
    REQUIRE(read);
    CHECK(writeScene(*read) == text);
    // The root always fills the design area: its line has no geometry.
    CHECK(text.starts_with("wbscene 1\nPanel \"Screen\"\n  "));
}

TEST_CASE("a loaded root fills the design area whatever geometry the file gives it") {
    for (const char* text : {"wbscene 1\nPanel \"Screen\"\n  Button \"b\"\n",
                             "wbscene 1\nPanel \"Screen\" anchor=center offset=5,6 size=10,20\n  Button \"b\"\n"}) {
        CAPTURE(text);
        auto r = readScene(text);
        REQUIRE(r);
        CHECK(r->root().anchor == Anchor::Stretch);
        CHECK(r->root().offset == wb::Vec2{});
        CHECK(nodeRect(r->root()) == designRect);
        CHECK(writeScene(*r).starts_with("wbscene 1\nPanel \"Screen\"\n  Button"));
    }
}

TEST_CASE("defaults are omitted") {
    Node b;
    b.type = NodeType::Button;
    b.name = "b";
    const Node* nodes[] = {&b};
    CHECK(writeNodes(nodes) == "wbscene 1\nButton \"b\"\n");
}

TEST_CASE("every key round-trips") {
    Node n;
    n.type = NodeType::Slider;
    n.name = "s";
    n.anchor = Anchor::BottomRight;
    n.offset = {-3.5f, 8};
    n.size = {12.25f, 9};
    n.text = "hi";
    n.value = 0.125f;
    n.checked = true;
    n.enabled = false;
    n.visible = false;
    n.tag = "t";
    const Node* nodes[] = {&n};
    const std::string text = writeNodes(nodes);
    auto r = readNodes(text);
    REQUIRE(r);
    REQUIRE(r->size() == 1);
    const Node& m = *(*r)[0];
    CHECK(m.type == NodeType::Slider);
    CHECK(m.anchor == Anchor::BottomRight);
    CHECK(m.offset == n.offset);
    CHECK(m.size == n.size);
    CHECK(m.text == "hi");
    CHECK(m.value == 0.125f);
    CHECK(m.checked);
    CHECK_FALSE(m.enabled);
    CHECK_FALSE(m.visible);
    CHECK(m.tag == "t");
    CHECK(writeNodes(std::span<const Node* const>{nodes}) == text);
}

TEST_CASE("quotes and backslashes in names and text round-trip") {
    Scene s;
    s.root().name = "a\"b\\c";
    s.root().text = "line1\nline2 \"q\"";
    const std::string text = writeScene(s);
    CHECK(text.find("\"a\\\"b\\\\c\"") != std::string::npos);
    auto r = readScene(text);
    REQUIRE(r);
    CHECK(r->root().name == "a\"b\\c");
    CHECK(r->root().text == "line1\nline2 \"q\"");
    CHECK(writeScene(*r) == text);
}

TEST_CASE("readScene errors name the line") {
    SUBCASE("missing header") {
        CHECK(fails("Panel \"Screen\"\n").line == 1);
        CHECK(fails("").line == 1);
    }
    SUBCASE("wrong version") {
        auto e = fails("wbscene 2\nPanel \"Screen\"\n");
        CHECK(e.line == 1);
        CHECK(e.message.find("version") != std::string::npos);
    }
    SUBCASE("unknown type") { CHECK(fails("wbscene 1\nPanel \"Screen\"\n  Dial \"d\"\n").line == 3); }
    SUBCASE("unknown key") {
        auto e = fails("wbscene 1\nPanel \"Screen\"\n  Button \"b\" colour=red\n");
        CHECK(e.line == 3);
        CHECK(e.message.find("colour") != std::string::npos);
    }
    SUBCASE("bad vector") {
        CHECK(fails("wbscene 1\nPanel \"Screen\"\n  Button \"b\" size=1;2\n").line == 3);
        CHECK(fails("wbscene 1\nPanel \"Screen\"\n  Button \"b\" offset=1,x\n").line == 3);
    }
    SUBCASE("odd indent") { CHECK(fails("wbscene 1\nPanel \"Screen\"\n   Button \"b\"\n").line == 3); }
    SUBCASE("child two levels deeper") {
        CHECK(fails("wbscene 1\nPanel \"Screen\"\n    Button \"b\"\n").line == 3);
    }
    SUBCASE("second root") { CHECK(fails("wbscene 1\nPanel \"Screen\"\nPanel \"Again\"\n").line == 3); }
    SUBCASE("unterminated string") {
        CHECK(fails("wbscene 1\nPanel \"Screen\"\n  Label \"l\" text=\"abc\n").line == 3);
        CHECK(fails("wbscene 1\nPanel \"Screen").line == 2);
    }
    SUBCASE("NUL byte") {
        std::string text = "wbscene 1\nPanel \"Screen\"\n";
        text.insert(text.find("Scr") + 3, 1, '\0');
        CHECK(fails(text).line == 2);
    }
    SUBCASE("invalid UTF-8") {
        CHECK(fails("wbscene 1\nPanel \"Screen\"\n  Label \"caf\xC3\"\n").line == 3);      // truncated
        CHECK(fails("wbscene 1\nPanel \"Screen\"\n  Label \"\xFF\"\n").line == 3);          // bad lead
        CHECK(fails("wbscene 1\nPanel \"Screen\"\n  Label \"\xC0\x80\"\n").line == 3);     // overlong
        CHECK(fails("wbscene 1\nPanel \"Screen\"\n  Label \"\xED\xA0\x80\"\n").line == 3);  // surrogate
        CHECK(readScene("wbscene 1\nPanel \"Screen\"\n  Label \"caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x99\x82\"\n"));
    }
    SUBCASE("bad values") {
        CHECK(fails("wbscene 1\nPanel \"Screen\" anchor=middle\n").line == 2);
        CHECK(fails("wbscene 1\nPanel \"Screen\" checked=yes\n").line == 2);
        CHECK(fails("wbscene 1\nPanel \"Screen\" value=abc\n").line == 2);
        CHECK(fails("wbscene 1\nPanel \"Screen\" value=nan\n").line == 2);
        CHECK(fails("wbscene 1\nPanel \"Screen\" tag=\"a\\q\"\n").line == 2);
    }
    SUBCASE("children of a node that is not a Panel") {
        auto e = fails("wbscene 1\nPanel \"Screen\"\n  Button \"b\"\n    Label \"l\"\n");
        CHECK(e.line == 4);
        CHECK(e.message == "only a Panel has children");
        CHECK_FALSE(readNodes("wbscene 1\nLabel \"l\"\n  Button \"b\"\n"));
        CHECK(readScene("wbscene 1\nPanel \"Screen\"\n  Panel \"p\"\n    Label \"l\"\n"));
    }
    SUBCASE("a root that is not a Panel") {
        CHECK(fails("wbscene 1\n\n\nButton \"b\"\n").line == 4);
    }
}

TEST_CASE("readNodes reads a fragment of several roots") {
    auto r = readNodes("wbscene 1\nPanel \"a\"\n  Label \"inner\"\nLabel \"b\" text=\"x\"\n");
    REQUIRE(r);
    REQUIRE(r->size() == 2);
    CHECK((*r)[0]->name == "a");
    REQUIRE((*r)[0]->children.size() == 1);
    CHECK((*r)[0]->children[0]->parent == (*r)[0].get());
    CHECK((*r)[1]->text == "x");
    CHECK((*r)[0]->id == 0);

    auto bad = readNodes("wbscene 1\n  Button \"a\"\n");
    REQUIRE_FALSE(bad);
    CHECK(bad.error().line == 2);
}

TEST_CASE("a loaded scene has unique ids and parent links") {
    auto r = readScene(writeScene(sampleScene()));
    REQUIRE(r);
    std::set<NodeId> ids;
    std::vector<const Node*> stack{&r->root()};
    while (!stack.empty()) {
        const Node* n = stack.back();
        stack.pop_back();
        CHECK(n->id != 0);
        CHECK(ids.insert(n->id).second);
        CHECK(r->find(n->id) == n);
        for (const auto& c : n->children) {
            CHECK(c->parent == n);
            stack.push_back(c.get());
        }
    }
}
