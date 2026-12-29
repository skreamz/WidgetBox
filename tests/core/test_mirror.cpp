// Every widget of widgetbox::core laid out right to left is the exact reflection of the widget laid
// out left to right: its place, its parts, what is drawn, what a screen reader is given and where it
// takes the pointer. How that is checked is in tests/core/mirror_stage.hpp.
//
// A new widget needs a scenario here that shows it, or a line with the reason in kNotMirrored.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "marked_language.hpp"  // widgetClasses
#include "mirror_stage.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using wb::Color;
using wb::Rect;
using wb::Vec2;
using wb::test::mirror::Stage;

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

}  // namespace

// Its child fills the width: a column does not mirror a narrower one yet.
MIRROR_CASE(panel, "a panel") {
    auto& panel = s.col.add<wb::Panel>();
    int presses = 0;
    auto& inside = panel.add<wb::Panel>();
    inside.layout().preferred.h = 40;
    inside.setInteractive(true);
    const auto count = inside.activated.connect([&] { ++presses; });
    s.check("with a panel inside");
    const Rect r = inside.bounds();
    s.probe("the panel inside", {{r.x + 6, r.y + 6}, {r.x + 6, r.y - 2}}, [&] { return std::to_string(presses); });
    s.same("it was pressed", std::to_string(presses > 0));
    CHECK(presses > 0);
}

namespace {

// Widget classes that keep their places right to left, and why.
struct NotMirrored {
    std::string_view type, reason;
};
constexpr NotMirrored kNotMirrored[] = {
    {"AnchorSlot", "stands at a point of the game's world"},
    {"Compass", "shows real directions"},
    {"Crosshair", "marks the real aim, in the middle"},
    {"Minimap", "shows real places"},
    {"TouchButton", "lies under a real thumb"},
    {"TouchControls", "lies under real thumbs"},
    {"TransientLayer", "draws at points the game gives"},
    {"VirtualStick", "lies under a real thumb, and moves as it does"},
    {"Widget", "draws nothing and places no children: an app's own widget asks mirrored()"},
    {"WorldAnchorLayer", "places its slots at points of the game's world"},
    {"WorldScreenRoot", "a Canvas, which keeps its places unless asked"},
};

// Widget classes that are visible under another name only.
struct SeenAs {
    std::string_view type, seenAs, reason;
};
constexpr SeenAs kSeenAs[] = {
    {"BoxLayout", "Panel", "the base of Row, Column and Panel"},
    {"ItemView", "ListView", "the base of the views"},
    {"Toggle", "Checkbox", "the base of Checkbox, Radio and Switch"},
    {"ViewItem", "ListRow", "its typeName says which view it is a row of"},
};

// Widget classes that do not mirror yet, and the task of batch 11c that does it.
struct NotYet {
    std::string_view type;
    int task;
};
constexpr NotYet kNotYet[] = {
    {"Canvas", 2},       {"Column", 2},       {"FlowGrid", 2},     {"Grid", 2},
    {"Row", 2},          {"Spacer", 2},       {"Splitter", 2},
    {"BindingButton", 3}, {"Button", 3},      {"ButtonPrompt", 3}, {"Checkbox", 3},
    {"Counter", 3},      {"Image", 3},        {"Label", 3},        {"ProgressBar", 3},
    {"Radio", 3},        {"Separator", 3},    {"Slider", 3},       {"Switch", 3},
    {"Toggle", 3},       {"ValueBar", 3},
    {"ScrollArea", 4},
    {"Menu", 5},         {"MenuBar", 5},      {"MenuBarItem", 5},  {"MenuItem", 5},
    {"Popup", 5},
    {"ComboBox", 6},     {"DragLabel", 6},    {"Dropdown", 6},     {"NumberField", 6},
    {"TextField", 6},
    {"TextEdit", 7},     {"TextFindBar", 7},
    {"GridView", 8},     {"ItemView", 8},     {"ListView", 8},     {"TreeView", 8},
    {"ViewItem", 8},
    {"TableBody", 9},    {"TableHeader", 9},  {"TableView", 9},
    {"TabBar", 10},      {"TabView", 10},     {"ToolButton", 10},  {"Toolbar", 10},
    {"ToolbarOverflow", 10},
    {"DockArea", 11},    {"DockFrame", 11},   {"DockPanel", 11},   {"DockSpace", 11},
    {"DockStack", 11},
    {"Calendar", 12},    {"ColorButton", 12}, {"ColorPicker", 12}, {"DateField", 12},
    {"PropertyCategory", 12}, {"PropertyGrid", 12}, {"PropertyRow", 12}, {"TimeField", 12},
    {"Dialog", 13},      {"FileDialog", 13},  {"ScreenStack", 13}, {"Toast", 13},
};

}  // namespace

TEST_CASE("mirror: every widget has a scenario or a reason") {
    std::set<std::string> seen;
    for (const auto& scenario : wb::test::mirror::scenarios())
        seen.merge(wb::test::mirror::play(scenario.play).types);
    std::set<std::string> classes = wb::test::marked::widgetClasses(WB_INCLUDE_DIR);
    CHECK(classes.size() > 50);  // the headers were read
    for (const NotMirrored& n : kNotMirrored) {
        CAPTURE(n.type);
        CHECK_FALSE(n.reason.empty());
        CHECK_MESSAGE(classes.erase(std::string(n.type)) == 1, "no such widget: take it out of kNotMirrored");
    }
    for (const NotYet& n : kNotYet) {
        CAPTURE(n.type);
        CAPTURE(n.task);
        CHECK_MESSAGE(classes.erase(std::string(n.type)) == 1,
                      "no such widget, or it is in kNotMirrored too: take it out of kNotYet");
    }
    for (const SeenAs& n : kSeenAs) {
        CAPTURE(n.type);
        if (classes.erase(std::string(n.type)) == 0) continue;  // not yet
        CHECK_MESSAGE(seen.contains(std::string(n.seenAs)), "no scenario shows it as " << n.seenAs);
    }
    for (const std::string& type : classes) {
        CAPTURE(type);
        CHECK_MESSAGE(seen.contains(type), "a widget without a scenario in this file");
    }
}

// --- the test of the test ---

namespace {

enum class Wrong { Nothing, Place, Shape, Text, Colors, Part, Hit, Wheel };

// A box at the left with a mark, a text, two colours and an accessibility part, which mirrors itself but for
// the one thing that is wrong.
struct Probe : wb::Widget {
    Wrong wrong = Wrong::Nothing;
    int hits = 0;
    float scrolled = 0;  // from the start
    Probe() { setInteractive(true); }

    Rect turned(Rect r, Wrong as) const { return wrong == as ? r : mirrored(r); }
    Rect part(float x, float w) const { return {bounds().x + x, bounds().y, w, bounds().h}; }
    std::string_view typeName() const override { return "Probe"; }
    WB_TEST_NOINLINE wb::Size measure(wb::Size) override { return {200, 20}; }
    WB_TEST_NOINLINE void paint(wb::Painter& p) override {
        p.fillRect(turned(part(4, 10), Wrong::Shape), Color{255, 0, 0, 255});
        const Rect word = turned(part(40, measureText("abcd").w), Wrong::Text);
        drawTextAt(p, "abcd", {word.x, word.y});
        p.fillRect(turned(part(100, 10), Wrong::Colors), Color{0, 255, 0, 255});
        p.fillRect(turned(part(110, 10), Wrong::Colors), Color{0, 0, 255, 255});
    }
    WB_TEST_NOINLINE bool handleEvent(const wb::Event& e) override {
        if (const auto* s = std::get_if<wb::ScrollEvent>(&e)) {
            const bool turn = layoutDirection() == wb::LayoutDirection::RightToLeft && wrong != Wrong::Wheel;
            scrolled += turn ? -s->delta.x : s->delta.x;
            return true;
        }
        const auto* p = std::get_if<wb::PointerEvent>(&e);
        if (!p || p->action != wb::PointerAction::Down) return false;
        if (turned(part(4, 10), Wrong::Hit).contains(p->pos)) ++hits;
        return true;
    }
    int accessibilityPartCount() const override { return 1; }
    void describeAccessibilityPart(int, wb::AccessInfo& out) const override {
        out.role = wb::AccessRole::Button;
        out.name = "mark";
    }
    Rect accessibilityPartRect(int) const override { return turned(part(4, 10), Wrong::Part); }
};

// Places its Probe at its left, or at the reflected place.
struct Holder : wb::Widget {
    bool mirrors = true;
    std::string_view typeName() const override { return "Holder"; }
    WB_TEST_NOINLINE wb::Size measure(wb::Size) override { return {640, 20}; }
    WB_TEST_NOINLINE void arrange(Rect r) override {
        Widget::arrange(r);
        const Rect at{r.x + 20, r.y, 200, 20};
        for (const auto& c : children()) c->arrangeCached(mirrors ? mirrored(at) : at);
    }
};

std::vector<std::string> faultsWith(Wrong wrong) {
    return wb::test::mirror::play([wrong](Stage& s) {
               auto& holder = s.col.add<Holder>();
               holder.mirrors = wrong != Wrong::Place;
               auto& probe = holder.add<Probe>();
               probe.wrong = wrong;
               s.check("shown");
               s.probe("the mark", {probe.part(4, 10).center(), probe.part(150, 10).center()},
                       [&] { return std::to_string(probe.hits) + " " + std::to_string(static_cast<int>(probe.scrolled)); });
           })
        .faults;
}

bool anyHas(const std::vector<std::string>& lines, std::string_view what) {
    return std::ranges::any_of(lines, [&](const std::string& l) { return l.find(what) != std::string::npos; });
}
// The only fault: a mark that is drawn, or told, where it is left to right.
void checkOne(Wrong wrong, std::string_view expected) {
    const std::vector<std::string> got = faultsWith(wrong);
    REQUIRE(got.size() == 1);
    CHECK(got[0] == expected);
}

}  // namespace

TEST_CASE("mirror: the comparison passes a true reflection") {
    for (const std::string& f : faultsWith(Wrong::Nothing)) FAIL_CHECK(f);
}

TEST_CASE("mirror: the comparison reports what is not reflected") {
    SUBCASE("a widget's place") {
        const std::vector<std::string> got = faultsWith(Wrong::Place);
        REQUIRE_FALSE(got.empty());
        CHECK(got[0] == "\"shown\": Probe (Column[0] > Holder[0] > Probe[0]): {x 20, y 0, w 200, h 20} left to right, so "
                        "{x 420, y 0, w 200, h 20} right to left, but it is at {x 20, y 0, w 200, h 20}");
        CHECK(anyHas(got, "node Button \"mark\""));
        CHECK(anyHas(got, "the text \"abcd\""));
    }
    SUBCASE("a drawn shape") {
        checkOne(Wrong::Shape,
                 "\"shown\": a shape on Probe (Column[0] > Holder[0] > Probe[0]): {x 24, y 0, w 10, h 20} left to right, "
                 "so {x 606, y 0, w 10, h 20} right to left, but it is drawn at {x 424, y 0, w 10, h 20}");
    }
    SUBCASE("a text") {
        const std::vector<std::string> got = faultsWith(Wrong::Text);
        REQUIRE(got.size() == 1);
        CHECK(anyHas(got, "the text \"abcd\" on Probe"));
    }
    SUBCASE("two boxes of one size that keep their colours in place") {
        const std::vector<std::string> got = faultsWith(Wrong::Colors);
        CHECK(got.size() == 2);
        CHECK(anyHas(got, "a shape on Probe"));
    }
    SUBCASE("an accessibility part") {
        checkOne(Wrong::Part,
                 "\"shown\": node Button \"mark\", part 1 of Probe (Column[0] > Holder[0] > Probe[0]): {x 24, y 0, w 10, "
                 "h 20} left to right, so {x 606, y 0, w 10, h 20} right to left, but it is at {x 424, y 0, w 10, h 20}");
    }
    SUBCASE("where a press lands") {
        const std::vector<std::string> got = faultsWith(Wrong::Hit);
        CHECK(anyHas(got, "\"the mark, point 0, after a press\": \"1 0\" left to right, \"0 0\" right to left"));
    }
    SUBCASE("the wheel's side") {
        CHECK(anyHas(faultsWith(Wrong::Wheel), "after the wheel to the end side"));
    }
}

TEST_CASE("mirror: the comparison reports a scenario that shows nothing or goes different ways") {
    using wb::test::mirror::play;
    CHECK(anyHas(play([](Stage&) {}).faults, "nothing was drawn"));
    CHECK(anyHas(play([](Stage& s) { s.check("empty"); }).faults, "nothing was drawn"));
    const auto got = play([](Stage& s) {
                         s.col.add<wb::Panel>().layout().preferred.h = 20;
                         if (s.rtl()) s.col.add<wb::Panel>();
                         s.check("one more");
                         if (!s.rtl()) s.check("only left to right");
                     }).faults;
    CHECK(anyHas(got, "widgets differ: "));
    CHECK(anyHas(got, "2 steps left to right, 1 right to left"));
    wb::test::mirror::Shot one, two;
    one.width = two.width = 640;
    one.widgets = {{"A", {0, 0, 640, 10}, {}, {}}, {"B", {0, 10, 640, 10}, {}, {}}};
    two.widgets = {one.widgets[0]};
    CHECK(wb::test::mirror::faults(one, two, 0.02f) ==
          std::vector<std::string>{"2 widgets left to right, 1 right to left; the first without a partner is B"});
}

TEST_CASE("mirror: boxes are the connected pieces of the draw list") {
    wb::DrawList list;
    const auto quad = [&](Rect r, Vec2 uv, std::uint32_t color) {
        const auto first = static_cast<std::uint32_t>(list.vertices.size());
        for (const Vec2 p : {Vec2{r.x, r.y}, Vec2{r.x + r.w, r.y}, Vec2{r.x + r.w, r.y + r.h}, Vec2{r.x, r.y + r.h}})
            list.vertices.push_back({p, uv, color});
        for (const std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) list.indices.push_back(first + i);
        return first;
    };
    const auto command = [&](wb::Effect effect, Rect clip) {
        wb::DrawCmd c;
        c.effect = effect;
        c.clip = clip;
        for (const wb::DrawCmd& before : list.commands) c.indexOffset += before.indexCount;
        c.indexCount = static_cast<std::uint32_t>(list.indices.size()) - c.indexOffset;
        list.commands.push_back(c);
    };
    const Rect all{0, 0, 1000, 1000};
    // Two quads apart, then two joined by a triangle.
    quad({0, 0, 10, 10}, {}, 0xFF0000FFu);
    quad({10, 0, 10, 10}, {}, 0xFF0000FFu);
    const std::uint32_t a = quad({40, 0, 10, 10}, {}, 0xFF0000FFu), b = quad({60, 0, 10, 10}, {}, 0xFF0000FFu);
    for (const std::uint32_t i : {a, a + 1, b}) list.indices.push_back(i);
    command(wb::Effect::Solid, all);
    // One text twice, two glyphs each, then a glyph half cut away, and one cut away whole.
    constexpr float kText = wb::test::mirror::StageFont::kFirst;
    for (const float x : {100.f, 200.f}) {
        quad({x, 0, 8, 10}, {kText, 0}, 0xFFFFFFFFu);
        quad({x + 8, 0, 8, 10}, {kText, 1}, 0xFFFFFFFFu);
    }
    command(wb::Effect::Textured, all);
    quad({300, 0, 8, 10}, {kText, 0}, 0xFFFFFFFFu);
    quad({308, 0, 8, 10}, {kText, 1}, 0xFFFFFFFFu);
    command(wb::Effect::Textured, {0, 0, 304, 1000});

    const auto items = wb::test::mirror::drawnItems(list, 2, {"hi"});
    REQUIRE(items.size() == 6);
    CHECK(items[0].rect == Rect{0, 0, 5, 5});
    CHECK(items[1].rect == Rect{5, 0, 5, 5});
    CHECK(items[2].rect == Rect{20, 0, 15, 5});
    CHECK(items[2].what == "a shape");
    CHECK(items[3].rect == Rect{50, 0, 8, 5});
    CHECK(items[3].what == "the text \"hi\"");
    CHECK(items[4].rect == Rect{100, 0, 8, 5});
    CHECK(items[5].rect == Rect{150, 0, 2, 5});
}
