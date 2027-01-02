// Every widget of widgetbox::core laid out right to left is the exact reflection of the widget laid
// out left to right: its place, its parts, what is drawn, what a screen reader is given and where it
// takes the pointer. How that is checked is in tests/core/mirror_stage.hpp.
//
// A new widget needs a scenario here that names it (MIRROR_CASE), or a line with the reason in kNotMirrored.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <set>
#include <span>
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

// Widget classes that are visible under another name only, which is the one a scenario covers.
struct SeenAs {
    std::string_view type, seenAs, reason;
};
constexpr SeenAs kSeenAs[] = {
    {"BoxLayout", "Panel", "the base of Row, Column and Panel"},
    {"FileDialog", "Dialog", "its typeName is Dialog's, whose theme rules it takes"},
    {"ItemView", "ListView", "the base of the views"},
    {"Toggle", "Checkbox", "the base of Checkbox, Radio and Switch"},
    {"ViewItem", "ListRow", "its typeName says which view it is a row of"},
};

// What is wrong with the lists above for the widget classes `classes`, when the scenarios are about
// `covered` (typeName()s). A line for each fault.
std::vector<std::string> coverageFaults(std::set<std::string> classes, const std::set<std::string>& covered,
                                        std::span<const NotMirrored> notMirrored, std::span<const SeenAs> seenAs) {
    std::vector<std::string> out;
    const std::set<std::string> known = classes;
    const auto take = [&](std::string_view type, const std::string& list) {
        const std::string name(type);
        if (!known.contains(name)) out.push_back(name + " is in " + list + ", but there is no such widget");
        else if (classes.erase(name) == 0) out.push_back(name + " is in " + list + " and in a list before it");
        if (covered.contains(name)) out.push_back(name + " has a scenario: take it out of " + list);
    };
    for (const NotMirrored& n : notMirrored) {
        take(n.type, "kNotMirrored");
        if (n.reason.empty()) out.push_back(std::string(n.type) + " is in kNotMirrored without a reason");
    }
    std::set<std::string> names = known;  // that a scenario may be about
    for (const SeenAs& n : seenAs) {
        const std::string type(n.type), shown(n.seenAs);
        names.insert(shown);
        if (!known.contains(type)) out.push_back(type + " is in kSeenAs, but there is no such widget");
        if (!covered.contains(shown)) out.push_back(type + ": no scenario is about " + shown + ", as which it is seen");
        classes.erase(type);
    }
    for (const std::string& type : classes)
        if (!covered.contains(type)) out.push_back(type + ": no scenario in this file is about it");
    for (const std::string& name : covered)
        if (!names.contains(name)) out.push_back("a scenario is about " + name + ", which is no widget");
    return out;
}

}  // namespace

TEST_CASE("mirror: every widget has a scenario or a reason") {
    std::set<std::string> covered;
    for (const auto& scenario : wb::test::mirror::scenarios())
        for (const std::string_view type : scenario.covers) covered.insert(std::string(type));
    const std::set<std::string> classes = wb::test::marked::widgetClasses(WB_INCLUDE_DIR);
    CHECK(classes.size() > 50);  // the headers were read
    for (const std::string& f : coverageFaults(classes, covered, kNotMirrored, kSeenAs)) FAIL_CHECK(f);
}

// --- the test of the test ---

namespace {

enum class Wrong { Nothing, Place, Shape, Text, CutText, Line, Colors, Part, Hit, Wheel };

// A box at the left with a mark, texts, two colours and an accessibility part, which mirrors itself but for
// the one thing that is wrong. It draws its texts glyph by glyph: how drawText places one is not tested here.
struct Probe : wb::Widget {
    Wrong wrong = Wrong::Nothing;
    int hits = 0;
    bool shifted = false;  // the last press
    float scrolled = 0;  // from the start
    Probe() { setInteractive(true); }

    Rect turned(Rect r, Wrong as) const { return wrong == as ? r : mirrored(r); }
    Rect part(float x, float w) const { return {bounds().x + x, bounds().y, w, bounds().h}; }
    std::string_view typeName() const override { return "Probe"; }
    WB_TEST_NOINLINE wb::Size measure(wb::Size) override { return {240, 40}; }
    WB_TEST_NOINLINE void paint(wb::Painter& p) override {
        p.fillRect(turned(part(4, 10), Wrong::Shape), Color{255, 0, 0, 255});
        const auto shaped = [this](std::string_view t) { return context()->fonts().shape(t, "", 14, 1, {}); };
        const Color white{255, 255, 255, 255};
        const wb::GlyphRun word = shaped("abcd");
        const Rect at = turned(part(40, word.size.w), Wrong::Text);
        p.glyphRun(word, {at.x, at.y}, white);
        // Too wide for its box: right to left it is cut at the left.
        const Rect box = mirrored(part(130, 40));
        const wb::GlyphRun wide = shaped("a wide text");
        p.pushClip(box);
        p.glyphRun(wide, {wrong == Wrong::CutText ? box.x : mirrored(part(130, wide.size.w)).x, box.y}, white);
        p.popClip();
        // Two lines, the second shorter.
        wb::GlyphRun lines = shaped("long\nab");
        const float second = lines.dst.back().x + lines.dst.back().w;
        if (wrong != Wrong::Line && layoutDirection() == wb::LayoutDirection::RightToLeft)
            for (Rect& g : lines.dst)
                if (g.y > lines.dst.front().y) g.x += lines.size.w - second;
        const Rect block = mirrored(part(180, lines.size.w));
        p.glyphRun(lines, {block.x, block.y}, white);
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
        shifted = p->mods.shift;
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
    WB_TEST_NOINLINE wb::Size measure(wb::Size) override { return {640, 40}; }
    WB_TEST_NOINLINE void arrange(Rect r) override {
        Widget::arrange(r);
        const Rect at{r.x + 20, r.y, 240, 40};
        for (const auto& c : children()) c->arrangeCached(mirrors ? mirrored(at) : at);
    }
};

void playProbe(Stage& s, Wrong wrong, std::string_view keepsStart = {}) {
    if (!keepsStart.empty()) s.keepsStart(keepsStart);
    auto& holder = s.col.add<Holder>();
    holder.mirrors = wrong != Wrong::Place;
    auto& probe = holder.add<Probe>();
    probe.wrong = wrong;
    s.check("shown");
    s.probe("the mark", {probe.part(4, 10).center(), probe.part(150, 10).center()},
            [&] { return std::to_string(probe.hits) + " " + std::to_string(static_cast<int>(probe.scrolled)); });
}
std::vector<std::string> faultsWith(Wrong wrong, std::string_view keepsStart = {}) {
    return wb::test::mirror::play([&](Stage& s) { playProbe(s, wrong, keepsStart); }).faults;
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

// About no widget of the library: the comparison passes a true reflection.
MIRROR_CASE(true_reflection, "a true reflection passes") { playProbe(s, Wrong::Nothing); }

TEST_CASE("mirror: the comparison reports what is not reflected") {
    SUBCASE("a widget's place") {
        const std::vector<std::string> got = faultsWith(Wrong::Place);
        REQUIRE_FALSE(got.empty());
        CHECK(got[0] == "\"shown\": Probe (Column[0] > Holder[0] > Probe[0]): {x 20, y 0, w 240, h 40} left to right, so "
                        "{x 380, y 0, w 240, h 40} right to left, but it is at {x 20, y 0, w 240, h 40}");
        CHECK(anyHas(got, "node Button \"mark\""));
        CHECK(anyHas(got, "the text \"abcd\""));
    }
    SUBCASE("a drawn shape") {
        checkOne(Wrong::Shape,
                 "\"shown\": a shape on Probe (Column[0] > Holder[0] > Probe[0]): {x 24, y 0, w 10, h 40} left to right, "
                 "so {x 606, y 0, w 10, h 40} right to left, but it is drawn at {x 384, y 0, w 10, h 40}");
    }
    SUBCASE("a text") {
        const std::vector<std::string> got = faultsWith(Wrong::Text);
        REQUIRE(got.size() == 1);
        CHECK(anyHas(got, "the text \"abcd\" on Probe"));
    }
    SUBCASE("a text that starts at the wrong side of its box and is cut at the other") {
        checkOne(Wrong::CutText,
                 "\"shown\": the text \"a wide text\" on Probe (Column[0] > Holder[0] > Probe[0]), with what its clip cuts "
                 "away: {x 150, y 0, w 88, h 16} left to right, so {x 402, y 0, w 88, h 16} right to left, but it is drawn "
                 "at {x 450, y 0, w 88, h 16}");
    }
    SUBCASE("a line of a text that stays at the left") {
        checkOne(Wrong::Line,
                 "\"shown\": the text \"long\nab\", line 2 on Probe (Column[0] > Holder[0] > Probe[0]): {x 200, y 16, w 16, "
                 "h 16} left to right, so {x 424, y 16, w 16, h 16} right to left, but it is drawn at {x 408, y 16, w 16, "
                 "h 16}");
    }
    SUBCASE("two boxes of one size that keep their colours in place") {
        const std::vector<std::string> got = faultsWith(Wrong::Colors);
        CHECK(got.size() == 2);
        CHECK(anyHas(got, "a shape on Probe"));
    }
    SUBCASE("an accessibility part") {
        checkOne(Wrong::Part,
                 "\"shown\": node Button \"mark\", part 1 of Probe (Column[0] > Holder[0] > Probe[0]): {x 24, y 0, w 10, "
                 "h 40} left to right, so {x 606, y 0, w 10, h 40} right to left, but it is at {x 384, y 0, w 10, h 40}");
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

TEST_CASE("mirror: a text that keeps its start is an exception a scenario names") {
    // CutText starts at the left of its box in both layouts, as an English label does.
    CHECK(faultsWith(Wrong::CutText).size() == 1);
    CHECK(faultsWith(Wrong::CutText, "a wide text").empty());
    // Reflected as a whole it is cut at the left, and loses its start.
    CHECK(faultsWith(Wrong::Nothing, "a wide text") ==
          std::vector<std::string>{
              "\"shown\": the text \"a wide text\" on Probe (Column[0] > Holder[0] > Probe[0]), with what its clip cuts "
              "away (it keeps its start): {x 150, y 0, w 88, h 16} left to right, so {x 450, y 0, w 88, h 16} right to "
              "left, but it is drawn at {x 402, y 0, w 88, h 16}"});
    // It excuses no other text, and must be needed.
    CHECK(faultsWith(Wrong::CutText, "abcd").size() == 2);
    CHECK(faultsWith(Wrong::Nothing, "abcd") ==
          std::vector<std::string>{"keepsStart(): the text \"abcd\" is cut at the side at no check(): take it out"});

    // A Hebrew text starts at the right of its box in both layouts. What is left of it is reflected too.
    using wb::test::mirror::Item;
    const auto faults = [](Rect visible, Rect whole) {
        wb::test::mirror::Shot ltr, rtl;
        ltr.width = rtl.width = 640;
        const auto item = [](Rect r, Rect all) {
            Item i;
            i.what = "the text";
            i.rect = r;
            i.whole = all;
            i.keepsStart = true;
            return i;
        };
        ltr.drawn = {item({20, 0, 40, 16}, {-20, 0, 80, 16})};
        rtl.drawn = {item(visible, whole)};
        return wb::test::mirror::faults(ltr, rtl, 0.02f).size();
    };
    CHECK(faults({580, 0, 40, 16}, {540, 0, 80, 16}) == 0);
    CHECK(faults({580, 0, 40, 16}, {580, 0, 80, 16}) == 1);  // its start is cut away
    CHECK(faults({20, 0, 40, 16}, {-20, 0, 80, 16}) == 1);   // the box did not move
}

TEST_CASE("mirror: what a widget with a scale of its own draws is another exception a scenario names") {
    // A widget whose place mirrors, and two colours and a text in it that do not, or do.
    struct Scale : wb::Widget {
        bool turns = false;
        std::string_view typeName() const override { return "Scale"; }
        WB_TEST_NOINLINE wb::Size measure(wb::Size) override { return {40, 20}; }
        WB_TEST_NOINLINE void paint(wb::Painter& p) override {
            const auto part = [this](float x) {
                const Rect r{bounds().x + x, bounds().y, 20, bounds().h};
                return turns ? mirrored(r) : r;
            };
            p.fillRect(part(0), Color{255, 0, 0, 255});
            p.fillRect(part(20), Color{0, 0, 255, 255});
        }
    };
    const auto faults = [](bool turns, bool named) {
        return wb::test::mirror::play([=](Stage& s) {
                   auto& row = s.col.add<wb::Row>();
                   auto& scale = row.add<Scale>();
                   scale.turns = turns;
                   if (named) s.keepsInside(scale);
                   s.check("shown");
               }).faults.size();
    };
    CHECK(faults(true, false) == 0);
    CHECK(faults(false, false) == 2);
    CHECK(faults(false, true) == 0);
    CHECK(faults(true, true) == 2);

    // It excuses what the widget draws, not what its parent draws around it: a frame that reaches 14 before
    // the widget and 6 after it, so that the frame's middle lies on the widget.
    struct Framed : wb::Widget {
        bool turns = true;
        std::string_view typeName() const override { return "Framed"; }
        WB_TEST_NOINLINE wb::Size measure(wb::Size) override { return {60, 20}; }
        WB_TEST_NOINLINE void arrange(Rect r) override {
            Widget::arrange(r);
            for (const auto& c : children()) c->arrangeCached(mirrored({r.x + 14, r.y, 40, 20}));
        }
        WB_TEST_NOINLINE void paint(wb::Painter& p) override {
            const Rect frame = bounds();
            const Rect inner = children()[0]->bounds();
            const Rect at{inner.x - 14, frame.y, 60, frame.h};
            p.fillRect(turns ? frame : at, Color{90, 90, 90, 255});
        }
    };
    const auto framed = [](bool frameTurns) {
        return wb::test::mirror::play([=](Stage& s) {
                   auto& frame = s.col.add<wb::Row>().add<Framed>();
                   frame.turns = frameTurns;
                   s.keepsInside(frame.add<Scale>());
                   s.check("shown");
               }).faults;
    };
    CHECK(framed(true).empty());
    const std::vector<std::string> got = framed(false);
    REQUIRE(got.size() == 1);
    CHECK(anyHas(got, "a shape on "));

    // It must be needed: a named widget that no check() shows is a fault.
    const auto hidden = [](bool shown) {
        return wb::test::mirror::play([=](Stage& s) {
                   auto& row = s.col.add<wb::Row>();
                   row.add<Scale>().turns = true;
                   auto& scale = row.add<Scale>();
                   scale.setVisible(shown, wb::Transition::Immediate);
                   s.keepsInside(scale);
                   s.check("shown");
               }).faults;
    };
    CHECK(hidden(true).empty());
    CHECK(hidden(false) == std::vector<std::string>{
                               "keepsInside(): Scale (Column[0] > Row[0] > Scale[1]) draws nothing at any check(): take it out"});
}

TEST_CASE("mirror: the comparison reports a scenario that tests nothing") {
    using wb::test::mirror::play;
    SUBCASE("it looks the same in both directions") {
        const auto got = play([](Stage& s) {
                             s.col.add<wb::Panel>().layout().preferred.h = 20;
                             s.check("a panel as wide as the window");
                         }).faults;
        REQUIRE(got.size() == 1);
        CHECK(got[0].starts_with("every check() looks the same in both directions"));
    }
    const auto probeAt = [](Vec2 p, bool nothing) {
        return play([&](Stage& s) {
                   auto& probe = s.col.add<Holder>().add<Probe>();
                   s.check("shown");
                   const auto hits = [&] { return std::to_string(probe.hits); };
                   if (nothing) s.probeNothing("a point", {p}, hits);
                   else s.probe("a point", {p}, hits);
               }).faults;
    };
    const Vec2 onMark{29, 10}, away{300, 300};
    SUBCASE("a probe that reaches nothing") {
        CHECK(probeAt(onMark, false).empty());
        CHECK(probeAt(away, false) ==
              std::vector<std::string>{"\"a point\": no input at its points changed the state from \"0\", so nothing was "
                                       "tested (probeNothing() says that nothing should)"});
    }
    SUBCASE("a probe that should reach nothing, and does") {
        CHECK(probeAt(away, true).empty());
        CHECK(probeAt(onMark, true) ==
              std::vector<std::string>{"\"a point\": input that should do nothing changed the state, which was \"0\""});
    }
}

TEST_CASE("mirror: a scenario must show the widgets it is about") {
    using wb::test::mirror::judge;
    const auto show = [](Stage& s) {
        s.col.add<Holder>().add<Probe>();
        s.check("shown");
    };
    CHECK(judge({"a probe", show, {"Probe", "Holder"}}).empty());
    // The column is the stage's own.
    CHECK(judge({"a probe", show, {"Probe", "Column", "Widget"}}) ==
          std::vector<std::string>{"it is about Column, which is visible at no check()",
                                   "it is about Widget, which is visible at no check()"});
    CHECK(judge({"a column", [](Stage& s) {
                     s.col.add<wb::Column>().add<Holder>().add<Probe>();
                     s.check("shown");
                 }, {"Column"}}).empty());
}

TEST_CASE("mirror: the lists of widgets are checked against the scenarios") {
    using Lines = std::vector<std::string>;
    const NotMirrored still[] = {{"Compass", "real directions"}};
    const SeenAs as[] = {{"Base", "Row", "a base"}};
    const std::set<std::string> classes{"Compass", "Base", "Row"};
    CHECK(coverageFaults(classes, {"Row"}, still, as).empty());
    auto more = classes;
    more.insert("New");  // also when a scenario shows it inside a Row
    CHECK(coverageFaults(more, {"Row"}, still, as) == Lines{"New: no scenario in this file is about it"});
    CHECK(coverageFaults(classes, {"Row", "Compass"}, still, as) ==
          Lines{"Compass has a scenario: take it out of kNotMirrored"});
    CHECK(coverageFaults(classes, {}, still, as) ==
          Lines{"Base: no scenario is about Row, as which it is seen", "Row: no scenario in this file is about it"});
    CHECK(coverageFaults(classes, {"Row", "Rwo"}, still, as) == Lines{"a scenario is about Rwo, which is no widget"});
    const NotMirrored gone[] = {{"Compass", "real directions"}, {"Gone", "a reason"}, {"Row", ""}};
    CHECK(coverageFaults(classes, {"Row"}, gone, as) ==
          Lines{"Gone is in kNotMirrored, but there is no such widget", "Row has a scenario: take it out of kNotMirrored",
                "Row is in kNotMirrored without a reason"});
}

TEST_CASE("mirror: input goes to another window, with modifiers") {
    const auto r = wb::test::mirror::play([](Stage& s) {
        wb::Window& other = s.ctx.createWindow({.title = "Other", .size = {400, 300}});
        auto& probe = other.root().add<Holder>().add<Probe>();
        s.check("two windows");
        s.inputTo(other);
        s.press({29, 10}, 0, wb::PointerType::Mouse, {.shift = true});
        CHECK(probe.hits == 1);
        CHECK(probe.shifted);
        s.wheel({29, 10}, {1, 0});
        CHECK(probe.scrolled == 1);
        s.inputTo(s.win);
        s.press({29, 10});
        CHECK(probe.hits == 1);
    });
    for (const std::string& f : r.faults) FAIL_CHECK(f);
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

    const auto items = wb::test::mirror::drawnItems(list, 2, {"\"hi\""});
    REQUIRE(items.size() == 6);
    CHECK(items[0].rect == Rect{0, 0, 5, 5});
    CHECK(items[1].rect == Rect{5, 0, 5, 5});
    CHECK(items[2].rect == Rect{20, 0, 15, 5});
    CHECK(items[2].what == "a shape");
    CHECK(items[3].rect == Rect{50, 0, 8, 5});
    CHECK(items[3].what == "the text \"hi\"");
    CHECK(items[4].rect == Rect{100, 0, 8, 5});
    CHECK_FALSE(items[4].whole);
    CHECK(items[5].rect == Rect{150, 0, 2, 5});
    REQUIRE(items[5].whole);
    CHECK(*items[5].whole == Rect{150, 0, 8, 5});  // with the glyph that is cut away
}

// --- containers and the splitter ---

namespace {

// A box to see: a panel w x h with a border, at the start of its place.
wb::Panel& box(wb::Widget& parent, float w, float h) {
    auto& p = parent.add<wb::Panel>();
    p.setStylePatch(wb::StylePatch{.background = Color{40, 90, 160, 255}, .border = Color{250, 250, 250, 255}, .borderWidth = 1.f});
    p.layout().preferred = wb::Size{w, h};
    p.layout().crossAlign = wb::Align::Start;
    return p;
}

}  // namespace

MIRROR_CASE(boxes, "a row, a column, a panel and a spacer", "Row", "Column", "Panel", "Spacer") {
    auto& row = s.col.add<wb::Row>().setSpacing(6).setPadding({20, 4, 2, 0});
    box(row, 40, 30).layout().margin = {10, 0, 2, 0};
    row.add<wb::Spacer>(24);
    box(row, 80, 20).layout().crossAlign = wb::Align::End;
    row.add<wb::Spacer>();
    box(row, 30, 10);
    auto& column = s.col.add<wb::Column>().setSpacing(4).setPadding({30, 0, 0, 0});
    box(column, 60, 20);
    box(column, 100, 20).layout().crossAlign = wb::Align::End;
    auto& panel = s.col.add<wb::Panel>();
    panel.setStylePatch(wb::StylePatch{.padding = wb::Insets{24, 6, 4, 6}});
    box(panel, 50, 20);
    auto& tight = box(panel, 200, 20);  // its content is cut at the end
    for (auto* child : {&box(tight, 300, 10), &box(tight, 60, 4)}) child->layout().minSize.w = 300;
    s.check("packed at the start");
    row.setMainAlign(wb::MainAlign::End);
    row.children()[3]->setVisible(false, wb::Transition::Immediate);
    s.check("packed at the end");
}

MIRROR_CASE(grids, "a grid and a flow grid", "Grid", "FlowGrid") {
    auto& grid = s.col.add<wb::Grid>().setColumns({0, 1, 2}).setSpacing({8, 4});
    for (int i = 0; i < 3; ++i) box(grid, 40, 20).layout().gridColumn = i;
    auto& wide = box(grid, 90, 20);
    wide.layout().gridRow = 1;
    wide.layout().gridColumnSpan = 2;
    wide.layout().margin.left = 12;
    auto& flow = s.col.add<wb::FlowGrid>().setMinColumnWidth(150).setSpacing(10);
    for (int i = 0; i < 6; ++i) box(flow, 60, 16).layout().gridColumnSpan = 1 + i % 2;
    s.check("stretched");
    flow.setStretchColumns(false).setContentAlign(wb::Align::End);
    s.check("the columns at the end");
}

MIRROR_CASE(wrapping, "a row that wraps", "WrapRow") {
    auto& row = s.col.add<wb::WrapRow>().setSpacing(10).setLineSpacing(4).setPadding({20, 2, 6, 2});
    for (int i = 0; i < 9; ++i) box(row, static_cast<float>(60 + i * 37 % 90), 16).layout().margin.left = static_cast<float>(i % 3);
    s.check("packed at the start");
    row.children()[2]->layout().stretch = 1;
    row.setMainAlign(wb::MainAlign::End);
    s.check("packed at the end, one stretched");
}

MIRROR_CASE(canvas, "a canvas that is asked to", "Canvas") {
    auto& canvas = s.col.add<wb::Canvas>().setMirrored(true);
    canvas.layout().stretch = 1;
    box(canvas, 60, 40).layout().offsets = {16, 12, 0, 0};
    auto& band = box(canvas, 0, 0);
    band.layout().anchors = {0.5f, 0.5f, 1, 1};
    band.layout().offsets = {20, 0, -40, -10};
    s.check("anchors and offsets");
}

MIRROR_CASE(scrolling, "a scroll area", "ScrollArea") {
    s.ctx.setGestureSettings({.overscroll = wb::Overscroll::Off});
    // Both ways, in a gutter of its own at one side.
    auto& area = s.col.add<wb::ScrollArea>().setDirections(true, true).setSpacing(4);
    area.setScrollbarGutter(wb::ScrollbarGutter::Auto).setKeyboardScroll(wb::KeyboardScroll::Always);
    area.layout().preferred = wb::Size{260, 120};
    area.layout().crossAlign = wb::Align::Start;
    area.layout().margin = {12, 4, 0, 4};
    auto& row = area.add<wb::Row>().setSpacing(6);
    for (int i = 0; i < 9; ++i) box(row, i % 2 == 0 ? 50.f : 90.f, i % 2 == 0 ? 40.f : 60.f);
    box(area, 120, 300);
    area.add<wb::Label>("under the row").layout().crossAlign = wb::Align::Start;
    // Down only, with the room at both sides.
    auto& list = s.col.add<wb::ScrollArea>().setScrollbarGutter(wb::ScrollbarGutter::StableBothEdges);
    list.layout().preferred = wb::Size{180, 90};
    list.layout().crossAlign = wb::Align::Start;
    for (int i = 0; i < 5; ++i) box(list, 40.f + 20.f * static_cast<float>(i), 30);
    const auto offsets = [&] {
        const auto text = [](float v) { return std::to_string(std::lround(v * 10)); };
        return text(area.scrollOffset().x) + " " + text(area.scrollOffset().y) + " " + text(list.scrollOffset().y);
    };
    s.check("at the start");
    area.setScrollOffset({150, 40});
    list.setScrollOffset({0, 20});
    s.check("scrolled");
    const wb::Rect a = area.bounds();
    s.probe("the content", {a.center()}, offsets);
    s.probe("the bar below", {{a.x + 90, a.y + a.h - 5}, {a.x + a.w - 30, a.y + a.h - 5}}, offsets);
    s.probe("the bar beside", {{a.x + a.w - 5, a.y + 30}, {a.x + a.w - 5, a.y + 90}}, offsets);
    s.drag(a.center(), a.center() + wb::Vec2{-60, -10}, wb::PointerType::Touch);
    s.same("after a pan", offsets());
    area.focus();
    for (const wb::Key k : {wb::Key::Right, wb::Key::Right, wb::Key::Left, wb::Key::Down, wb::Key::PageDown}) {
        s.key(k);
        s.same("after a key", offsets());
    }
    s.pad(wb::GamepadButton::DPadRight);
    s.same("after the D-pad", offsets());
    s.check("after input");
    area.scrollToChild(*row.children()[8]);
    s.check("the last box revealed");
}

MIRROR_CASE(splitter, "a splitter", "Splitter") {
    auto& split = s.col.add<wb::Splitter>().setTabStop(true);
    split.layout().stretch = 1;
    for (int i = 0; i < 3; ++i) box(split, 100, 100).layout().minSize.w = 40;
    split.setSizes({100, 200, 328});
    s.check("at rest");
    const auto sizes = [&] {
        std::string out;
        for (const float v : split.sizes()) out += std::to_string(std::lround(v)) + " ";
        return out;
    };
    const Vec2 first{103, 100}, second{309, 100};
    s.probe("the first handle", {first}, sizes);
    s.drag(first, {60, 100}, wb::PointerType::Touch);
    s.same("after a touch", sizes());
    s.pointer(wb::PointerAction::Move, second);
    s.check("a handle hovered");
    s.pointer(wb::PointerAction::Down, second);
    s.pointer(wb::PointerAction::Move, {400, 100});
    s.check("dragging");
    s.pointer(wb::PointerAction::Up, {400, 100});
    s.same("after the drag", sizes());
    split.focusHandle(1);
    for (const wb::Key k : {wb::Key::Right, wb::Key::PageDown, wb::Key::Left, wb::Key::Home, wb::Key::PageUp, wb::Key::End}) {
        s.key(k);
        s.same("after a key", sizes());
    }
    s.key(wb::Key::Tab, {.shift = true});
    s.key(wb::Key::Right);
    s.check("after the keys");
}

// --- text and the basic controls ---

MIRROR_CASE(texts, "labels, plain and rich, wrapped and cut", "Label") {
    const wb::StylePatch uneven{.padding = wb::Insets{16, 2, 4, 2}};
    const auto label = [&](std::string text, wb::Align align) -> wb::Label& {
        auto& l = s.col.add<wb::Label>(std::move(text)).setTextAlign(align);
        l.setStylePatch(uneven);
        return l;
    };
    const std::string hebrew = "\xD7\x90\xD7\x91\xD7\x92 \xD7\x93\xD7\x94";
    label("starts", wb::Align::Start);
    label("ends", wb::Align::End);
    label("centred", wb::Align::Center);
    label(hebrew, wb::Align::Start);
    label("-5 of 12/30", wb::Align::End);
    auto& wrapped = label("one two three four five six seven", wb::Align::Start).setWrap(true);
    wrapped.layout().maxSize.w = 120;
    wrapped.layout().crossAlign = wb::Align::Start;
    auto& elided = label("a long text that ends in an ellipsis", wb::Align::Start).setElide(true);
    elided.layout().maxSize.w = 150;
    elided.layout().crossAlign = wb::Align::End;
    label("", wb::Align::Start).setRichText(wb::RichText::parse("[color=#f00]red[/color]"));
    auto& cut = label("too wide for its own box", wb::Align::Start);
    auto& cutHebrew = label(hebrew + hebrew + hebrew, wb::Align::Start);
    for (wb::Label* l : {&cut, &cutHebrew}) {
        // Such a text starts inside the padding and is cut at the bounds, which is no reflection with any.
        l->setStylePatch(wb::StylePatch{.padding = wb::Insets{0, 2, 0, 2}});
        l->layout().preferred.w = 100;
        l->layout().crossAlign = wb::Align::Start;
    }
    s.keepsStart(cut.text());
    s.keepsStart(cutHebrew.text());
    s.check("at rest");
}

MIRROR_CASE(buttons, "buttons with pictures, and what is built on them", "Button", "Image",
            "BindingButton", "KeyBindingButton", "ButtonPrompt", "Separator") {
    const wb::StylePatch uneven{.padding = wb::Insets{20, 4, 4, 4}};
    auto& row = s.col.add<wb::Row>().setSpacing(6);
    int clicks = 0;
    for (const wb::Align a : {wb::Align::Start, wb::Align::Center, wb::Align::End}) {
        auto& b = row.add<wb::Button>("Go").setContentAlign(a).onClick([&clicks] { ++clicks; });
        b.setStylePatch(uneven);
        b.layout().preferred.w = 140;
        b.add<wb::Image>(wb::TextureId{5}, wb::Size{20, 20});
        b.setTrailing(&b.add<wb::Image>(wb::TextureId{6}, wb::Size{12, 12}));
    }
    row.add<wb::Separator>(wb::Orientation::Vertical);
    auto& picture = s.col.add<wb::Image>(wb::TextureId{7}, wb::Size{40, 20});
    picture.setStylePatch(uneven);
    picture.layout().crossAlign = wb::Align::Start;
    s.col.add<wb::Separator>();
    s.col.add<wb::BindingButton>(wb::GamepadButton::Start).setStylePatch(uneven);
    s.col.add<wb::KeyBindingButton>(wb::InputBinding{wb::MouseButton::Secondary}).setStylePatch(uneven);
    auto& prompt = s.col.add<wb::ButtonPrompt>(*wb::Shortcut::parse("Ctrl+S"), "Save it");
    prompt.setStylePatch(uneven);
    s.check("at rest");
    s.probe("the first button", {{30, 12}}, [&] { return std::to_string(clicks); });
    row.children()[0]->focus();
    s.key(wb::Key::Right);
    s.check("the focus went on");
}

MIRROR_CASE(toggles, "check boxes, radios and switches", "Checkbox", "Radio", "Switch") {
    const wb::StylePatch uneven{.padding = wb::Insets{20, 4, 4, 4}};
    // Mixed: a tick is no reflection of itself. It keeps its shape, which test_controls_mirror.cpp checks.
    auto& check = s.col.add<wb::Checkbox>("Check").setIndeterminate(true);
    auto& row = s.col.add<wb::Row>().setSpacing(8);
    for (const char* text : {"One", "Two words", "Three"}) row.add<wb::Radio>(text).setStylePatch(uneven);
    auto& toggle = s.col.add<wb::Switch>("Switch");
    for (wb::Widget* w : std::initializer_list<wb::Widget*>{&check, &toggle}) w->setStylePatch(uneven);
    s.check("at rest");
    const auto radio = [&](std::size_t i) -> wb::Radio& { return dynamic_cast<wb::Radio&>(*row.children()[i]); };
    const auto state = [&] {
        std::string out = std::to_string(toggle.checked());
        for (std::size_t i = 0; i < 3; ++i) out += std::to_string(radio(i).checked());
        return out;
    };
    s.probe("a radio", {radio(1).bounds().center() + Vec2{-20, 0}}, state);
    s.probe("the switch", {{toggle.bounds().x + 24, toggle.bounds().center().y}}, state);
    s.press(radio(0));
    for (const wb::Key k : {wb::Key::Right, wb::Key::Right, wb::Key::Left, wb::Key::Down}) {
        s.key(k);
        s.same("after a key", state());
        s.check("after a key");
    }
    toggle.setChecked(!toggle.checked());
    s.check("the switch the other way");
}

MIRROR_CASE(ranges, "sliders and bars", "Slider", "ProgressBar", "ValueBar", "Counter") {
    const wb::StylePatch uneven{.padding = wb::Insets{20, 4, 4, 4}};
    auto& slider = s.col.add<wb::Slider>(0.f, 100.f, 30.f).setStep(1);
    auto& bar = s.col.add<wb::ProgressBar>().setValue(0.3f);
    auto& busy = s.col.add<wb::ProgressBar>().setIndeterminate(true);
    auto& health = s.col.add<wb::ValueBar>().setValueImmediate(0.8f);
    auto& up = s.col.add<wb::ValueBar>().setValueImmediate(0.4f).setFillFrom(wb::Edge::Bottom);
    up.layout().preferred.h = 40;
    auto& vertical = s.col.add<wb::Slider>(0.f, 100.f, 30.f).setOrientation(wb::Orientation::Vertical);
    vertical.layout().crossAlign = wb::Align::Start;
    // Digits keep their order, so they are alike here, and fill the counter's box.
    auto& counter = s.col.add<wb::Counter>(777);
    counter.layout().crossAlign = wb::Align::Start;
    for (wb::Widget* w : std::initializer_list<wb::Widget*>{&slider, &bar, &busy, &health, &up, &vertical, &counter})
        w->setStylePatch(uneven);
    s.check("at rest");
    const auto value = [&] { return std::to_string(std::lround(slider.value())); };
    s.probe("the track", {{100, 14}, {500, 14}}, value);
    s.probe("the vertical one", {{vertical.bounds().x + 30, vertical.bounds().y + 60}},
            [&] { return std::to_string(std::lround(vertical.value())); });
    slider.focus();
    for (const wb::Key k : {wb::Key::Right, wb::Key::PageUp, wb::Key::Left, wb::Key::Home, wb::Key::Right}) {
        s.key(k);
        s.same("after a key", value());
    }
    using Pad = wb::GamepadButton;
    for (const Pad b : {Pad::DPadRight, Pad::DPadRight, Pad::DPadLeft}) {
        s.pad(b);
        s.same("after the D-pad", value());
    }
    health.setValue(0.5f);
    s.frame(0.2);
    s.check("a hit, with its delayed part");
    s.frame(2);
    health.setValue(0.9f);
    s.check("a gain");
}

// --- popups and menus ---

MIRROR_CASE(popups, "popups on each side, at a point and as tooltips", "Popup") {
    const wb::StylePatch uneven{.padding = wb::Insets{18, 4, 6, 4}};
    auto& canvas = s.col.add<wb::Canvas>().setMirrored(true);
    canvas.layout().stretch = 1;
    auto& anchor = box(canvas, 90, 30);
    anchor.layout().offsets = {200, 180, 0, 0};
    auto& p = s.win.overlay().add<wb::Popup>();
    p.setStylePatch(uneven);
    box(p, 120, 20);
    box(p, 40, 20);
    for (const wb::Placement side : {wb::Placement::Below, wb::Placement::Above, wb::Placement::Start, wb::Placement::End})
        for (const wb::Align a : {wb::Align::Start, wb::Align::Center, wb::Align::End}) {
            p.setAlign(a).open(anchor, side);
            s.check("side " + std::to_string(static_cast<int>(side)) + ", align " + std::to_string(static_cast<int>(a)));
        }
    anchor.layout().offsets = {560, 440, 0, 0};
    anchor.invalidateLayout();
    p.setAlign(wb::Align::Start).open(anchor, wb::Placement::End);
    s.check("without room at the end");
    p.openAt(anchor, s.at({100, 50}));
    s.check("at a point");
    int closed = 0;
    p.onClosed([&closed] { ++closed; });
    const auto state = [&] { return std::to_string(closed) + (p.isOpen() ? " open" : " closed"); };
    s.probeNothing("inside", {{110, 60}}, state);
    s.press({90, 60});  // just beside it
    s.same("after a press outside", state());
    anchor.setTooltip("a tooltip");
    s.win.showTooltip(anchor);
    s.win.overlay().children().back()->setStylePatch(uneven);
    s.check("a tooltip");
    anchor.setTooltip(wb::RichText::parse("a [color=#f00]rich[/color] one"));
    s.win.showTooltip(anchor);
    s.check("a rich tooltip");
}

MIRROR_CASE(menus, "a menu bar, its menus and a context menu", "MenuBar", "MenuBarItem", "Menu", "MenuItem") {
    // A mnemonic is the middle letter: the line under another one is no reflection, as its letter is none.
    auto& bar = s.col.add<wb::MenuBar>();
    const wb::StylePatch uneven{.padding = wb::Insets{14, 4, 6, 4}};
    bar.setStylePatch(uneven);
    std::string log;
    const auto run = [&log](std::string what) { return [&log, what] { log += what + " "; }; };
    auto& commands = s.ctx.commands();
    auto& grid = commands.add("grid", "Gr&ids", wb::Shortcut{.key = wb::Key::G, .ctrl = true});
    grid.setCheckable(true).setChecked(true).setIcon(wb::Icon{.texture = wb::TextureId{5}, .size = {16, 16}});
    grid.onTriggered(run("grid"));
    auto& large = commands.add("large", "Large");
    auto& small = commands.add("small", "Small");
    for (wb::Command* c : {&large, &small}) c->setCheckable(true).setGroup("size");
    large.setChecked(true);
    auto& file = bar.addMenu("Fi&les");
    file.addAction("New", run("new"), wb::Shortcut{.key = wb::Key::N, .ctrl = true, .shift = true});
    auto& more = file.addSubmenu("Ot&her");
    file.addSeparator();
    // The tick keeps its shape, which is not quite even: a picture for it shows where it stands.
    wb::NineSlice tick;
    tick.texture = wb::TextureId{8};
    tick.textureSize = {8, 8};
    file.addCommand(grid).setSkin("check", {}, wb::PartSkin{.mark = tick});
    more.addCommand(large);
    more.addCommand(small);
    auto& deep = more.addSubmenu("Deeper");
    deep.addAction("Deep", run("deep"));
    auto& edit = bar.addMenu("Ed&its");
    edit.addAction("Undo", run("undo"));
    s.frame();
    for (const auto& c : bar.children()) c->setStylePatch(uneven);
    const auto patch = [&](wb::Menu& m) {
        m.setStylePatch(uneven);
        for (const auto& c : m.children()[0]->children())
            if (c->typeName() == "MenuItem") c->setStylePatch(uneven);
    };
    for (wb::Menu* m : {&file, &more, &deep, &edit}) patch(*m);
    const auto state = [&] {
        std::string out = log;
        for (const auto& [name, m] : {std::pair<std::string, wb::Menu*>{"file", &file}, {"more", &more}, {"deep", &deep},
                                      {"edit", &edit}})
            if (m->isOpen()) out += name + " ";
        if (const wb::Widget* f = s.win.focusedWidget()) out += "at " + std::to_string(f->bounds().y);
        return out;
    };
    s.check("closed");
    s.press({30, 12});
    s.check("the first menu");
    s.press({30, 12});
    s.same("closed again", state());
    s.key(wb::Key::F10);
    s.check("the bar has the keyboard");
    s.key(wb::Key::Right);
    s.same("the next title", state());
    s.key(wb::Key::Left);
    for (const wb::Key k : {wb::Key::Down, wb::Key::Down, wb::Key::Right, wb::Key::End, wb::Key::Right}) {
        s.key(k);
        s.same("after a key", state());
    }
    REQUIRE(deep.isOpen());
    s.check("three deep");
    s.key(wb::Key::Left);
    s.same("back", state());
    s.key(wb::Key::Up);
    s.key(wb::Key::Right);  // a leaf: the next menu of the bar
    s.check("the next menu");
    s.pad(wb::GamepadButton::DPadLeft);
    s.same("the D-pad", state());
    s.key(wb::Key::Escape);
    s.key(wb::Key::Escape);
    s.probe("the titles", {{30, 12}, {100, 12}}, state);
    s.key(wb::Key::Escape);
    s.key(wb::Key::Escape);
    auto& context = s.win.overlay().add<wb::Menu>();
    context.addAction("Copy", run("copy"));
    context.addSubmenu("Paste as").addAction("Text", run("text"));
    s.win.root().setContextMenu(&context);
    s.press({200, 300}, 2);
    s.check("a context menu");
    s.press({210, 312});
    s.same("its first item", state());
    s.press({620, 460}, 2);
    s.check("a context menu without room");
}

// --- text fields ---

MIRROR_CASE(fields, "text fields, aligned, empty and too narrow", "TextField") {
    const wb::StylePatch uneven{.padding = wb::Insets{18, 4, 6, 4}};
    const std::string hebrew = "\xD7\x90\xD7\x91\xD7\x92\xD7\x93\xD7\x94";
    const auto field = [&](std::string text, wb::Align a) -> wb::TextField& {
        auto& f = s.col.add<wb::TextField>(std::move(text)).setTextAlign(a);
        f.setStylePatch(uneven);
        f.layout().preferred.w = 224;
        f.layout().crossAlign = wb::Align::Start;
        return f;
    };
    auto& start = field("starts", wb::Align::Start);
    field("in the middle", wb::Align::Center);
    auto& end = field("ends", wb::Align::End);
    field(hebrew, wb::Align::Start);
    auto& empty = field("", wb::Align::Start);
    field("", wb::Align::Start).setPlaceholder("a hint");
    field("hidden", wb::Align::Start).setPassword(true);
    auto& cut = field("a text that is too wide for its field", wb::Align::Start);
    cut.setSelection(0, 0);
    field("", wb::Align::Start).setPlaceholder("a hint that is too wide for its field");
    s.keepsStart(cut.text());
    s.keepsStart("a hint that is too wide for its field");
    s.check("at rest");
    const auto focused = [&] {
        const wb::Widget* f = s.win.focusedWidget();
        return f ? std::to_string(f->bounds().y) : std::string("none");
    };
    s.probe("the padding", {{start.bounds().x + 4, start.bounds().center().y}}, focused);
    end.focus();
    end.selectAll();
    s.check("a selection");
    empty.focus();
    s.check("the caret of an empty field");
}

MIRROR_CASE(editor, "an editor, its gutter and its find bar", "TextEdit", "TextFindBar") {
    const std::string hebrew = "\xD7\x90\xD7\x91\xD7\x92\xD7\x93\xD7\x94";
    auto& e = s.col.add<wb::TextEdit>("first line\n" + hebrew + "\n\nfolded\ninside\nwords\nend\n");
    e.setStylePatch(wb::StylePatch{.padding = wb::Insets{18, 4, 6, 4}});
    e.layout().preferred.h = 260;
    e.setLineNumbers(true).addGutter("marks", 20);
    e.setGutterMarker("marks", 1, wb::GutterMarker{"dot", {}, "x", {}});
    e.setFoldRegions({{3, 4}});
    // (The letters of an English row are not reflected, so carets and selections are at whole rows.)
    e.setSelection({{2, 0}, {2, 0}});
    s.check("at rest");
    const auto state = [&] {
        const wb::TextPosition c = e.caret();
        return std::to_string(c.line) + ":" + std::to_string(c.column) + (e.isFolded(3) ? " folded" : "");
    };
    s.press({e.bounds().x + 18 + e.gutterWidth() - 6, e.rectAt({3, 0}).value_or(wb::Rect{}).center().y});
    s.same("the fold", state());
    s.check("folded");
    e.focus();
    e.setSelection({{0, 0}, {7, 0}});
    s.check("a selection");
    e.setSelection({{2, 0}, {2, 0}});
    s.check("the caret of an empty line");
    e.openFind(true);
    e.findBar()->setStylePatch(wb::StylePatch{.padding = wb::Insets{12, 4, 6, 4}});
    s.check("the find bar");
    e.setSearch("words", {});
    e.focus();
    s.check("a search");
}

MIRROR_CASE(numbers, "number fields and their labels", "NumberField", "DragLabel") {
    const wb::StylePatch uneven{.padding = wb::Insets{14, 4, 6, 4}};
    auto& row = s.col.add<wb::Row>().setSpacing(6);
    auto& number = row.add<wb::NumberField>(30.0).setPrefix("X").setRange(0, 100);
    auto& plain = row.add<wb::NumberField>(-7.0).setStep(1);
    auto& label = s.col.add<wb::DragLabel>("Speed", &plain);
    for (wb::Widget* w : std::initializer_list<wb::Widget*>{&number, &plain, &label}) w->setStylePatch(uneven);
    s.check("at rest");
    const auto state = [&] { return plain.text() + (plain.hasFocus() ? " focused" : ""); };
    s.press({label.bounds().x + 20, label.bounds().center().y});
    s.same("the label gives the focus", state());
    CHECK(plain.hasFocus());
    s.key(wb::Key::Up);
    s.same("a step", state());
    plain.selectAll();
    s.check("a selection");
    number.setMixed(true);
    s.check("a mixed one");
}

MIRROR_CASE(choices, "a combo box and a dropdown, with their lists", "ComboBox", "Dropdown") {
    const wb::StylePatch uneven{.padding = wb::Insets{14, 4, 26, 4}};
    const std::vector<std::string> items{"Small", "Medium", "Quite large"};
    auto& row = s.col.add<wb::Row>().setSpacing(6);
    auto& combo = row.add<wb::ComboBox>(items, "Medium");
    auto& drop = row.add<wb::Dropdown>(items).setPlaceholder("Pick");
    for (wb::Widget* w : std::initializer_list<wb::Widget*>{&combo, &drop}) w->setStylePatch(uneven);
    s.check("at rest");
    const auto state = [&] {
        return combo.text() + (combo.isOpen() ? " open " : " closed ") + std::string(drop.selectedText()) +
               (drop.isOpen() ? " open" : " closed");
    };
    s.probe("the combo box's arrow", {{combo.bounds().x + combo.bounds().w - 32, combo.bounds().center().y}}, state);
    if (combo.isOpen()) s.key(wb::Key::Escape);
    s.press({drop.bounds().x + 10, drop.bounds().center().y});
    s.same("the dropdown opened", state());
    REQUIRE(drop.isOpen());
    s.check("the dropdown's list");
    s.press({drop.bounds().x + 20, drop.bounds().y + drop.bounds().h + 50});
    s.same("a row chosen", state());
    CHECK(drop.selected());
    s.check("the text chosen");
    combo.focus();
    combo.selectAll();
    s.key(wb::Key::Down);
    REQUIRE(combo.isOpen());
    s.key(wb::Key::Down);
    s.check("the combo box's list");
    s.key(wb::Key::Enter);
    s.same("its row chosen", state());
    s.key(wb::Key::F4);
    s.press({combo.bounds().x + 40, combo.bounds().y + combo.bounds().h + 20});
    s.same("another", state());
}

// --- lists, grids and trees ---

namespace {

// Rows with an icon in every other one, whose texts have different lengths.
struct NamedRows : wb::StringListModel {
    using StringListModel::StringListModel;
    std::optional<wb::Icon> icon(std::size_t row, std::size_t) const override {
        if (row % 2) return std::nullopt;
        return wb::Icon{.texture = wb::TextureId{77}, .size = {16, 16}, .monochrome = false};
    }
};

// Uneven padding for the rows, and the views' own.
void unevenRows(Stage& s) {
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    for (const char* row : {"ListRow", "TreeRow", "GridCell"}) theme->rule({row}, {.padding = wb::Insets{18, 2, 6, 4}});
    theme->rule({"GridView"}, {.padding = wb::Insets{20, 8, 6, 10}});
    s.ctx.setTheme(theme);
}

std::string dropText(const std::optional<wb::DropPosition>& p) {
    if (!p) return "none";
    return std::to_string(static_cast<int>(p->kind)) + "/" + std::to_string(p->parent) + "/" + std::to_string(p->index);
}

template <class View>
std::string viewState(const View& v) {
    std::string out = "current " + (v.current() ? std::to_string(*v.current()) : std::string("none")) + ", selected";
    for (const auto& r : v.selection().ranges()) out += " " + std::to_string(r.first) + "-" + std::to_string(r.last);
    return out + ", at " + std::to_string(v.scrollOffset().x) + "," + std::to_string(v.scrollOffset().y);
}

}  // namespace

MIRROR_CASE(list, "a list, its editor and a drag over it", "ListView", "ListRow") {
    unevenRows(s);
    const std::string wide = "a text that is much too wide for the row it stands in";
    auto& list = s.col.add<wb::ListView>();
    list.setModel(std::make_shared<NamedRows>(std::vector<std::string>{
        "one", "the second", wide, "4", "\xD7\x90\xD7\x91\xD7\x92", "sixth", "seven", "eight", "nine", "ten"}));
    list.layout().preferred = wb::Size{260, 144};
    list.layout().crossAlign = wb::Align::Start;
    list.setRowHeight(24).setSelectionMode(wb::SelectionMode::Multi).setEditable(true).setDragEnabled(true).setDropEnabled(true);
    s.frame();
    s.check("at rest");
    const auto state = [&] { return viewState(list); };
    const auto row = [&](std::size_t i) { return list.itemRect(i); };
    s.probe("the rows", {{row(1).x + 30, row(1).center().y}, {row(3).x + 200, row(3).center().y}}, state);
    list.setScrollOffset({});
    list.focus();
    s.key(wb::Key::Down);
    s.check("a current row");
    s.press({row(0).x + 40, row(0).center().y});
    REQUIRE(list.beginEdit(1));
    s.check("an editor");
    s.key(wb::Key::Escape);
    s.pointer(wb::PointerAction::Down, {row(0).x + 40, row(0).center().y});
    s.pointer(wb::PointerAction::Move, {row(0).x + 40, row(0).center().y + 8});
    s.pointer(wb::PointerAction::Move, {row(0).x + 50, row(3).y + 3});
    REQUIRE(list.dropIndicator());
    s.same("where it drops", dropText(list.dropIndicator()));
    s.check("a drag");
    s.key(wb::Key::Escape);
    s.pointer(wb::PointerAction::Up, {row(0).x + 50, row(3).y + 3});
}

MIRROR_CASE(richList, "a list whose rows hold a check box, a text and an end text", "ListView", "ListRow") {
    unevenRows(s);
    auto& list = s.col.add<wb::ListView>();
    std::vector<bool> done(4);
    list.setDelegate({.create = [](wb::ViewItem& item) -> wb::Widget& {
                          auto& row = item.add<wb::Row>().setSpacing(6);
                          row.add<wb::Checkbox>("");
                          row.add<wb::Label>("").layout().stretch = 1;
                          row.add<wb::Label>("");
                          return row;
                      },
                      .bind = [&](wb::ViewItem& item, wb::Widget& c) {
                          const std::size_t i = item.index();
                          auto& box = static_cast<wb::Checkbox&>(*c.children()[0]);
                          box.setChecked(done[i]);
                          static_cast<wb::Label&>(*c.children()[1]).setText(item.text());
                          static_cast<wb::Label&>(*c.children()[2]).setText(std::to_string(i * 900) + " KB");
                      }});
    list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"one", "the second", "3", "fourth"}));
    list.layout().preferred = wb::Size{300, 160};
    list.layout().crossAlign = wb::Align::Start;
    list.setRowSizing(wb::RowSizing::Measured);
    s.frame();
    s.check("at rest");
    const auto state = [&] {
        const auto* item = list.itemAt(1);
        return viewState(list) + (static_cast<wb::Checkbox&>(*item->content()->children()[0]).checked() ? " done" : " to do");
    };
    s.probe("a check box and the row beside it", {list.itemAt(1)->content()->children()[0]->bounds().center(),
                                                  {list.itemRect(1).x + 200, list.itemRect(1).center().y}}, state);
    // A tick is no reflection of itself (see the check boxes' scenario).
    static_cast<wb::Checkbox&>(*list.itemAt(1)->content()->children()[0]).setChecked(false);
    s.check("a selected row");
}

MIRROR_CASE(cells, "a row of cells, and an editor in one", "ListView", "ListRow") {
    // Cells as a table's rows have them.
    struct Cells : wb::ListView {
        void fill() {
            for (std::size_t i = 0; i < count(); ++i) {
                const std::string n = std::to_string(i);
                const wb::Icon icon{.texture = wb::TextureId{77}, .size = {16, 16}, .monochrome = false};
                std::vector<wb::ViewItem::Cell> cells(3);
                cells[0].text = "name " + n, cells[0].icon = icon, cells[0].w = 110;
                cells[1].text = "mid " + n, cells[1].x = 110, cells[1].w = 90, cells[1].align = wb::Align::Center;
                cells[2].text = "9" + n, cells[2].x = 200, cells[2].w = 80, cells[2].align = wb::Align::End;
                showCells(*itemAt(i), cells);
            }
        }
        std::optional<std::pair<float, float>> editorSpan(std::size_t) const override { return std::pair{110.f, 90.f}; }
    };
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"ListRow"}, {.padding = wb::Insets{18, 2, 6, 4}});
    theme->rule({"TextField", "item-editor"}, {.padding = wb::Insets{14, 2, 4, 2}});
    s.ctx.setTheme(theme);
    auto& list = s.col.add<Cells>();
    list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"one", "two", "three"}));
    list.layout().preferred = wb::Size{300, 80};
    list.layout().crossAlign = wb::Align::Start;
    list.setRowHeight(24).setEditable(true);
    s.frame();
    list.fill();
    s.check("at rest");
    REQUIRE(list.beginEdit(1));
    s.check("an editor in the middle cell");
    s.key(wb::Key::Escape);
}

MIRROR_CASE(table, "a table, its header, sort mark, editor and a column on its way", "TableView", "TableHeader", "TableBody") {
    struct Grid : NamedRows {
        using NamedRows::NamedRows;
        std::string text(std::size_t row, std::size_t column) const override {
            return column == 0 ? NamedRows::text(row, 0) : std::to_string(row * 7) + (column == 1 ? " KB" : " days");
        }
        bool canEdit(std::size_t, std::size_t) const override { return true; }
    };
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"TableRow"}, {.padding = wb::Insets{18, 2, 6, 4}});
    theme->rule({"TableHeader", "", {}, "section"}, {.padding = wb::Insets{14, 4, 6, 2}});
    theme->rule({"TextField", "item-editor"}, {.padding = wb::Insets{14, 2, 4, 2}});
    s.ctx.setTheme(theme);
    auto& table = s.col.add<wb::TableView>();
    table.setColumns({{.title = "Name", .width = 130, .minWidth = 40, .id = "name"},
                      {.title = "Size", .width = 90, .minWidth = 40, .align = wb::Align::End, .id = "size"},
                      {.title = "Age", .width = 100, .minWidth = 40, .align = wb::Align::Center, .id = "age"},
                      {.title = "Kind", .width = 110, .minWidth = 40, .id = "kind"}});
    table.setModel(std::make_shared<Grid>(std::vector<std::string>{"one", "the second", "3", "fourth", "5", "sixth", "seven", "8"}));
    table.setStretchLastColumn(false).setSelectionMode(wb::SelectionMode::Multi).setEditable(true);
    table.body().setRowHeight(24);
    table.layout().preferred = wb::Size{300, 150};
    table.layout().crossAlign = wb::Align::Start;
    s.frame();
    s.check("at rest");
    const auto section = [&](std::size_t c) { return table.header().sectionRect(c); };
    const auto state = [&] {
        std::string out = viewState(table.body());
        for (std::size_t c = 0; c < table.columnCount(); ++c)
            out += " " + table.column(c).id + " " + std::to_string(table.column(c).width);
        return out + " sorted " + (table.sortColumn() ? std::to_string(*table.sortColumn()) : std::string("not"));
    };
    s.probe("a section", {section(1).center()}, state);
    s.probe("the edge of a section", {{section(0).x + section(0).w - 1, section(0).center().y}}, state);
    s.probe("a row", {table.body().itemRect(2).intersect(table.bounds()).center()}, state);
    table.body().setScrollOffset({});
    table.setSort(1, wb::SortOrder::Descending);
    s.frame();
    s.check("sorted");
    table.body().setScrollOffset({70, 10});
    s.frame();
    s.check("scrolled");
    REQUIRE(table.beginEdit(2, 1));
    s.check("an editor");
    s.key(wb::Key::Escape);
    const wb::Vec2 held = section(1).center();
    s.pointer(wb::PointerAction::Down, held);
    s.pointer(wb::PointerAction::Move, held + wb::Vec2{30, 0});
    s.check("a column on its way");
    s.pointer(wb::PointerAction::Up, held + wb::Vec2{30, 0});
    s.same("where it went", state());
}

MIRROR_CASE(grid, "a grid, its marquee and a drop between cells", "GridView") {
    unevenRows(s);
    auto& grid = s.col.add<wb::GridView>();
    std::vector<std::string> names;
    for (int i = 0; i < 14; ++i) names.push_back("cell " + std::to_string(i));
    names[1] = "a caption too wide for its cell";
    grid.setModel(std::make_shared<NamedRows>(names));
    grid.layout().preferred = wb::Size{380, 270};
    grid.layout().crossAlign = wb::Align::Start;
    grid.setSelectionMode(wb::SelectionMode::Multi).setDragEnabled(true).setDropEnabled(true).setEditable(true);
    s.frame();
    REQUIRE(grid.columns() == 3);
    s.check("at rest");
    const auto state = [&] { return viewState(grid); };
    s.probe("the cells and the gap", {grid.itemRect(1).center(), {grid.itemRect(1).x - 4, grid.itemRect(1).y + 20}}, state);
    s.key(wb::Key::Right);
    s.same("the next cell", state());
    s.pad(wb::GamepadButton::DPadRight);
    s.same("and the next", state());
    s.check("a current cell");
    grid.setScrollOffset({});
    s.frame();
    const wb::Vec2 beside{grid.itemRect(2).x + 104, grid.itemRect(2).y + 10};
    s.pointer(wb::PointerAction::Down, beside);
    s.pointer(wb::PointerAction::Move, grid.itemRect(1).center());
    REQUIRE(grid.marquee());
    s.same("what the marquee takes", state());
    s.check("a marquee");
    s.pointer(wb::PointerAction::Up, grid.itemRect(1).center());
    REQUIRE(grid.beginEdit(0));
    s.check("an editor");
    s.key(wb::Key::Escape);
    s.press(grid.itemRect(3).center());
    s.pointer(wb::PointerAction::Down, grid.itemRect(3).center());
    s.pointer(wb::PointerAction::Move, grid.itemRect(3).center() + Vec2{0, 8});
    const wb::Vec2 between{grid.itemRect(1).x + 6, grid.itemRect(1).center().y};
    s.pointer(wb::PointerAction::Move, between);
    REQUIRE(grid.dropIndicator());
    s.same("where it drops", dropText(grid.dropIndicator()));
    s.check("a drop between two cells");
    s.key(wb::Key::Escape);
    s.pointer(wb::PointerAction::Up, between);
}

MIRROR_CASE(tree, "a tree, its arrows and a drop in it", "TreeView") {
    unevenRows(s);
    auto store = std::make_shared<wb::TreeStore>();
    const wb::ItemKey a = store->add(wb::kRootItem, "first");
    const wb::ItemKey b = store->add(a, "a child");
    store->add(b, "deep");
    store->add(a, "another child");
    const wb::ItemKey c = store->add(wb::kRootItem, "closed");
    store->add(c, "hidden");
    store->add(wb::kRootItem, "last");
    auto& tree = s.col.add<wb::TreeView>();
    tree.setModel(store);
    tree.layout().preferred = wb::Size{280, 200};
    tree.layout().crossAlign = wb::Align::Start;
    tree.setRowHeight(24).setSelectionMode(wb::SelectionMode::Multi).setDragEnabled(true).setDropEnabled(true).setEditable(true);
    tree.expand(a);
    tree.expand(b);
    s.frame();
    s.check("at rest");
    const auto state = [&] { return viewState(tree) + (tree.isExpanded(c) ? " open" : " closed"); };
    s.probe("an arrow", {{tree.itemRect(4).x + 18 + 6, tree.itemRect(4).center().y}}, state);
    tree.collapse(c);
    tree.focus();
    tree.setCurrent(c);
    for (int i = 0; i < 3; ++i) {
        s.key(wb::Key::Right);
        s.same("Right, " + std::to_string(i), state());
    }
    for (int i = 0; i < 2; ++i) {
        s.pad(wb::GamepadButton::DPadLeft);
        s.same("the D-pad's left, " + std::to_string(i), state());
    }
    REQUIRE(tree.beginEdit(b));
    s.check("an editor");
    s.key(wb::Key::Escape);
    s.press(tree.itemRect(0).center());
    const wb::Vec2 last = tree.itemRect(tree.count() - 1).center();
    s.press(last);
    s.pointer(wb::PointerAction::Down, last);
    s.pointer(wb::PointerAction::Move, last + Vec2{0, -8});
    s.pointer(wb::PointerAction::Move, {last.x, tree.itemRect(2).y + 3});
    REQUIRE(tree.dropIndicator());
    s.same("where it drops", dropText(tree.dropIndicator()));
    s.check("a drop two levels in");
    s.key(wb::Key::Escape);
    s.pointer(wb::PointerAction::Up, last);
}

// --- toolbars and tabs ---

MIRROR_CASE(toolbars, "toolbars with and without room, wrapped and vertical", "Toolbar", "ToolButton", "ToolbarOverflow") {
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"Toolbar"}, {.padding = wb::Insets{12, 4, 6, 2}});
    theme->rule({"ToolButton"}, {.padding = wb::Insets{10, 4, 4, 2}});
    // The chevrons keep to the way they point: a picture for them shows where they stand.
    wb::NineSlice mark;
    mark.texture = wb::TextureId{9};
    mark.textureSize = {10, 8};
    s.ctx.setTheme(theme);
    std::string log;
    const char* const names[] = {"Cut", "Paste", "Undo", "Redoing", "Find"};
    for (std::size_t i = 0; i < std::size(names); ++i) {
        wb::Command& c = s.ctx.commands().add(names[i], names[i]);
        c.onTriggered([&log, i] { log += std::to_string(i); });
        if (i % 3 != 1) c.setIcon(wb::Icon{.texture = wb::TextureId{5}, .size = {16, 16}, .monochrome = i == 0});
    }
    const auto fill = [&](wb::Toolbar& bar) {
        for (std::size_t i = 0; i < std::size(names); ++i) {
            bar.addCommand(*s.ctx.commands().find(names[i])).setShowText(i > 2);
            if (i == 1) bar.addSeparator();
        }
        bar.layout().crossAlign = wb::Align::Start;
    };
    auto& bar = s.col.add<wb::Toolbar>();
    fill(bar);
    s.check("with room");
    const auto state = [&] {
        return log + (bar.overflowMenu() && bar.overflowMenu()->isOpen() ? " open" : "");
    };
    s.probe("the buttons", {bar.children()[0]->bounds().center(), bar.children()[1]->bounds().center()}, state);
    bar.layout().preferred.w = 170;
    bar.invalidateLayout();
    s.frame();
    REQUIRE(bar.overflowButton());
    bar.overflowButton()->setSkin("", {}, wb::PartSkin{.mark = mark});
    s.check("without room");
    bar.children()[0]->focus();
    for (int i = 0; i < 3; ++i) {
        s.key(wb::Key::Right);
        s.check("the focus went on");
    }
    s.press(*bar.overflowButton());
    s.check("the menu");
    s.key(wb::Key::Escape);
    bar.setWrap(true);
    s.check("wrapped");
    auto& row = s.col.add<wb::Row>();
    row.layout().stretch = 1;
    auto& tall = row.add<wb::Toolbar>(wb::Orientation::Vertical);
    fill(tall);
    tall.layout().preferred.h = 90;
    s.frame();
    REQUIRE(tall.overflowButton());
    s.check("vertical");
    s.press(*tall.overflowButton());
    s.check("the menu of the vertical bar");
}

MIRROR_CASE(tabs, "tabs with room, too many, on their way, and their pages", "TabBar", "TabView") {
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"TabBar", "", {}, "tab"}, {.padding = wb::Insets{16, 4, 6, 2}});
    s.ctx.setTheme(theme);
    const std::string hebrew = "\xD7\x90\xD7\x91\xD7\x92\xD7\x93";
    auto& view = s.col.add<wb::TabView>();
    view.layout().stretch = 1;
    const wb::Icon icon{.texture = wb::TextureId{5}, .size = {16, 16}, .monochrome = false};
    const auto page = [&](wb::TabInfo info) {
        view.addPage<wb::Column>(std::move(info)).add<wb::Button>("on the page").layout().crossAlign = wb::Align::Start;
    };
    page({.text = "One", .icon = icon, .closable = true});
    page({.text = "The second", .closable = true});
    page({.text = hebrew, .icon = icon});
    page({.text = "4"});
    std::string log;
    wb::TabBar& bar = view.bar();
    bar.onCloseRequested([&log](std::size_t i) { log += "close " + std::to_string(i) + " "; });
    s.check("with room");
    const auto state = [&] {
        std::string out = log + "at " + std::to_string(view.current().value_or(99)) + " from " +
                          std::to_string(bar.scrollOffset()) + ":";
        for (std::size_t i = 0; i < bar.count(); ++i) out += " " + bar.tab(i).text;
        return out;
    };
    const auto closeAt = [&](std::size_t i) { return wb::Vec2{bar.tabRect(i).x + bar.tabRect(i).w - 14, 12}; };
    s.probe("the tabs", {bar.tabRect(1).center(), bar.tabRect(3).center()}, state);
    s.press(closeAt(0));
    s.press(closeAt(1));
    s.same("the close buttons", state());
    bar.focus();
    for (const wb::Key k : {wb::Key::Home, wb::Key::Right, wb::Key::Right, wb::Key::Left}) {
        s.key(k);
        s.check("after a key");
    }
    s.pad(wb::GamepadButton::RightShoulder);
    s.same("after a shoulder", state());
    bar.setInsertIndicator(1);
    s.check("the caret before a tab");
    bar.setInsertIndicator(4);
    s.check("the caret after the last");
    bar.setInsertIndicator(std::nullopt);
    const wb::Vec2 held = bar.tabRect(1).center();
    s.pointer(wb::PointerAction::Down, held);
    s.pointer(wb::PointerAction::Move, held + wb::Vec2{60, 0});
    s.check("a tab on its way");
    s.pointer(wb::PointerAction::Up, held + wb::Vec2{60, 0});
    s.check("dropped");
    page({.text = "a title far too long for the tab that it is on, whichever way", .icon = icon, .closable = true});
    page({.text = hebrew + hebrew + hebrew + hebrew + hebrew + hebrew + hebrew, .closable = true});
    s.check("titles that are cut");
    for (int i = 0; i < 8; ++i) page({.text = "tab " + std::to_string(i), .closable = i % 2 == 0});
    s.frame();
    REQUIRE(bar.overflowing());
    s.check("too many");
    s.probe("the strip", {{200, 12}}, state);
    view.setCurrent(9);
    s.check("scrolled to a tab");
    s.press({628, 12});
    s.check("the menu of all tabs");
}

// --- docking ---

MIRROR_CASE(dock, "a dock, its frames, a drag over it and a maximised panel", "DockSpace", "DockArea", "DockStack",
            "DockPanel", "DockFrame") {
    auto& space = s.col.add<wb::DockSpace>();
    space.layout().stretch = 1;
    const auto add = [&](const char* id, const char* title, wb::DockPlacement where) -> wb::DockPanel& {
        auto& p = space.addPanel(id, title, std::move(where));
        p.add<wb::Button>(std::string("on ") + id).layout().crossAlign = wb::Align::Start;
        return p;
    };
    add("scene", "Scene", {});
    auto& tree = add("tree", "Tree", {"scene", wb::DockSide::Left, 0.2f});
    auto& log = add("log", "The log", {"scene", wb::DockSide::Bottom, 0.3f});
    auto& find = add("find", "Find", {"log", wb::DockSide::Center});
    s.frame();
    s.check("docked");
    const auto state = [&] {
        wb::DockLayout l = space.dockLayout();
        for (auto& f : l.floats) f.rect.x = 0;  // a place in the window
        return wb::serializeDockLayout(l);
    };
    const auto stack = [](const wb::DockPanel& p) -> wb::DockStack& { return dynamic_cast<wb::DockStack&>(*p.parent()); };
    s.probe("the tabs", {stack(log).bar().tabRect(0).center(), stack(log).bar().tabRect(1).center()}, state);
    REQUIRE(space.restoreLayout("dock 1\nmain\n  split horizontal 0.2 0.8\n    tabs\n      panel tree\n    split vertical 0.7 0.3\n"
                                "      tabs\n        panel scene\n      tabs current=find\n        panel log\n        panel find\n"));
    s.frame();
    s.check("loaded");
    s.pointer(wb::PointerAction::Move, {320, 200});  // off the tabs: a bar that moves lights none until a move
    const wb::Rect frame{300, 100, 220, 160};
    REQUIRE(space.floatPanel(tree, s.rtl() ? Rect{s.win.layoutSize().w - frame.x - frame.w, frame.y, frame.w, frame.h} : frame));
    s.frame();
    s.check("a frame");
    const auto lift = [&](wb::DockPanel& p) {
        s.frame(1);
        const Vec2 from = stack(p).bar().tabRect(stack(p).indexOfPage(p)).center();
        s.pointer(wb::PointerAction::Down, from);
        s.pointer(wb::PointerAction::Move, from + Vec2{0, 40});
    };
    lift(find);
    const Vec2 middle = stack(*space.panel("scene")).bounds().center();
    // The first and the third are over the frame, or would be were it at the other side.
    for (const Vec2 at : {Vec2{middle.x - 120, middle.y + 60}, Vec2{8, 300}, Vec2{330, 220}, Vec2{632, 40}}) {
        s.pointer(wb::PointerAction::Move, at);
        s.check(at.y == 300 || at.y == 40 ? "a drag" : "over the frame");
    }
    s.pointer(wb::PointerAction::Move, {500, 474});  // the whole width, so that the texts stand on whole units
    s.pointer(wb::PointerAction::Up, {500, 474});
    s.same("dropped", state());
    s.check("dropped at the bottom edge");
    space.setMaximized(&log);
    s.frame();
    s.check("maximised");
}

// --- dates, colours and properties ---

namespace {

// Uneven padding for each part of these.
void unevenForms(Stage& s) {
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"Calendar"}, {.padding = wb::Insets{14, 6, 4, 8}});
    theme->rule({"Calendar", "", {}, "header"}, {.background = Color{60, 70, 80, 255}, .padding = wb::Insets{20, 2, 4, 2}});
    theme->rule({"Calendar", "", {}, "weekday"}, {.padding = wb::Insets{6, 2, 0, 2}});
    for (const char* part : {"day", "today", "outside"}) theme->rule({"Calendar", "", {}, part}, {.padding = wb::Insets{8, 0, 0, 0}});
    theme->rule({"TimeField"}, {.padding = wb::Insets{14, 4, 4, 2}});
    theme->rule({"TimeField", "", {}, "segment"}, {.padding = wb::Insets{6, 2, 2, 2}});
    theme->rule({"ColorPicker", "", {}, "preview"}, {.padding = wb::Insets{6, 2, 2, 2}});
    theme->rule({"ColorButton"}, {.padding = wb::Insets{10, 4, 4, 2}});
    theme->rule({"ColorButton", "", {}, "swatch"}, {.padding = wb::Insets{8, 2, 2, 2}});
    theme->rule({"PropertyRow"}, {.padding = wb::Insets{10, 4, 4, 2}});
    theme->rule({"PropertyCategory"}, {.padding = wb::Insets{12, 2, 6, 4}});
    s.ctx.setTheme(theme);
}

}  // namespace

MIRROR_CASE(calendar, "a calendar, its month buttons, days and range", "Calendar") {
    unevenForms(s);
    s.col.setPadding(wb::Insets{40, 10, 0, 0});
    auto& cal = s.col.add<wb::Calendar>(wb::Date{2026, 12, 22});
    cal.layout().crossAlign = wb::Align::Start;
    cal.layout().preferred.w = 368;  // days of 50
    s.check("at rest");
    const auto state = [&] { return cal.date().format("YYYY-MM-DD ") + std::to_string(cal.visibleMonth()); };
    s.probe("days", {cal.cellRect(9).center(), cal.cellRect(20).center(), cal.cellRect(0).center()}, state);
    s.probe("the month buttons", {cal.previousButton().bounds().center(), cal.nextButton().bounds().center()}, state);
    cal.setDate(wb::Date{2026, 12, 22});
    cal.focus();
    for (const wb::Key k : {wb::Key::Right, wb::Key::Down, wb::Key::Home, wb::Key::Left, wb::Key::End, wb::Key::PageUp}) {
        s.key(k);
        s.same("a key", state());
    }
    s.pointer(wb::PointerAction::Move, cal.cellRect(10).center());
    s.check("a day under the pointer, and the focus ring");
    cal.setRange(wb::Date{2026, 11, 5}, wb::Date{2026, 11, 26}).setFirstWeekday(6);
    s.check("a range, and weeks from Sunday");
}

MIRROR_CASE(dates, "a date field with its calendar, and a time field", "DateField", "TimeField", "Calendar") {
    unevenForms(s);
    s.col.setPadding(wb::Insets{40, 10, 0, 0});
    auto& date = s.col.add<wb::DateField>(wb::Date{2026, 12, 22});
    date.layout().crossAlign = wb::Align::Start;
    date.layout().preferred.w = 200;
    date.textField().setStylePatch(wb::StylePatch{.padding = wb::Insets{14, 4, 6, 4}});
    // The parts of a time keep their order, so only a time that reads the same from both sides is its reflection.
    auto& time = s.col.add<wb::TimeField>(wb::TimeOfDay{11, 11, 0});
    s.check("at rest");
    const auto state = [&] { return (date.date() ? date.date()->format("YYYY-MM-DD") : "none") + (date.isOpen() ? " open" : ""); };
    s.press(date.button());
    s.same("the button", state());
    REQUIRE(date.isOpen());
    s.check("open");
    s.press(date.calendar()->cellRect(9).center());
    s.same("a day", state());
    time.focus();
    s.press({time.bounds().x + 20, time.bounds().center().y});
    CHECK(time.currentSegment() == (s.rtl() ? 1 : 0));  // what is there: the minutes are at the right
}

MIRROR_CASE(colors, "a colour picker and colour buttons", "ColorPicker", "ColorButton") {
    unevenForms(s);
    s.col.setPadding(wb::Insets{40, 10, 0, 0});
    auto& picker = s.col.add<wb::ColorPicker>();
    picker.layout().crossAlign = wb::Align::Start;
    picker.layout().preferred.w = 320;
    picker.setSwatches({{1, 1, 0, 1}, {0, 1, 1, 1}, {1, 0, 1, 1}}).setHdr(true).setOriginal({0.6f, 0.2f, 0.3f, 0.5f}).setColor({0.2f, 0.5f, 0.4f, 0.75f});
    auto& row = s.col.add<wb::Row>().setSpacing(6);
    auto& clear = row.add<wb::ColorButton>(wb::ColorF{0.2f, 0.4f, 0.6f, 0.5f});
    auto& several = row.add<wb::ColorButton>(wb::ColorF{1, 0, 0, 1});
    several.setMixed(true);
    for (wb::ColorButton* b : {&clear, &several}) b->layout().preferred = wb::Size{62, 30};
    s.frame();
    // The area and the strips are scales of their own.
    for (const auto& c : picker.children().front()->children())
        if (c->typeName() == "ColorArea" || c->typeName() == "ColorStrip") s.keepsInside(*c);
    s.check("at rest");
    const auto state = [&] { return wb::formatHexColor(picker.color(), true) + wb::formatHexColor(clear.color(), true); };
    s.press({picker.alphaRect().x + 12, picker.alphaRect().y + picker.alphaRect().h + 20});
    s.same("the first preview", state());
    CHECK(picker.color() == wb::ColorF{0.6f, 0.2f, 0.3f, 0.5f});
    picker.setAlphaEnabled(false);
    s.check("without alpha");
}

MIRROR_CASE(properties, "a property grid with branches, an array and every kind of editor", "PropertyGrid", "PropertyRow",
            "PropertyCategory") {
    unevenForms(s);
    s.col.setPadding(wb::Insets{40, 10, 20, 0});
    auto& grid = s.col.add<wb::PropertyGrid>();
    grid.layout().stretch = 1;
    grid.setNameFraction(0.4f);
    std::vector<std::string> tags{"a", "b"};
    const auto leaf = [](std::string id, wb::PropertyType type, wb::PropertyValue v, std::string category = {}) {
        wb::PropertyDesc d;
        d.id = std::move(id);
        d.type = type;
        d.meta.category = std::move(category);
        d.get = [v](std::size_t) { return v; };
        d.set = [](std::size_t, const wb::PropertyValue&) {};
        return d;
    };
    wb::PropertyDesc inner, list;
    inner.id = "inner";
    inner.type = wb::PropertyType::Object;
    inner.children = [&] {
        return std::vector<wb::PropertyDesc>{leaf("place", wb::PropertyType::Vector, wb::PropertyVector{{1, 2, 3, 0}, 3}),
                                             leaf("on", wb::PropertyType::Bool, false)};  // a tick keeps its shape
    };
    list.id = "list";
    list.type = wb::PropertyType::Array;
    auto array = std::make_shared<wb::PropertyArray>();
    array->size = [&](std::size_t) { return tags.size(); };
    array->element = [&](std::size_t i) { return leaf("", wb::PropertyType::String, tags.at(i)); };
    array->insert = [&](std::size_t, std::size_t) { tags.push_back("c"); };
    array->move = [](std::size_t, std::size_t, std::size_t) {};
    list.array = array;
    wb::PropertyDesc longName = leaf("long", wb::PropertyType::Float, 2.5);
    longName.label = "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D";
    wb::PropertySet set;
    set.objects = 1;
    set.properties = {leaf("speed", wb::PropertyType::Int, std::int64_t{3}), longName, inner, list,
                      leaf("tint", wb::PropertyType::Color, wb::ColorF{1, 0, 0, 1}, "More"),
                      leaf("file", wb::PropertyType::Path, std::string("/a"), "More")};
    grid.setProperties(std::move(set));
    grid.setFileSystem(std::make_shared<wb::MemoryFileSystem>());
    s.check("closed");
    grid.rowFor(std::vector<std::string>{"inner"})->setExpanded(true);
    grid.rowFor(std::vector<std::string>{"list"})->setExpanded(true);
    s.check("open");
    const wb::PropertyRow& first = *grid.rowFor(std::vector<std::string>{"speed"});
    const auto state = [&] { return std::to_string(std::lround(grid.nameFraction() * 1000)); };
    s.probe("the divider", {{first.bounds().x + 0.4f * first.bounds().w + 1, first.bounds().center().y}}, state);
    s.check("the divider moved");
    wb::PropertyRow& branch = *grid.rowFor(std::vector<std::string>{"inner"});
    branch.focus();
    s.key(wb::Key::Left);
    s.same("closed by a key", branch.expanded() ? "open" : "closed");
    CHECK_FALSE(branch.expanded());
    s.check("the branch closed");
    s.key(wb::Key::Right);
    CHECK(branch.expanded());
    grid.category("More")->setExpanded(false);
    s.check("the category closed");
}

// --- dialogs, toasts, screens and the file dialog ---

namespace {

// Uneven padding for a dialog's card and title, a toast and its action.
void unevenOverlays(Stage& s) {
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"Dialog", "", {}, "card"}, {.padding = wb::Insets{24, 12, 8, 14}});
    theme->rule({"Dialog", "", {}, "title"}, {.padding = wb::Insets{10, 2, 4, 6}});
    theme->rule({"Toast"}, {.padding = wb::Insets{20, 10, 6, 8}});
    theme->rule({"Button", "toast-action"}, {.padding = wb::Insets{12, 2, 4, 2}});
    s.ctx.setTheme(theme);
}

}  // namespace

MIRROR_CASE(dialog, "a dialog, its buttons, a move and a resize", "Dialog") {
    unevenOverlays(s);
    auto& d = s.win.overlay().add<wb::Dialog>("A title");
    s.standsAlone(d);
    d.setMovable(true).setResizable(true).setCardSize(wb::Size{360, 200});
    box(d, 80, 20);
    int answer = -1;
    d.addButton("Cancel", 0);
    d.addButton("Keep it", 1);
    d.addButton("OK", 2, true);
    d.onFinished([&answer](int r) { answer = r; });
    d.open();
    s.check("open");
    const auto state = [&] {
        const Rect c = d.cardRect();
        return std::to_string(std::lround(c.y)) + " " + std::to_string(std::lround(c.w)) + "x" + std::to_string(std::lround(c.h));
    };
    const Rect c = d.cardRect();
    s.probe("the title", {{c.x + 60, c.y + 14}}, state);
    s.check("moved");
    d.resetPlacement();
    s.frame();
    // The end side's edge, the grip, and the corner at the starting side.
    s.probe("the edges", {{c.x + c.w - 2, c.y + 100}, {c.x + c.w - 4, c.y + c.h - 4}, {c.x + 2, c.y + c.h - 2}}, state);
    s.check("resized");
    d.setCardSize(wb::Size{360, 200}).resetPlacement();
    d.setTitle("a title that is far too long for the card of this dialog, whichever way");
    s.keepsStart(d.title());
    s.check("a title that is cut");
    s.press(*d.children().back()->children()[1]);
    s.same("a button", std::to_string(answer));
    CHECK(answer == 1);
}

MIRROR_CASE(toasts, "toasts, their actions and their places", "Toast") {
    unevenOverlays(s);
    std::string log;
    wb::Toast& plain = wb::notify(s.win, "Saved", {.seconds = 0});
    s.standsAlone(*plain.parent());
    wb::Toast& asks = wb::notify(s.win, "one two three four five six seven eight nine ten eleven twelve",
               {.kind = wb::ToastKind::Error, .seconds = 0, .actionText = "Undo", .action = [&log] { log += "undo "; }});
    wb::notify(s.win, "no x on this one", {.seconds = 0, .closable = false});
    plain.onClosed([&log] { log += "closed "; });
    for (const wb::Align across : {wb::Align::End, wb::Align::Start, wb::Align::Center}) {
        // The insets are the window's own sides, so they are alike here.
        wb::setToastPlacement(s.win, {.horizontal = across, .vertical = across, .inset = {20, 10, 20, 30}});
        s.check("across and down, " + std::to_string(static_cast<int>(across)));
    }
    const Rect b = plain.bounds();
    s.press({b.x + 60, b.center().y});
    s.same("its text", log);
    CHECK(log.empty());
    s.press({b.x + b.w - 6 - 8, b.y + 18});
    s.same("its x", log);
    CHECK(log == "closed ");
    s.press(*asks.children()[0]);
    s.same("the action", log);
    CHECK(log == "closed undo ");
    s.check("one is left");
}

MIRROR_CASE(screens, "screens over one another, with their focus", "ScreenStack") {
    auto& stack = s.col.add<wb::ScreenStack>();
    stack.layout().stretch = 1;
    const auto fill = [](wb::Widget& screen, const char* name) {
        screen.setStylePatch(wb::StylePatch{.background = Color{30, 60, 90, 255}});
        screen.add<wb::Button>(name).layout().crossAlign = wb::Align::Start;
        box(screen, 90, 20);
    };
    fill(stack.push<wb::Column>(), "first");
    s.check("one");
    stack.setTransition({.kind = wb::ScreenTransition::Kind::Slide, .seconds = 1});
    fill(stack.push<wb::Column>(), "the second");
    s.frame(5);
    s.check("another over it");
    const auto state = [&] { return std::to_string(stack.depth()); };
    s.key(wb::Key::Escape);
    s.frame(5);
    s.same("back", state());
    CHECK(stack.depth() == 1);
    s.check("the first again");
    // On its way it has moved and is half clear: with reduced motion off, in this scenario only.
    s.ctx.setReducedMotionOverride(false);
    for (const wb::SlideFrom from : {wb::SlideFrom::End, wb::SlideFrom::Start, wb::SlideFrom::Top}) {
        fill(stack.pushWith<wb::Column>({.coversBelow = false,
                                         .enter = wb::ScreenTransition{.kind = wb::ScreenTransition::Kind::Slide,
                                                                       .seconds = 1, .ease = wb::Ease::Linear, .from = from}}),
             "sliding");
        s.frame(0.5);
        s.check("on its way from " + std::to_string(static_cast<int>(from)));
        s.frame(5);
        s.check("there");
        stack.pop();
        s.frame(0.5);
        s.check("on its way out");
        s.frame(5);
        s.check("gone");
    }
}

MIRROR_CASE(files, "the file dialog, its places, columns and names", "Dialog") {
    unevenOverlays(s);
    auto fs = std::make_shared<wb::MemoryFileSystem>();
    fs->addDirectory("/home/u/art/old").addDirectory("/home/u/code").addFile("/home/u/notes.txt", 12).addFile("/home/u/shot.png", 2048);
    fs->setPlaces({{"Home", "/home/u", wb::PlaceKind::Home}, {"Art", "/home/u/art"}});
    // The buttons with the longest texts in the bar, a card of whole units.
    auto& d = s.win.overlay().add<wb::FileDialog>(fs, wb::FileDialogOptions{.mode = wb::FileDialogMode::Save,
                                                                          .defaultName = "new.txt",
                                                                          .filters = {{"Pictures", {"*.png"}}, {"All", {}}},
                                                                          .filterIndex = 1});
    s.standsAlone(d);
    d.setCardSize(wb::Size{800, 400});
    d.open();
    s.frame();
    s.check("open");
    d.navigate("/home/u/art");
    s.frame();
    s.check("another folder");
    s.key(wb::Key::Left, {.alt = true});
    s.same("Alt and the arrow of the start side", d.directory());
    CHECK(d.directory() == "/home/u");
    s.key(wb::Key::Right, {.alt = true});
    s.same("Alt and the arrow of the end side", d.directory());
    CHECK(d.directory() == "/home/u/art");
}
