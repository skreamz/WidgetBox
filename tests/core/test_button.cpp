// Button's content alignment, trailing icon and checkable state, and ButtonGroup (gap batch 7).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>
#include <memory>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/button_group.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {

constexpr wb::TextureId kGlyphAtlas{1};
constexpr float kGlyph = 0.6f * 14;  // one character's width in the test font

// A fixed-size widget.
struct Box : wb::Widget {
    wb::Size size;
    explicit Box(wb::Size s) : size(s) {}
    wb::Size measure(wb::Size) override { return size; }
};

float firstGlyphX(const wb::DrawList& dl) {
    float x = 1e9f;
    for (auto& c : dl.commands)
        if (c.texture == kGlyphAtlas)
            for (unsigned i = 0; i < c.indexCount; ++i)
                x = std::min(x, dl.vertices[dl.indices[c.indexOffset + i]].pos.x);
    return x;
}

float right(wb::Rect r) { return r.x + r.w; }

// A 400 x 200 window with a Row of buttons.
struct Rig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    wb::Row& row = win.root().add<wb::Row>();
    void frame() { ctx.update(0); }
    void click(const wb::Widget& w) {
        const wb::Vec2 p = w.bounds().center();
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p});
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p});
        ctx.update(0);
    }
    void key(wb::Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, {}});
        ctx.update(0);
    }
};

// A 300-wide Button "Hi" with a 16 x 16 leading icon and a 10 x 10 trailing icon (added first,
// so the child order differs from the layout order).
struct Aligned {
    wb::Button& b;
    Box& trail;
    Box& icon;
    explicit Aligned(wb::Row& row)
        : b(row.add<wb::Button>("Hi")), trail(b.add<Box>(wb::Size{10, 10})), icon(b.add<Box>(wb::Size{16, 16})) {
        b.layout().minSize = {300, 0};
        b.layout().crossAlign = wb::Align::Start;
        b.setTrailing(&trail);
    }
};

// Records every signal a button and its group emit, in order.
struct Log {
    std::vector<std::string> events;
    void watch(wb::Button& b, const std::string& name) {
        b.toggled.connect([this, name](bool on) { events.push_back(name + (on ? ".toggled(1)" : ".toggled(0)")); });
        b.clicked.connect([this, name] { events.push_back(name + ".clicked"); });
        b.activated.connect([this, name] { events.push_back(name + ".activated"); });
    }
    void watch(wb::ButtonGroup& g) {
        g.checkedChanged.connect([this](wb::Button* b) {
            events.push_back("changed(" + (b ? b->text() : std::string("null")) + ")");
        });
    }
};

using Events = std::vector<std::string>;

}  // namespace

// ---- Content alignment and the trailing icon ----

TEST_CASE("Button content alignment defaults to Start and leaves the layout as it was") {
    Rig r;
    auto& b = r.row.add<wb::Button>("Hi");
    CHECK(b.contentAlign() == wb::Align::Start);
    CHECK(b.trailing() == nullptr);
    b.layout().minSize = {300, 0};
    r.frame();
    CHECK(firstGlyphX(r.ctx.paintWindow(r.win)) == doctest::Approx(b.bounds().x + 12));
}

TEST_CASE("Button places the icon, text and trailing icon at Start, Center or End") {
    Rig r;
    Aligned a(r.row);
    CHECK(&a.b.setContentAlign(wb::Align::Start) == &a.b);
    r.frame();
    const wb::Rect bb = a.b.bounds();
    REQUIRE(bb.w == doctest::Approx(300));
    REQUIRE(a.b.style().padding.left == 12);
    // The group: 16 + 6 + text + 6 + 10.
    const float text = 2 * kGlyph;
    const float group = 16 + 6 + text + 6 + 10;
    const float content = 300 - 24;
    for (auto [align, offset] : {std::pair{wb::Align::Start, 0.f}, std::pair{wb::Align::Center, (content - group) / 2},
                                 std::pair{wb::Align::End, content - group}}) {
        CAPTURE(static_cast<int>(align));
        a.b.setContentAlign(align);
        CHECK(a.b.contentAlign() == align);
        r.frame();
        // A shifted group starts on a whole layout unit, rounded down.
        const float x0 = offset > 0 ? std::floor(bb.x + 12 + offset) : bb.x + 12;
        CHECK(a.icon.bounds().x == doctest::Approx(x0));
        CHECK(a.icon.bounds().x == std::floor(a.icon.bounds().x));  // no fractional x
        // The glyphs snap to whole pixels.
        CHECK(std::abs(firstGlyphX(r.ctx.paintWindow(r.win)) - (x0 + 16 + 6)) <= 0.5f);
        CHECK(a.trail.bounds().x == doctest::Approx(x0 + 16 + 6 + text + 6));
        CHECK(a.trail.bounds().w == doctest::Approx(10));
        // Vertically centred like the leading icons.
        CHECK(a.trail.bounds().y == doctest::Approx(a.icon.bounds().y + 3));
        CHECK_FALSE(a.trail.hitTestVisible());
    }
    // End is flush right, less the rounding.
    CHECK(right(a.trail.bounds()) <= right(bb) - 12 + 1e-3f);
    CHECK(right(a.trail.bounds()) > right(bb) - 13);
    // The measured width is unchanged by alignment: the children and the text, as before.
    CHECK(a.b.measure({400, 200}).w == doctest::Approx(group + 24));
}

TEST_CASE("a Button too narrow for its group elides the text and keeps the trailing icon inside") {
    Rig r;
    auto& b = r.row.add<wb::Button>("A long label");
    auto& trail = b.add<Box>(wb::Size{10, 10});
    b.setTrailing(&trail).setContentAlign(wb::Align::Center);
    b.layout().maxSize = {80, 1000};
    b.layout().crossAlign = wb::Align::Start;
    r.frame();
    REQUIRE(b.bounds().w == doctest::Approx(80));
    // No room to centre: the group starts at the content box and the icon ends at its edge.
    CHECK(firstGlyphX(r.ctx.paintWindow(r.win)) == doctest::Approx(b.bounds().x + 12));
    CHECK(right(trail.bounds()) == doctest::Approx(right(b.bounds()) - 12));
}

TEST_CASE("Button's trailing mark is cleared by null, by the child's removal and ignores strangers") {
    Rig r;
    Aligned a(r.row);
    r.frame();
    CHECK(a.b.trailing() == &a.trail);
    // A widget that is not a child is ignored.
    auto& stranger = r.row.add<Box>(wb::Size{5, 5});
    a.b.setTrailing(&stranger);
    CHECK(a.b.trailing() == &a.trail);
    a.b.setTrailing(nullptr);
    CHECK(a.b.trailing() == nullptr);
    r.frame();
    // Back in child order: the old trailing icon is first again.
    CHECK(a.trail.bounds().x == doctest::Approx(a.b.bounds().x + 12));
    a.b.setTrailing(&a.trail);
    r.frame();
    a.trail.remove();
    r.frame();
    CHECK(a.b.trailing() == nullptr);
    CHECK(a.icon.bounds().x == doctest::Approx(a.b.bounds().x + 12));
    // Moving the child to another parent clears it too.
    auto& other = a.b.add<Box>(wb::Size{8, 8});
    a.b.setTrailing(&other);
    other.moveTo(r.row);
    CHECK(a.b.trailing() == nullptr);
}

// ---- Checkable buttons ----

TEST_CASE("a checkable Button flips on a click, Space and Enter: toggled, then clicked, then activated") {
    Rig r;
    auto& b = r.row.add<wb::Button>("Like");
    CHECK_FALSE(b.checkable());
    CHECK(&b.setCheckable(true) == &b);
    CHECK(b.checkable());
    CHECK_FALSE(b.checked());
    Log log;
    log.watch(b, "b");
    r.frame();
    r.click(b);
    CHECK(b.checked());
    CHECK(b.state().has(wb::WidgetState::Checked));
    CHECK(log.events == Events{"b.toggled(1)", "b.clicked", "b.activated"});
    log.events.clear();
    b.focus();
    r.key(wb::Key::Space);
    CHECK_FALSE(b.checked());
    CHECK_FALSE(b.state().has(wb::WidgetState::Checked));
    CHECK(log.events == Events{"b.toggled(0)", "b.clicked", "b.activated"});
    log.events.clear();
    r.key(wb::Key::Enter);
    CHECK(b.checked());
    CHECK(log.events == Events{"b.toggled(1)", "b.clicked", "b.activated"});
}

TEST_CASE("setChecked is silent, needs a checkable Button, and setCheckable(false) unchecks") {
    Rig r;
    auto& b = r.row.add<wb::Button>("Like");
    Log log;
    log.watch(b, "b");
    b.setChecked(true);  // not checkable: ignored
    CHECK_FALSE(b.checked());
    b.setCheckable(true);
    CHECK(&b.setChecked(true) == &b);
    CHECK(b.checked());
    CHECK(b.state().has(wb::WidgetState::Checked));
    b.setChecked(true);
    b.setChecked(false);
    b.setChecked(true);
    CHECK(log.events.empty());
    b.setCheckable(false);
    CHECK_FALSE(b.checked());
    CHECK_FALSE(b.state().has(wb::WidgetState::Checked));
    CHECK(log.events.empty());
    // A plain Button's click only clicks.
    r.frame();
    r.click(b);
    CHECK(log.events == Events{"b.clicked", "b.activated"});
    CHECK_FALSE(b.checked());
}

TEST_CASE("a toggled slot that removes its checkable Button stops the click and the activation") {
    Rig r;
    auto& b = r.row.add<wb::Button>("X");
    b.setCheckable(true);
    int clicks = 0, acts = 0;
    bool gone = false;
    b.toggled.connect([&](bool) { b.remove(); });
    b.clicked.connect([&] { ++clicks; });
    b.activated.connect([&] { ++acts; });
    b.destroyed.connect([&] { gone = true; });
    r.frame();
    r.click(b);
    r.frame();
    CHECK(gone);
    CHECK(clicks == 0);
    CHECK(acts == 0);  // runActivate skips a widget awaiting removal
    CHECK(r.row.children().empty());
}

// ---- ButtonGroup ----

TEST_CASE("an exclusive ButtonGroup keeps one button checked") {
    Rig r;
    auto& a = r.row.add<wb::Button>("a");
    auto& b = r.row.add<wb::Button>("b");
    auto& c = r.row.add<wb::Button>("c");
    wb::ButtonGroup g;
    CHECK(g.exclusive());
    CHECK(g.checked() == nullptr);
    g.add(a);
    g.add(b);
    g.add(c);
    g.add(c);  // twice: once
    CHECK(g.buttons().size() == 3);
    CHECK(a.checkable());  // add makes it checkable
    CHECK(c.checkable());
    Log log;
    log.watch(a, "a");
    log.watch(b, "b");
    log.watch(g);
    r.frame();

    r.click(a);
    CHECK(g.checked() == &a);
    CHECK(log.events == Events{"a.toggled(1)", "changed(a)", "a.clicked", "a.activated"});
    log.events.clear();

    r.click(b);
    CHECK(g.checked() == &b);
    CHECK(b.checked());
    CHECK_FALSE(a.checked());
    // As Radio: toggled(false) on the one the group unchecked, then toggled(true) on this one.
    CHECK(log.events == Events{"a.toggled(0)", "b.toggled(1)", "changed(b)", "b.clicked", "b.activated"});
    log.events.clear();

    // Clicking the checked button leaves it checked, with no toggled and no checkedChanged.
    r.click(b);
    CHECK(b.checked());
    CHECK(g.checked() == &b);
    CHECK(log.events == Events{"b.clicked", "b.activated"});
    log.events.clear();

    // setChecked: the group unchecks the others and emits checkedChanged; toggled stays silent.
    a.setChecked(true);
    CHECK(g.checked() == &a);
    CHECK_FALSE(b.checked());
    CHECK(log.events == Events{"changed(a)"});
    log.events.clear();
    a.setChecked(true);  // no change: nothing
    CHECK(log.events.empty());
    a.setChecked(false);  // an exclusive group may end with none checked
    CHECK(g.checked() == nullptr);
    CHECK(log.events == Events{"changed(null)"});
}

TEST_CASE("ButtonGroup add, remove and setExclusive") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{400, 200}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a");
    auto& b = row.add<wb::Button>("b");
    a.setCheckable(true).setChecked(true);
    b.setCheckable(true).setChecked(true);
    wb::ButtonGroup g;
    Log log;
    log.watch(g);
    g.add(a);
    g.add(b);  // a is already checked: b is unchecked, silently
    CHECK(g.checked() == &a);
    CHECK_FALSE(b.checked());
    CHECK(log.events.empty());

    CHECK(&g.setExclusive(false) == &g);
    CHECK_FALSE(g.exclusive());
    b.setChecked(true);
    CHECK(a.checked());
    CHECK(b.checked());
    CHECK(g.checked() == &a);  // the first checked, in add order
    CHECK(log.events == Events{"changed(a)"});
    log.events.clear();
    // Back to exclusive: the first checked stays, the rest are unchecked silently.
    g.setExclusive(true);
    CHECK(a.checked());
    CHECK_FALSE(b.checked());
    CHECK(log.events.empty());

    // remove: the button leaves, keeps its state, and is checkable on its own.
    g.remove(a);
    CHECK(g.checked() == nullptr);
    CHECK(g.buttons().size() == 1);
    CHECK(a.checked());
    CHECK(a.checkable());
    g.remove(a);  // not a member: nothing
    b.setChecked(true);
    CHECK(a.checked());  // no longer in b's group
    CHECK(log.events == Events{"changed(b)"});

    // A button joins one group at a time: adding it to another takes it out of the first.
    wb::ButtonGroup g2;
    g2.add(b);
    CHECK(g.buttons().empty());
    CHECK(g2.checked() == &b);
    // setCheckable(false) takes a button out of its group.
    b.setCheckable(false);
    CHECK(g2.buttons().empty());
}

TEST_CASE("a non-exclusive ButtonGroup lets each button toggle") {
    Rig r;
    auto& a = r.row.add<wb::Button>("a");
    auto& b = r.row.add<wb::Button>("b");
    wb::ButtonGroup g;
    g.setExclusive(false);
    g.add(a);
    g.add(b);
    Log log;
    log.watch(a, "a");
    log.watch(g);
    r.frame();
    r.click(a);
    r.click(b);
    CHECK(a.checked());
    CHECK(b.checked());
    r.click(a);  // clicking a checked one unchecks it
    CHECK_FALSE(a.checked());
    CHECK(g.checked() == &b);
    CHECK(log.events == Events{"a.toggled(1)", "changed(a)", "a.clicked", "a.activated", "changed(a)",
                               "a.toggled(0)", "changed(b)", "a.clicked", "a.activated"});
}

// ---- Review Focus 1: destruction on either side ----

TEST_CASE("a Button removed or destroyed leaves its ButtonGroup") {
    Rig r;
    auto& a = r.row.add<wb::Button>("a");
    auto& b = r.row.add<wb::Button>("b");
    wb::ButtonGroup g;
    g.add(a);
    g.add(b);
    a.setChecked(true);
    r.frame();
    a.remove();
    r.frame();
    CHECK(g.checked() == nullptr);
    CHECK(g.buttons().size() == 1);
    CHECK(g.buttons()[0] == &b);
    r.click(b);
    CHECK(g.checked() == &b);

    // A Button outside any window, destroyed directly.
    auto loose = std::make_unique<wb::Button>("loose");
    g.add(*loose);
    loose->setChecked(true);
    CHECK(g.checked() == loose.get());
    CHECK_FALSE(b.checked());
    loose.reset();
    CHECK(g.checked() == nullptr);
    CHECK(g.buttons().size() == 1);
}

TEST_CASE("a ButtonGroup destroyed before its buttons leaves them working on their own") {
    Rig r;
    auto& a = r.row.add<wb::Button>("a");
    auto& b = r.row.add<wb::Button>("b");
    auto g = std::make_unique<wb::ButtonGroup>();
    g->add(a);
    g->add(b);
    a.setChecked(true);
    g.reset();
    r.frame();
    r.click(b);  // no group: b checks without unchecking a
    CHECK(a.checked());
    CHECK(b.checked());
    r.click(b);
    CHECK_FALSE(b.checked());
    // A later group takes them in.
    wb::ButtonGroup g2;
    g2.add(a);
    g2.add(b);
    CHECK(g2.checked() == &a);
}

TEST_CASE("slots may destroy the group or the button that emitted") {
    Rig r;
    auto& a = r.row.add<wb::Button>("a");
    auto& b = r.row.add<wb::Button>("b");
    auto g = std::make_unique<wb::ButtonGroup>();
    g->add(a);
    g->add(b);
    int clicks = 0;
    a.clicked.connect([&] { ++clicks; });

    SUBCASE("checkedChanged destroys the group") {
        g->checkedChanged.connect([&](wb::Button*) { g.reset(); });
        r.frame();
        r.click(a);
        CHECK(g == nullptr);
        CHECK(a.checked());
        CHECK(clicks == 1);
        r.click(b);  // on its own now
        CHECK(a.checked());
    }
    SUBCASE("toggled destroys the group") {
        a.toggled.connect([&](bool) { g.reset(); });
        r.frame();
        r.click(a);
        CHECK(g == nullptr);
        CHECK(clicks == 1);
    }
    SUBCASE("checkedChanged removes the button") {
        bool gone = false;
        a.destroyed.connect([&] { gone = true; });
        g->checkedChanged.connect([&](wb::Button* x) { if (x) x->remove(); });
        r.frame();
        r.click(a);
        r.frame();
        CHECK(gone);
        CHECK(g->checked() == nullptr);
        CHECK(g->buttons().size() == 1);
    }
    SUBCASE("setChecked's checkedChanged destroys the group") {
        g->checkedChanged.connect([&](wb::Button*) { g.reset(); });
        b.setChecked(true);
        CHECK(g == nullptr);
        CHECK(b.checked());
        a.setChecked(true);
        CHECK(b.checked());
    }
}

TEST_CASE("a toggled(false) slot may destroy the group, another button or the activated one") {
    Rig r;
    auto& a = r.row.add<wb::Button>("a");
    auto& c = r.row.add<wb::Button>("c");
    auto g = std::make_unique<wb::ButtonGroup>();
    g->add(a);
    g->add(c);
    a.setChecked(true);
    Log log;
    log.watch(a, "a");
    log.watch(c, "c");
    log.watch(*g);
    r.frame();

    SUBCASE("the group") {
        a.toggled.connect([&](bool on) { if (!on) g.reset(); });
        r.click(c);
        CHECK(g == nullptr);
        CHECK_FALSE(a.checked());
        CHECK(c.checked());
        // No checkedChanged: the group is gone.
        CHECK(log.events == Events{"a.toggled(0)", "c.toggled(1)", "c.clicked", "c.activated"});
    }
    SUBCASE("a button in no window, deleted") {
        auto loose = std::make_unique<wb::Button>("loose");
        g->add(*loose);
        a.toggled.connect([&](bool on) { if (!on) loose.reset(); });
        r.click(c);
        CHECK(loose == nullptr);
        CHECK(g->buttons().size() == 2);
        CHECK(log.events == Events{"a.toggled(0)", "c.toggled(1)", "changed(c)", "c.clicked", "c.activated"});
    }
    SUBCASE("the unchecked button itself, in no window") {
        auto loose = std::make_unique<wb::Button>("loose");
        g->add(*loose);
        loose->setChecked(true);  // unchecks a
        loose->toggled.connect([&](bool on) { if (!on) loose.reset(); });
        log.events.clear();
        r.click(c);
        CHECK(loose == nullptr);
        CHECK(g->checked() == &c);
        CHECK(log.events == Events{"c.toggled(1)", "changed(c)", "c.clicked", "c.activated"});
    }
    SUBCASE("the activated button") {
        bool gone = false;
        c.destroyed.connect([&] { gone = true; });
        a.toggled.connect([&](bool on) { if (!on) c.remove(); });
        r.click(c);
        r.frame();
        CHECK(gone);
        CHECK(log.events == Events{"a.toggled(0)"});
        CHECK(g->checked() == nullptr);
    }
    SUBCASE("the activated button, taken out of the group") {
        a.toggled.connect([&](bool on) { if (!on) g->remove(c); });
        r.click(c);
        CHECK(c.checked());
        CHECK(g->buttons() == std::vector<wb::Button*>{&a});
        // The group lives, so it still reports its state (none of its buttons checked).
        CHECK(log.events == Events{"a.toggled(0)", "c.toggled(1)", "changed(null)", "c.clicked", "c.activated"});
    }
    SUBCASE("the group, replaced by another at the same address") {
        a.toggled.connect([&](bool on) {
            if (on) return;
            g.reset();
            g = std::make_unique<wb::ButtonGroup>();  // may reuse the address
            g->add(c);
            log.watch(*g);
        });
        r.click(c);
        // The group that was checking is gone; the new one has no report of it.
        CHECK(log.events == Events{"a.toggled(0)", "c.toggled(1)", "c.clicked", "c.activated"});
    }
    SUBCASE("a slot that checks the unchecked button again") {
        a.toggled.connect([&](bool on) { if (!on) a.setChecked(true); });
        r.click(c);
        // setChecked unchecked c and reported a; c's toggled(true) no longer holds, so it is
        // not emitted, and the group's report is the state as it is.
        CHECK(a.checked());
        CHECK_FALSE(c.checked());
        CHECK(log.events == Events{"a.toggled(0)", "changed(a)", "changed(a)", "c.clicked", "c.activated"});
    }
}

// ---- Themes ----

TEST_CASE("every built-in theme styles a checked Button apart from its other states") {
    using S = wb::WidgetState;
    for (const auto& theme : {wb::themes::dark(), wb::themes::light(), wb::themes::editorDark(), wb::themes::editorLight()}) {
        const auto& pal = theme->tokens().palette;
        // Far enough apart to see: the largest channel difference.
        auto apart = [](wb::Color x, wb::Color y) {
            const int d = std::max({std::abs(x.r - y.r), std::abs(x.g - y.g), std::abs(x.b - y.b)});
            return d >= 24;
        };
        struct Tag { const char* tag; wb::Color border, text; };
        for (const Tag& t : {Tag{"", pal.primary, pal.text}, Tag{"primary", pal.primary, pal.onPrimary},
                             Tag{"danger", pal.danger, pal.onPrimary}}) {
            CAPTURE(std::string(t.tag));
            auto bg = [&](wb::WidgetStates s) { return theme->resolve("Button", t.tag, s).background; };
            const wb::Style checked = theme->resolve("Button", t.tag, S::Checked);
            CHECK(checked.border == t.border);  // a danger button keeps a danger border
            CHECK(apart(checked.background, bg({})));
            CHECK(apart(checked.background, bg(S::Hovered)));
            CHECK(apart(checked.background, bg(S::Pressed)));
            // Hover and press still show on a checked button.
            CHECK(bg(S::Checked | S::Hovered) != checked.background);
            CHECK(bg(S::Checked | S::Pressed) != bg(S::Checked | S::Hovered));
            CHECK(apart(bg(S::Checked | S::Hovered), bg(S::Hovered)));
            CHECK(apart(bg(S::Checked | S::Pressed), bg(S::Pressed)));
            // The text stays readable: the colour the tag's text already has.
            CHECK(checked.foreground == t.text);
        }
    }
}

// ---- Shrink to fit ----

namespace {
// The font size of the first glyph drawn (its quad is 1.2 of it high), and how many glyphs there are.
std::pair<float, int> drawnText(const wb::DrawList& dl) {
    float size = 0;
    int glyphs = 0;
    for (const auto& c : dl.commands) {
        if (c.texture != kGlyphAtlas) continue;
        if (glyphs == 0) {
            float lo = 1e9f, hi = -1e9f;
            for (unsigned i = 0; i < 6; ++i) {
                const float y = dl.vertices[dl.indices[c.indexOffset + i]].pos.y;
                lo = std::min(lo, y);
                hi = std::max(hi, y);
            }
            size = (hi - lo) / 1.2f;
        }
        glyphs += static_cast<int>(c.indexCount / 6);
    }
    return {size, glyphs};
}

// A Button of font size 20 at a fixed width, 10 padding at its sides.
struct ShrinkingButton {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{600, 200}});
    wb::Button& b;
    explicit ShrinkingButton(std::string text) : b(win.root().add<wb::Canvas>().add<wb::Button>(std::move(text))) {
        b.setStylePatch(wb::StylePatch{.padding = wb::Insets{10, 0, 10, 0}, .fontSize = 20});
    }
    void width(float w) { b.layout().offsets = wb::Insets{5, 5, 5 + w, 45}; }
    const wb::DrawList& draw() {
        ctx.update(0);
        return ctx.paintWindow(win);
    }
    float size() { return drawnText(draw()).first; }
};
}  // namespace

TEST_CASE("a Button shrinks its text to the room, and gets the full size back") {
    ShrinkingButton s("abcdefghij");  // 120 wide
    CHECK(s.b.shrinkToFit() == 0);
    s.width(80);
    CHECK(s.size() == doctest::Approx(20));
    CHECK(drawnText(s.draw()).second < 10);
    const wb::Size asked = s.b.measure({600, 200});
    CHECK(&s.b.setShrinkToFit(8) == &s.b);
    CHECK(s.b.shrinkToFit() == 8);
    CHECK(s.b.measure({600, 200}) == asked);
    CHECK(s.size() == doctest::Approx(10));
    CHECK(drawnText(s.draw()).second == 10);
    s.width(110);
    CHECK(s.size() == doctest::Approx(15));
    s.width(asked.w);
    CHECK(s.size() == doctest::Approx(20));
    // A longer text, and a shorter one.
    s.b.setText("abcdefghijkl");
    CHECK(s.size() == doctest::Approx(16.5f));
    s.b.setText("ab");
    CHECK(s.size() == doctest::Approx(20));
    s.width(70);
    s.b.setText("abcdefghij");
    CHECK(s.size() == doctest::Approx(8));
    s.b.setShrinkToFit(std::nanf(""));
    CHECK(s.b.shrinkToFit() == 0);
    CHECK(s.size() == doctest::Approx(20));
}

TEST_CASE("at the least size a Button's text elides") {
    ShrinkingButton s("abcdefghij");
    s.b.setShrinkToFit(10);
    s.width(56);  // 36 for the text: 6 cells of 6
    CHECK(s.size() == doctest::Approx(10));
    CHECK(drawnText(s.draw()).second == 6);
    s.width(20);
    CHECK(drawnText(s.draw()).second <= 1);
}

TEST_CASE("a larger text size fits a Button again") {
    ShrinkingButton s("abcdefghij");
    s.b.setShrinkToFit(8);
    s.width(140);
    CHECK(s.size() == doctest::Approx(20));
    wb::ScalePreset p = s.ctx.scalePreset();
    p.fontScale = 2;
    s.ctx.setScalePreset(p);
    CHECK(s.size() == doctest::Approx(20));  // of 40
    s.width(60);
    CHECK(s.size() == doctest::Approx(16));  // the least size, twice
    p.fontScale = 1;
    s.ctx.setScalePreset(p);
    s.width(140);
    CHECK(s.size() == doctest::Approx(20));
}

TEST_CASE("a Button with an icon and a trailing child") {
    for (const wb::LayoutDirection d : {wb::LayoutDirection::LeftToRight, wb::LayoutDirection::RightToLeft})
        for (const wb::Align a : {wb::Align::Start, wb::Align::Center, wb::Align::End}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(static_cast<int>(a));
            ShrinkingButton s("abcdefghij");
            s.ctx.setLayoutDirection(d);
            auto& icon = s.b.add<Box>(wb::Size{16, 16});
            auto& trail = s.b.add<Box>(wb::Size{10, 10});
            s.b.setTrailing(&trail).setContentAlign(a).setShrinkToFit(8);
            // 77.5 for the text, beside 16 + 6 + 6 + 10: 12.5 fits, 75 wide.
            s.width(20 + 38 + 77.5f);
            CHECK(s.size() == doctest::Approx(12.5f));
            CHECK(drawnText(s.draw()).second == 10);
            CHECK(icon.bounds().w == 16);
            CHECK(trail.bounds().w == 10);
            // The group is 75 + 38 wide, and its parts stay 6 apart.
            const bool mirror = d == wb::LayoutDirection::RightToLeft;
            const wb::Rect& first = mirror ? trail.bounds() : icon.bounds();
            const wb::Rect& last = mirror ? icon.bounds() : trail.bounds();
            CHECK(right(last) - first.x == doctest::Approx(75 + 38));
            CHECK(std::abs(firstGlyphX(s.draw()) - (right(first) + 6)) <= 0.6f);
            const float spare = a == wb::Align::Start ? 0.f : a == wb::Align::Center ? 1.f : 2.f;
            CHECK(icon.bounds().x == doctest::Approx(mirror ? 5 + 125.5f - spare - 16 : 15 + spare));
            // Less room, and the full size again.
            s.width(20 + 38 + 60);
            CHECK(s.size() == doctest::Approx(10));
            s.width(300);
            CHECK(s.size() == doctest::Approx(20));
        }
}
