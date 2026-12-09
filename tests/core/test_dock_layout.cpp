#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/dock_layout.hpp"

namespace {

using wb::DockLayout;
using wb::DockNode;
using wb::DockSide;
using wb::Orientation;
using Kind = wb::DockNode::Kind;

constexpr std::size_t kEnd = static_cast<std::size_t>(-1);

DockNode tabs(std::vector<std::string> panels, std::string current = {}) {
    DockNode n;
    n.kind = Kind::Tabs;
    n.panels = std::move(panels);
    n.current = std::move(current);
    return n;
}

DockNode split(Orientation o, std::vector<float> weights, std::vector<DockNode> children) {
    DockNode n;
    n.kind = Kind::Split;
    n.orientation = o;
    n.weights = std::move(weights);
    n.children = std::move(children);
    return n;
}

// The layout of the golden text: hierarchy | (scene, game over console) | inspector, a profiler
// float and a closed animator.
DockLayout sample() {
    DockLayout l;
    l.main = split(Orientation::Horizontal, {0.2f, 0.6f, 0.2f},
                   {tabs({"hierarchy"}, "hierarchy"),
                    split(Orientation::Vertical, {0.7f, 0.3f},
                          {tabs({"scene", "game"}, "scene"), tabs({"console"}, "console")}),
                    tabs({"inspector"}, "inspector")});
    wb::DockFloatState f;
    f.root = tabs({"profiler"}, "profiler");
    f.rect = {820, 120, 360, 480};
    l.floats.push_back(std::move(f));
    l.closed = {"animator"};
    wb::normalizeDock(l);
    return l;
}

constexpr std::string_view kGolden =
    "dock 1\n"
    "main\n"
    "  split horizontal 0.2000 0.6000 0.2000\n"
    "    tabs current=hierarchy\n"
    "      panel hierarchy\n"
    "    split vertical 0.7000 0.3000\n"
    "      tabs current=scene\n"
    "        panel scene\n"
    "        panel game\n"
    "      tabs current=console\n"
    "        panel console\n"
    "    tabs current=inspector\n"
    "      panel inspector\n"
    "float x=820 y=120 w=360 h=480\n"
    "  tabs current=profiler\n"
    "    panel profiler\n"
    "closed animator\n";

DockLayout parseOk(std::string_view text) {
    std::vector<wb::DockParseError> errors;
    auto l = wb::parseDockLayout(text, &errors);
    for (const auto& e : errors) INFO(e.line << ": " << e.message);
    REQUIRE(l.has_value());
    return *l;
}

wb::DockNodeId stackOf(const DockLayout& l, std::string_view id) {
    auto loc = wb::findDockPanel(l, id);
    REQUIRE(loc.has_value());
    return loc->stack;
}

const DockNode& node(const DockLayout& l, wb::DockNodeId id) {
    const DockNode* n = wb::findDockNode(l, id);
    REQUIRE(n != nullptr);
    return *n;
}

int errorCount(const std::vector<wb::DockParseError>& errors) {
    int n = 0;
    for (const auto& e : errors) n += e.warning ? 0 : 1;
    return n;
}

// n nested nodes: splits of alternating orientation, each holding a stack and the next split,
// down to a stack at depth n.
std::string nestedText(int n) {
    std::string t = "dock 1\nmain\n";
    for (int level = 1; level < n; ++level) {
        const std::string ind(static_cast<std::size_t>(level) * 2, ' ');
        t += ind + (level % 2 ? "split horizontal 0.5000 0.5000\n" : "split vertical 0.5000 0.5000\n");
        t += ind + "  tabs\n" + ind + "    panel p" + std::to_string(level) + "\n";
    }
    const std::string ind(static_cast<std::size_t>(n) * 2, ' ');
    t += ind + "tabs\n" + ind + "  panel last\n";
    return t;
}

int depth(const DockNode& n) {
    int d = 0;
    for (const auto& c : n.children) d = std::max(d, depth(c));
    return d + 1;
}

}  // namespace

TEST_CASE("serialize and parse round-trip a nested layout") {
    const DockLayout l = sample();
    const std::string text = wb::serializeDockLayout(l);
    CHECK(text == kGolden);
    const DockLayout back = parseOk(text);
    CHECK(wb::serializeDockLayout(back) == text);
    REQUIRE(back.floats.size() == 1);
    CHECK(back.floats[0].rect == wb::Rect{820, 120, 360, 480});
    CHECK(back.closed == std::vector<std::string>{"animator"});
    // Parsing assigns fresh, unique ids.
    CHECK(back.main.id != 0);
    CHECK(back.nextId > back.main.id);

    // os and desktop survive (2c-2's, kept through 2c-1), as does maximized.
    DockLayout m = back;
    m.floats[0].osWindow = true;
    m.floats[0].desktopPos = wb::Vec2{-1200, 300};
    m.maximized = "scene";
    const std::string mt = wb::serializeDockLayout(m);
    CHECK(mt.find("float x=820 y=120 w=360 h=480 os desktop=-1200,300\n") != std::string::npos);
    CHECK(mt.find("maximized scene\n") != std::string::npos);
    const DockLayout mb = parseOk(mt);
    CHECK(mb.floats[0].osWindow);
    CHECK(mb.floats[0].desktopPos == std::optional<wb::Vec2>{wb::Vec2{-1200, 300}});
    CHECK(mb.maximized == "scene");
    CHECK(wb::serializeDockLayout(mb) == mt);
}

TEST_CASE("parse accepts quoted ids with escapes and ignores unknown keys") {
    std::vector<wb::DockParseError> errors;
    auto l = wb::parseDockLayout("\xEF\xBB\xBF# a layout\r\n"
                                 "dock 1 flavour=x\r\n"
                                 "\n"
                                 "main\n"
                                 "  tabs current=\"my \\\"odd\\\" id\" size=3\n"
                                 "    panel \"my \\\"odd\\\" id\" color=red   # trailing comment\n"
                                 "    panel \"line\\nbreak\" state=\"a\\\\b\"\n",
                                 &errors);
    REQUIRE(l.has_value());
    CHECK(errorCount(errors) == 0);
    REQUIRE(l->main.panels.size() == 2);
    CHECK(l->main.panels[0] == "my \"odd\" id");
    CHECK(l->main.panels[1] == "line\nbreak");
    CHECK(l->main.current == "my \"odd\" id");
    CHECK(l->panelState.at("line\nbreak") == "a\\b");
    const std::string text = wb::serializeDockLayout(*l);
    CHECK(text.find("    panel \"my \\\"odd\\\" id\"\n") != std::string::npos);
    CHECK(text.find("  tabs current=\"my \\\"odd\\\" id\"\n") != std::string::npos);
    CHECK(text.find("    panel \"line\\nbreak\" state=\"a\\\\b\"\n") != std::string::npos);
    CHECK(wb::serializeDockLayout(parseOk(text)) == text);
}

TEST_CASE("parse reports errors with line numbers and returns nullopt") {
    std::vector<wb::DockParseError> errors;
    auto l = wb::parseDockLayout("dock 1\n"
                                 "main\n"
                                 "  split horizontal 0.x 0.5\n"
                                 "    tabs\n"
                                 "      panel a\n"
                                 "    panel b\n"
                                 "    tabs\n"
                                 "      panel c\n",
                                 &errors);
    CHECK_FALSE(l.has_value());
    REQUIRE(errors.size() == 2);
    CHECK(errors[0].line == 3);
    CHECK_FALSE(errors[0].warning);
    CHECK(errors[1].line == 6);
    CHECK_FALSE(errors[1].warning);

    // More: no dock line, a weight count that differs, bad indentation, a bad string, a rect
    // without its numbers. Never a crash, every error with its line.
    errors.clear();
    CHECK_FALSE(wb::parseDockLayout("main\n  tabs\n", &errors).has_value());
    REQUIRE(errorCount(errors) == 1);
    CHECK(errors[0].line == 1);

    errors.clear();
    CHECK_FALSE(wb::parseDockLayout("dock 1\nmain\n  split vertical 0.5\n    tabs\n      panel a\n"
                                    "    tabs\n      panel b\n",
                                    &errors)
                    .has_value());
    REQUIRE(errorCount(errors) == 1);
    CHECK(errors[0].line == 3);

    errors.clear();
    CHECK_FALSE(wb::parseDockLayout("dock 1\nmain\n   tabs\n\tpanel a\n  tabs\n      panel b\n"
                                    "float x=1 y=2 w=3\n  tabs\n    panel \"open\n",
                                    &errors)
                    .has_value());
    std::vector<int> lines;
    for (const auto& e : errors)
        if (!e.warning) lines.push_back(e.line);
    CHECK(lines == std::vector<int>{3, 4, 6, 7, 9});

    errors.clear();
    CHECK_FALSE(wb::parseDockLayout("", &errors).has_value());
    CHECK(errorCount(errors) == 1);
    CHECK_FALSE(wb::parseDockLayout("\x01\x02garbage \"\\q\" =\n  \n\x7f").has_value());
}

TEST_CASE("an unknown keyword skips its block with a warning and a newer version parses with a warning") {
    std::vector<wb::DockParseError> errors;
    auto l = wb::parseDockLayout("dock 1\n"
                                 "main\n"
                                 "  tabs\n"
                                 "    panel a\n"
                                 "    badge x\n"
                                 "      split nonsense\n"
                                 "gizmo 3\n"
                                 "  panel stray\n"
                                 "closed b\n",
                                 &errors);
    REQUIRE(l.has_value());
    REQUIRE(errors.size() == 2);
    CHECK(errors[0].warning);
    CHECK(errors[0].line == 5);
    CHECK(errors[1].warning);
    CHECK(errors[1].line == 7);
    CHECK(l->main.panels == std::vector<std::string>{"a"});
    CHECK(l->closed == std::vector<std::string>{"b"});
    CHECK_FALSE(wb::findDockPanel(*l, "stray").has_value());

    errors.clear();
    l = wb::parseDockLayout("dock 2\nmain\n  tabs\n    panel a hologram\n", &errors);
    REQUIRE(l.has_value());
    REQUIRE(errors.size() == 2);
    CHECK(errors[0].warning);
    CHECK(errors[0].line == 1);
    CHECK(errors[1].warning);
    CHECK(errors[1].line == 4);
    CHECK(l->main.panels == std::vector<std::string>{"a"});

    // A null errors pointer is fine both ways.
    CHECK(wb::parseDockLayout("dock 9\nmain\n").has_value());
    CHECK_FALSE(wb::parseDockLayout("dock x\n").has_value());
}

TEST_CASE("nesting deeper than 64 levels is refused") {
    static_assert(wb::kMaxDockDepth == 64);
    const DockLayout ok = parseOk(nestedText(64));
    CHECK(depth(ok.main) == 64);
    CHECK(wb::findDockPanel(ok, "last").has_value());

    std::vector<wb::DockParseError> errors;
    CHECK_FALSE(wb::parseDockLayout(nestedText(65), &errors).has_value());
    REQUIRE(errorCount(errors) >= 1);
    // The level-65 nodes are the stack of the level-64 split (three lines from the end) and the
    // last stack (one line from the end).
    const std::string text = nestedText(65);
    int lines = 0;
    for (char c : text) lines += c == '\n' ? 1 : 0;
    REQUIRE(errors.size() == 2);
    CHECK(errors[0].line == lines - 3);
    CHECK(errors[1].line == lines - 1);

    // Pathological indentation never recurses past the limit.
    std::string deep = "dock 1\nmain\n";
    for (int i = 1; i < 5000; ++i) deep += std::string(static_cast<std::size_t>(i) * 2, ' ') + "split vertical 1\n";
    CHECK_FALSE(wb::parseDockLayout(deep).has_value());
}

TEST_CASE("normalize drops empty stacks, collapses single-child splits and flattens same-orientation splits") {
    DockLayout l;
    l.main = split(Orientation::Horizontal, {0.5f, 0.5f},
                   {tabs({"a"}), split(Orientation::Horizontal, {0.5f, 0.5f}, {tabs({"b"}), tabs({"c"})})});
    wb::normalizeDock(l);
    REQUIRE(l.main.kind == Kind::Split);
    REQUIRE(l.main.children.size() == 3);
    CHECK(l.main.weights[0] == doctest::Approx(0.5f));
    CHECK(l.main.weights[1] == doctest::Approx(0.25f));
    CHECK(l.main.weights[2] == doctest::Approx(0.25f));
    CHECK(l.main.children[1].panels == std::vector<std::string>{"b"});
    CHECK(l.main.children[2].panels == std::vector<std::string>{"c"});

    // An empty stack goes and its split collapses into the remaining child, which then flattens
    // into the grandparent.
    DockLayout m;
    m.main = split(Orientation::Vertical, {0.5f, 0.5f},
                   {tabs({"a"}), split(Orientation::Horizontal, {0.5f, 0.5f},
                                       {tabs({}), split(Orientation::Vertical, {0.5f, 0.5f},
                                                        {tabs({"b"}), tabs({"c"})})})});
    wb::normalizeDock(m);
    REQUIRE(m.main.children.size() == 3);
    CHECK(m.main.orientation == Orientation::Vertical);
    CHECK(m.main.weights[2] == doctest::Approx(0.25f));

    // Everything empty: the main root stays an empty stack, an empty float goes.
    DockLayout e;
    e.main = split(Orientation::Vertical, {1, 1}, {tabs({}), tabs({})});
    e.floats.push_back({tabs({}), {0, 0, 10, 10}});
    wb::normalizeDock(e);
    CHECK(e.main.kind == Kind::Tabs);
    CHECK(e.main.panels.empty());
    CHECK(e.main.id != 0);
    CHECK(e.floats.empty());
    CHECK(wb::serializeDockLayout(e) == "dock 1\nmain\n  tabs\n");
    CHECK(wb::serializeDockLayout(parseOk("dock 1\n")) == "dock 1\nmain\n  tabs\n");
}

TEST_CASE("normalize repairs weights and current and drops duplicate ids") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    DockLayout l;
    l.main = split(Orientation::Horizontal, {nan, -1.0f, 2.0f},
                   {tabs({"a", "b"}, "zzz"), tabs({"c"}, "c"), tabs({"d"}, "d")});
    wb::DockFloatState f;
    f.root = tabs({"a", "f"}, "a");
    l.floats.push_back(f);
    l.closed = {"c", "x", "x", ""};
    l.maximized = "f";
    wb::normalizeDock(l);
    REQUIRE(l.main.weights.size() == 3);
    for (float w : l.main.weights) CHECK(w == doctest::Approx(1.0f / 3));
    CHECK(l.main.children[0].current == "a");
    REQUIRE(l.floats.size() == 1);
    CHECK(l.floats[0].root.panels == std::vector<std::string>{"f"});
    CHECK(l.floats[0].root.current == "f");
    CHECK(l.closed == std::vector<std::string>{"x"});
    CHECK(l.maximized.empty());

    // No valid weight at all: equal shares. A missing weight counts as invalid.
    DockLayout z;
    z.main = split(Orientation::Vertical, {0, -3}, {tabs({"a"}), tabs({"b"}), tabs({"c"})});
    wb::normalizeDock(z);
    for (float w : z.main.weights) CHECK(w == doctest::Approx(1.0f / 3));

    // Duplicates in text: the first occurrence (main depth first, then floats) wins.
    const DockLayout p = parseOk("dock 1\nmain\n  tabs\n    panel a\n    panel a\nfloat x=0 y=0 w=9 h=9\n"
                                 "  tabs\n    panel a\nclosed a\n");
    CHECK(p.main.panels == std::vector<std::string>{"a"});
    CHECK(p.floats.empty());
    CHECK(p.closed.empty());

    // Ids: 0 and repeated ids get fresh ones, nextId stays above all.
    DockLayout ids;
    ids.main = split(Orientation::Vertical, {1, 1}, {tabs({"a"}), tabs({"b"})});
    ids.main.id = 7;
    ids.main.children[0].id = 7;
    ids.nextId = 1;
    wb::normalizeDock(ids);
    CHECK(ids.main.id == 7);
    CHECK(ids.main.children[0].id != 7);
    CHECK(ids.main.children[1].id != 0);
    CHECK(ids.main.children[0].id != ids.main.children[1].id);
    CHECK(ids.nextId > 7);
}

TEST_CASE("dockPanelAt splits a stack and inserts beside a same-orientation sibling") {
    DockLayout l = sample();
    const wb::DockNodeId scene = stackOf(l, "scene");
    const wb::DockNodeId vertical = l.main.children[1].id;
    REQUIRE(wb::dockPanelAt(l, "new", scene, DockSide::Right, kEnd, 0.5f));
    const DockNode& v = node(l, vertical);
    REQUIRE(v.children.size() == 2);
    const DockNode& wrap = v.children[0];
    CHECK(wrap.kind == Kind::Split);
    CHECK(wrap.orientation == Orientation::Horizontal);
    REQUIRE(wrap.children.size() == 2);
    CHECK(wrap.children[0].id == scene);
    CHECK(wrap.children[1].panels == std::vector<std::string>{"new"});
    CHECK(wrap.weights[0] == doctest::Approx(0.5f));
    CHECK(wrap.weights[1] == doctest::Approx(0.5f));
    CHECK(v.weights[0] == doctest::Approx(0.7f));

    // Top of the new split node (a split target, P15): its parent is vertical, so a sibling goes
    // before it, taking half of its weight.
    const wb::DockNodeId wrapId = wrap.id;
    REQUIRE(wb::dockPanelAt(l, "top", wrapId, DockSide::Top, kEnd, 0.5f));
    const DockNode& v2 = node(l, vertical);
    REQUIRE(v2.children.size() == 3);
    CHECK(v2.children[0].panels == std::vector<std::string>{"top"});
    CHECK(v2.children[1].id == wrapId);
    CHECK(v2.weights[0] == doctest::Approx(0.35f));
    CHECK(v2.weights[1] == doctest::Approx(0.35f));
    CHECK(v2.weights[2] == doctest::Approx(0.3f));

    // Bottom of the console stack at 0.25: after it, a quarter of its weight.
    REQUIRE(wb::dockPanelAt(l, "low", stackOf(l, "console"), DockSide::Bottom, kEnd, 0.25f));
    const DockNode& v3 = node(l, vertical);
    REQUIRE(v3.children.size() == 4);
    CHECK(v3.children[3].panels == std::vector<std::string>{"low"});
    CHECK(v3.weights[2] == doctest::Approx(0.225f));
    CHECK(v3.weights[3] == doctest::Approx(0.075f));

    // The fraction is clamped; an existing panel moves out of its old stack first.
    REQUIRE(wb::dockPanelAt(l, "inspector", stackOf(l, "hierarchy"), DockSide::Left, kEnd, 5.0f));
    REQUIRE(l.main.children.size() == 3);  // the inspector stack went, then came back on the left
    CHECK(l.main.children[0].panels == std::vector<std::string>{"inspector"});
    CHECK(l.main.weights[0] / (l.main.weights[0] + l.main.weights[1]) == doctest::Approx(0.95f));
    CHECK(wb::findDockPanel(l, "inspector")->index == 0);
}

TEST_CASE("dockPanelAt at the root wraps the area") {
    DockLayout l = sample();
    const wb::DockNodeId root = l.main.id;
    REQUIRE(wb::dockPanelAt(l, "timeline", root, DockSide::Bottom, kEnd, 0.25f));
    CHECK(l.main.kind == Kind::Split);
    CHECK(l.main.orientation == Orientation::Vertical);
    REQUIRE(l.main.children.size() == 2);
    CHECK(l.main.children[0].id == root);
    CHECK(l.main.children[1].panels == std::vector<std::string>{"timeline"});
    CHECK(l.main.weights[0] == doctest::Approx(0.75f));
    CHECK(l.main.weights[1] == doctest::Approx(0.25f));

    // An empty area: Center into its empty root stack.
    DockLayout e;
    wb::normalizeDock(e);
    REQUIRE(wb::dockPanelAt(e, "a", e.main.id, DockSide::Center));
    CHECK(e.main.panels == std::vector<std::string>{"a"});
    CHECK(e.main.current == "a");

    // A float's root wraps too.
    DockLayout f = sample();
    REQUIRE(wb::dockPanelAt(f, "x", f.floats[0].root.id, DockSide::Left, kEnd, 0.5f));
    CHECK(f.floats[0].root.kind == Kind::Split);
    CHECK(f.floats[0].root.children[0].panels == std::vector<std::string>{"x"});
}

TEST_CASE("dockPanelAt Center inserts at the tab index and makes it current") {
    DockLayout l = sample();
    const wb::DockNodeId scene = stackOf(l, "scene");
    REQUIRE(wb::dockPanelAt(l, "x", scene, DockSide::Center, 1));
    CHECK(node(l, scene).panels == std::vector<std::string>{"scene", "x", "game"});
    CHECK(node(l, scene).current == "x");

    // A closed panel docks and leaves `closed`.
    REQUIRE(wb::dockPanelAt(l, "animator", scene, DockSide::Center));
    CHECK(node(l, scene).panels == std::vector<std::string>{"scene", "x", "game", "animator"});
    CHECK(l.closed.empty());

    // Reordering in its own stack: the index is among the tabs before the move.
    REQUIRE(wb::dockPanelAt(l, "scene", scene, DockSide::Center, 2));
    CHECK(node(l, scene).panels == std::vector<std::string>{"x", "scene", "game", "animator"});
    REQUIRE(wb::dockPanelAt(l, "animator", scene, DockSide::Center, 0));
    CHECK(node(l, scene).panels == std::vector<std::string>{"animator", "x", "scene", "game"});
    CHECK(node(l, scene).current == "animator");

    // Center on a split, an unknown target, an empty id: refused.
    const std::string before = wb::serializeDockLayout(l);
    CHECK_FALSE(wb::dockPanelAt(l, "y", l.main.id, DockSide::Center));
    CHECK_FALSE(wb::dockPanelAt(l, "y", 999999, DockSide::Left));
    CHECK_FALSE(wb::dockPanelAt(l, "", scene, DockSide::Center));
    CHECK(wb::serializeDockLayout(l) == before);
}

TEST_CASE("dockPanelAt into its own single-panel stack is refused and changes nothing") {
    DockLayout l = sample();
    const std::string before = wb::serializeDockLayout(l);
    const DockLayout copy = l;
    const wb::DockNodeId own = stackOf(l, "hierarchy");
    for (DockSide s : {DockSide::Center, DockSide::Left, DockSide::Right, DockSide::Top, DockSide::Bottom})
        CHECK_FALSE(wb::dockPanelAt(l, "hierarchy", own, s));
    CHECK_FALSE(wb::dockPanelAt(l, "profiler", stackOf(l, "profiler"), DockSide::Right));
    CHECK(wb::serializeDockLayout(l) == before);
    CHECK(l.nextId == copy.nextId);
    CHECK(l.main.id == copy.main.id);

    // Its own multi-panel stack is fine with a side: it splits off.
    const wb::DockNodeId scene = stackOf(l, "scene");
    REQUIRE(wb::dockPanelAt(l, "game", scene, DockSide::Right));
    CHECK(node(l, scene).panels == std::vector<std::string>{"scene"});
    CHECK(stackOf(l, "game") != scene);
}

TEST_CASE("dockPanelsAt and floatDockPanels move a whole stack keeping order and current") {
    DockLayout l = sample();
    const std::vector<std::string> ids{"scene", "game"};
    const wb::DockNodeId hierarchy = stackOf(l, "hierarchy");
    REQUIRE(wb::dockPanelsAt(l, ids, hierarchy, DockSide::Center, kEnd, 0.5f, "game"));
    CHECK(node(l, hierarchy).panels == std::vector<std::string>{"hierarchy", "scene", "game"});
    CHECK(node(l, hierarchy).current == "game");
    // The vertical split lost a child and collapsed into the console stack.
    REQUIRE(l.main.children.size() == 3);
    CHECK(l.main.children[1].panels == std::vector<std::string>{"console"});

    // Onto a side: a new stack in order, the first id current when none is given.
    REQUIRE(wb::dockPanelsAt(l, ids, stackOf(l, "console"), DockSide::Left));
    const auto loc = wb::findDockPanel(l, "scene");
    REQUIRE(loc.has_value());
    CHECK(node(l, loc->stack).panels == ids);
    CHECK(node(l, loc->stack).current == "scene");
    CHECK(l.main.children.size() == 4);

    // A whole stack onto itself is refused.
    const std::string before = wb::serializeDockLayout(l);
    CHECK_FALSE(wb::dockPanelsAt(l, ids, loc->stack, DockSide::Right));
    CHECK_FALSE(wb::dockPanelsAt(l, std::vector<std::string>{"a", "a"}, loc->stack, DockSide::Right));
    CHECK_FALSE(wb::dockPanelsAt(l, std::vector<std::string>{}, loc->stack, DockSide::Right));
    CHECK(wb::serializeDockLayout(l) == before);

    // Floating the whole stack: one new front float, order and current kept.
    REQUIRE(wb::floatDockPanels(l, ids, {40, 50, 300, 200}, true, "game"));
    REQUIRE(l.floats.size() == 2);
    const wb::DockFloatState& f = l.floats.back();
    CHECK(f.root.panels == ids);
    CHECK(f.root.current == "game");
    CHECK(f.osWindow);
    CHECK(f.rect == wb::Rect{40, 50, 300, 200});
    CHECK(wb::findDockPanel(l, "game")->floatIndex == 1u);
    CHECK(l.main.children.size() == 3);
}

TEST_CASE("an operation nesting deeper than kMaxDockDepth is refused") {
    DockLayout l;
    wb::normalizeDock(l);
    REQUIRE(wb::dockPanelAt(l, "p0", l.main.id, DockSide::Center));
    // Each dock beside the newest stack, alternating Right and Bottom, wraps it: one level more.
    for (int i = 1; i < wb::kMaxDockDepth; ++i) {
        const std::string id = "p" + std::to_string(i);
        const std::string prev = "p" + std::to_string(i - 1);
        REQUIRE(wb::dockPanelAt(l, id, stackOf(l, prev), i % 2 ? DockSide::Right : DockSide::Bottom));
    }
    CHECK(depth(l.main) == wb::kMaxDockDepth);
    const std::string before = wb::serializeDockLayout(l);
    const std::string last = "p" + std::to_string(wb::kMaxDockDepth - 1);
    const DockSide next = wb::kMaxDockDepth % 2 ? DockSide::Right : DockSide::Bottom;
    CHECK_FALSE(wb::dockPanelAt(l, "deep", stackOf(l, last), next));
    CHECK(wb::serializeDockLayout(l) == before);
    // A same-orientation side adds a sibling, no level: still allowed.
    const DockSide sibling = next == DockSide::Right ? DockSide::Bottom : DockSide::Right;
    CHECK(wb::dockPanelAt(l, "flat", stackOf(l, last), sibling));
    CHECK(depth(l.main) == wb::kMaxDockDepth);
    // And the deepest layout an operation makes parses back.
    CHECK(wb::serializeDockLayout(parseOk(wb::serializeDockLayout(l))) == wb::serializeDockLayout(l));
}

TEST_CASE("a closed panel's state is written on its closed line and parsed back") {
    const DockLayout l = parseOk("dock 1\nmain\n  tabs\n    panel scene state=cam:3\n"
                                 "closed animator state=\"x y\"\nmaximized scene\n");
    CHECK(l.panelState.at("animator") == "x y");
    CHECK(l.panelState.at("scene") == "cam:3");
    const std::string text = wb::serializeDockLayout(l);
    CHECK(text == "dock 1\nmain\n  tabs current=scene\n    panel scene state=cam:3\n"
                  "closed animator state=\"x y\"\nmaximized scene\n");
    DockLayout m = parseOk(text);
    CHECK(m.panelState.at("animator") == "x y");
    // An empty state is still written.
    m.panelState["animator"] = "";
    CHECK(wb::serializeDockLayout(m).find("closed animator state=\"\"\n") != std::string::npos);
}

TEST_CASE("removing the last panel of a split collapses it") {
    DockLayout l = parseOk("dock 1\nmain\n  split horizontal 0.5 0.5\n    tabs\n      panel a\n"
                           "    tabs\n      panel b\nclosed c\nmaximized b\n");
    const wb::DockNodeId a = stackOf(l, "a");
    REQUIRE(wb::removeDockPanel(l, "b"));
    CHECK(l.main.kind == Kind::Tabs);
    CHECK(l.main.id == a);
    CHECK(l.main.panels == std::vector<std::string>{"a"});
    CHECK(l.maximized.empty());
    REQUIRE(wb::removeDockPanel(l, "c"));
    CHECK(l.closed.empty());
    CHECK_FALSE(wb::removeDockPanel(l, "nope"));
    REQUIRE(wb::removeDockPanel(l, "a"));
    CHECK(l.main.kind == Kind::Tabs);
    CHECK(l.main.panels.empty());
}

TEST_CASE("floatDockPanel and dockFloatAt move panels out and back") {
    DockLayout l = sample();
    REQUIRE(wb::floatDockPanel(l, "scene", {100, 100, 320, 240}));
    REQUIRE(l.floats.size() == 2);
    const wb::DockNodeId floatStack = l.floats[1].root.id;
    REQUIRE(wb::dockPanelAt(l, "game", floatStack, DockSide::Right));
    CHECK(l.floats[1].root.kind == Kind::Split);
    // The vertical split collapsed into console.
    CHECK(l.main.children[1].panels == std::vector<std::string>{"console"});

    // A target inside the float itself is refused.
    CHECK_FALSE(wb::dockFloatAt(l, 1, floatStack, DockSide::Center));
    CHECK_FALSE(wb::dockFloatAt(l, 5, stackOf(l, "console"), DockSide::Center));

    // Center merges both float panels into the stack, in order; the empty float goes.
    const wb::DockNodeId console = stackOf(l, "console");
    REQUIRE(wb::dockFloatAt(l, 1, console, DockSide::Center));
    CHECK(node(l, console).panels == std::vector<std::string>{"console", "scene", "game"});
    CHECK(node(l, console).current == "scene");
    REQUIRE(l.floats.size() == 1);
    CHECK(l.floats[0].root.panels == std::vector<std::string>{"profiler"});

    // A side docks the float's whole tree, splits kept.
    REQUIRE(wb::floatDockPanel(l, "scene", {0, 0, 50, 50}));
    REQUIRE(wb::dockPanelAt(l, "game", l.floats[1].root.id, DockSide::Bottom));
    const wb::DockNodeId tree = l.floats[1].root.id;
    REQUIRE(wb::dockFloatAt(l, 1, l.main.id, DockSide::Right, 0.3f));
    CHECK(l.floats.size() == 1);
    // The float's vertical split joins the horizontal root as its last child.
    REQUIRE(l.main.children.size() == 4);
    CHECK(l.main.children[3].id == tree);
    CHECK(l.main.weights[3] == doctest::Approx(0.3f));

    // Floating a panel that is nowhere yet adds it; a closed one leaves `closed`.
    REQUIRE(wb::floatDockPanel(l, "fresh", {0, 0, 10, 10}));
    REQUIRE(wb::floatDockPanel(l, "animator", {0, 0, 10, 10}));
    CHECK(l.closed.empty());
    CHECK(wb::findDockPanel(l, "fresh")->floatIndex == 1u);
    CHECK(wb::findDockPanel(l, "animator")->floatIndex == 2u);
}

TEST_CASE("weights are written with four decimals and rects as integers") {
    DockLayout l;
    l.main = split(Orientation::Horizontal, {0.33333f, 0.66667f}, {tabs({"a"}, "a"), tabs({"b"}, "b")});
    l.main.id = 1;
    l.main.children[0].id = 2;
    l.main.children[1].id = 3;
    wb::DockFloatState f;
    f.root = tabs({"c"}, "c");
    f.rect = {10.6f, -10.6f, 300.4f, 200.5f};
    l.floats.push_back(f);
    const std::string text = wb::serializeDockLayout(l);
    CHECK(text.find("  split horizontal 0.3333 0.6667\n") != std::string::npos);
    CHECK(text.find("float x=11 y=-11 w=300 h=201\n") != std::string::npos);

    // Hostile values still write parseable text.
    l.main.weights = {std::numeric_limits<float>::infinity(), -2.0f};
    l.floats[0].rect = {std::numeric_limits<float>::quiet_NaN(), 1e30f, -1e30f, 5};
    const std::string hostile = wb::serializeDockLayout(l);
    const DockLayout back = parseOk(hostile);
    CHECK(back.main.weights[0] == doctest::Approx(0.5f));
    CHECK(std::isfinite(back.floats[0].rect.x));
}

TEST_CASE("parse of a 5000-panel layout keeps every panel once") {
    std::string text = "dock 1\nmain\n  split horizontal";
    for (int s = 0; s < 50; ++s) text += " 0.0200";
    text += "\n";
    for (int s = 0; s < 50; ++s) {
        text += "    tabs\n";
        for (int p = 0; p < 100; ++p) text += "      panel p" + std::to_string(s * 100 + p) + "\n";
    }
    const DockLayout l = parseOk(text);
    for (int i = 0; i < 5000; ++i) CHECK(wb::findDockPanel(l, "p" + std::to_string(i)).has_value());
    const std::string out = wb::serializeDockLayout(l);
    int panels = 0;
    for (std::size_t at = out.find("panel "); at != std::string::npos; at = out.find("panel ", at + 1)) ++panels;
    CHECK(panels == 5000);

    // Operations on it stay correct: move the last panel to the first stack's front.
    DockLayout m = l;
    REQUIRE(wb::dockPanelAt(m, "p4999", stackOf(m, "p0"), DockSide::Center, 0));
    CHECK(wb::findDockPanel(m, "p4999")->index == 0);
    CHECK(m.main.children.size() == 50);
}

TEST_CASE("warnings never crowd out the error that refused a parse") {
    std::string text = "dock 1\nmain\n  tabs\n    panel a\n";
    for (int i = 0; i < 120; ++i) text += "gizmo " + std::to_string(i) + "\n";
    text += "panel stray\n";
    std::vector<wb::DockParseError> errors;
    CHECK_FALSE(wb::parseDockLayout(text, &errors).has_value());
    REQUIRE(errorCount(errors) == 1);
    CHECK(errors.back().line == 125);
    CHECK_FALSE(errors.back().warning);
    CHECK(errors.size() == 101);  // 100 warnings kept, then the error
}

TEST_CASE("a tiny positive weight round-trips") {
    DockLayout l = parseOk("dock 1\nmain\n  tabs\n    panel a\n");
    for (int i = 0; i < 5; ++i)
        REQUIRE(wb::dockPanelAt(l, "p" + std::to_string(i), stackOf(l, "a"), DockSide::Right, kEnd, 0.95f));
    const std::string text = wb::serializeDockLayout(l);
    CHECK(text.find(" 0.0000") == std::string::npos);
    const DockLayout back = parseOk(text);
    REQUIRE(back.main.weights.size() == l.main.weights.size());
    CHECK(back.main.weights[0] == doctest::Approx(0.0001f).epsilon(0.01));
    CHECK(back.main.weights[0] < 0.001f);
    // The panes keep their order of size (before the floor, a 0.0000 read back as the mean).
    for (std::size_t i = 0; i + 1 < back.main.weights.size(); ++i)
        CHECK(back.main.weights[i] <= back.main.weights[i + 1]);
    // Rounding to four decimals then renormalising settles after one round.
    const std::string again = wb::serializeDockLayout(back);
    CHECK(wb::serializeDockLayout(parseOk(again)) == again);
}

TEST_CASE("a newer version skips an unknown child kind of a split with its weight") {
    std::vector<wb::DockParseError> errors;
    auto l = wb::parseDockLayout("dock 2\nmain\n  split horizontal 0.25 0.5 0.25\n    tabs\n      panel a\n"
                                 "    grid 3x3\n      cell x\n    tabs\n      panel b\n",
                                 &errors);
    REQUIRE(l.has_value());
    CHECK(errorCount(errors) == 0);
    REQUIRE(errors.size() == 2);
    CHECK(errors[1].line == 6);
    CHECK(errors[1].warning);
    REQUIRE(l->main.children.size() == 2);
    CHECK(l->main.weights[0] == doctest::Approx(0.5f));
    CHECK(l->main.weights[1] == doctest::Approx(0.5f));
    // Version 1 does not take an unknown line for a child: the count must match the nodes.
    errors.clear();
    CHECK_FALSE(wb::parseDockLayout("dock 1\nmain\n  split horizontal 0.25 0.5 0.25\n    tabs\n      panel a\n"
                                    "    grid 3x3\n    tabs\n      panel b\n",
                                    &errors)
                    .has_value());
    CHECK(errorCount(errors) == 1);
}

TEST_CASE("a second main is an error even after an empty one") {
    std::vector<wb::DockParseError> errors;
    CHECK_FALSE(wb::parseDockLayout("dock 1\nmain\nmain\n  tabs\n    panel a\n", &errors).has_value());
    REQUIRE(errorCount(errors) == 1);
    CHECK(errors[0].line == 3);
}

TEST_CASE("a backslash at the end of an unterminated string reports it unterminated") {
    std::vector<wb::DockParseError> errors;
    CHECK_FALSE(wb::parseDockLayout("dock 1\nmain\n  tabs\n    panel \"ab\\\n", &errors).has_value());
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].line == 4);
    CHECK(errors[0].message == "unterminated string");
    // Too many digits is an error too.
    errors.clear();
    CHECK_FALSE(wb::parseDockLayout("dock 1\nfloat x=123456789012345678901 y=0 w=1 h=1\n  tabs\n    panel a\n",
                                    &errors)
                    .has_value());
    REQUIRE(errorCount(errors) == 1);
    CHECK(errors[0].line == 2);
}

TEST_CASE("operations refuse bad sides, bad float docks and too deep float docks, unchanged") {
    DockLayout l = sample();
    const std::string before = wb::serializeDockLayout(l);
    CHECK_FALSE(wb::dockPanelAt(l, "x", stackOf(l, "scene"), static_cast<DockSide>(42)));
    CHECK_FALSE(wb::dockFloatAt(l, 0, stackOf(l, "scene"), static_cast<DockSide>(-1)));
    CHECK_FALSE(wb::dockFloatAt(l, 0, l.main.id, DockSide::Center));
    CHECK_FALSE(wb::dockFloatAt(l, 0, 999999, DockSide::Left));
    CHECK(wb::serializeDockLayout(l) == before);

    // A `current` that is not among the ids: the first id.
    REQUIRE(wb::dockPanelsAt(l, std::vector<std::string>{"m", "n"}, stackOf(l, "console"), DockSide::Right, kEnd,
                             0.5f, "elsewhere"));
    CHECK(node(l, stackOf(l, "m")).current == "m");

    // Docking a float whose tree would go past the depth limit is refused.
    DockLayout d;
    wb::normalizeDock(d);
    REQUIRE(wb::dockPanelAt(d, "p0", d.main.id, DockSide::Center));
    for (int i = 1; i < wb::kMaxDockDepth; ++i)
        REQUIRE(wb::dockPanelAt(d, "p" + std::to_string(i), stackOf(d, "p" + std::to_string(i - 1)),
                                i % 2 ? DockSide::Right : DockSide::Bottom));
    REQUIRE(wb::floatDockPanel(d, "f0", {0, 0, 50, 50}));
    REQUIRE(wb::dockPanelAt(d, "f1", d.floats[0].root.id, DockSide::Bottom));
    const std::string deep = wb::serializeDockLayout(d);
    const std::string last = "p" + std::to_string(wb::kMaxDockDepth - 1);
    const DockSide wrap = wb::kMaxDockDepth % 2 ? DockSide::Right : DockSide::Bottom;
    CHECK_FALSE(wb::dockFloatAt(d, 0, stackOf(d, last), wrap));
    CHECK(wb::serializeDockLayout(d) == deep);
}

TEST_CASE("moving every panel of a split to a side of that split is refused") {
    DockLayout l = sample();
    const wb::DockNodeId vertical = l.main.children[1].id;
    const std::string before = wb::serializeDockLayout(l);
    const std::vector<std::string> all{"scene", "game", "console"};
    CHECK_FALSE(wb::dockPanelsAt(l, all, vertical, DockSide::Left));
    CHECK(wb::serializeDockLayout(l) == before);
    // Some of them is fine.
    CHECK(wb::dockPanelsAt(l, std::vector<std::string>{"scene", "game"}, vertical, DockSide::Left));
}
