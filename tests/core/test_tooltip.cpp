#include <doctest/doctest.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;

void ptr(wb::Context& c, wb::Window& w, PointerAction a, wb::Vec2 p, PointerType t = PointerType::Mouse,
         std::uint64_t id = 0) {
    c.queueEvent(w.id(), wb::PointerEvent{a, t, p, 0, id});
    c.update(0);
}

template <class T>
T& place(T& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

// The window's tooltip while it shows, else null.
wb::Popup* shown(wb::Window& w) {
    for (auto& c : w.overlay().children())
        if (c->typeName() == "Tooltip")
            if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->isOpen()) return p;
    return nullptr;
}

std::size_t tooltipCount(wb::Window& w) {
    std::size_t n = 0;
    for (auto& c : w.overlay().children()) n += c->typeName() == "Tooltip";
    return n;
}

float bottom(wb::Rect r) { return r.y + r.h; }

// A 400 x 300 window: `a` (tooltip "Save") and `b` (no tooltip) side by side at the top, and
// `under` right below `a`, where a's tooltip shows.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    wb::Button& a;
    wb::Button& b;
    wb::Button& under;
    int underClicks = 0;

    Fixture()
        : win(ctx.createWindow({.size = {400, 300}})),
          canvas(win.root().add<wb::Canvas>()),
          a(place(canvas.add<wb::Button>("A"), 20, 20, 120, 50)),
          b(place(canvas.add<wb::Button>("B"), 200, 20, 300, 50)),
          under(place(canvas.add<wb::Button>("under"), 0, 52, 140, 120)) {
        a.setTooltip("Save");
        under.onClick([this] { ++underClicks; });
        ctx.update(0);
    }
    void hoverA() { ptr(ctx, win, PointerAction::Move, a.bounds().center()); }
    // Hovers `a` and waits out the delay.
    void showA() {
        hoverA();
        ctx.update(0.6);
        REQUIRE(shown(win));
    }
};

}  // namespace

TEST_CASE("setTooltip stores the text") {
    wb::Widget w;
    CHECK(w.tooltip().empty());
    CHECK(&w.setTooltip("hello") == &w);
    CHECK(w.tooltip() == "hello");
    CHECK(wb::Window::kTooltipDelay == 0.5);
}

TEST_CASE("a tooltip appears after 0.5 s of mouse hover and not before") {
    Fixture f;
    f.hoverA();
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0.49);
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0.02);
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    CHECK(t->label() == "Save");
    CHECK(t->anchor() == &f.a);
    CHECK(t->role() == wb::Role::Tooltip);
    CHECK_FALSE(t->dismissible());
    CHECK_FALSE(t->hitTestVisible());
    CHECK(t->children().empty());
    // Centred below the widget, with the Popup gap.
    CHECK(t->bounds().center().x == doctest::Approx(f.a.bounds().center().x));
    CHECK(t->bounds().y == doctest::Approx(bottom(f.a.bounds()) + 4));
    // Its style: "Tooltip" rules, 12 high text plus the {8, 4, 8, 4} padding.
    const wb::Style& s = t->style();
    CHECK(s.fontSize == 12);
    CHECK(s.padding.left == 8);
    CHECK(s.padding.top == 4);
    CHECK(s.background == f.ctx.theme().tokens().palette.surfaceRaised);
    CHECK(t->bounds().h == doctest::Approx(12 * 1.2f + 8));
    CHECK(t->bounds().w == doctest::Approx(4 * 12 * 0.6f + 16));
    // It is painted.
    const auto& dl = f.ctx.paintWindow(f.win);
    bool inside = false;
    for (const auto& v : dl.vertices)
        if (t->bounds().contains(v.pos)) inside = true;
    CHECK(inside);
}

TEST_CASE("a pen hover shows a tooltip too") {
    Fixture f;
    ptr(f.ctx, f.win, PointerAction::Move, f.a.bounds().center(), PointerType::Pen, 7);
    f.ctx.update(0.5);
    CHECK(shown(f.win));
}

TEST_CASE("resting longer still shows one tooltip, and hovering again reuses it") {
    Fixture f;
    f.showA();
    f.ctx.update(5);
    CHECK(shown(f.win));
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.hoverA();
    f.ctx.update(0.5);
    CHECK(shown(f.win));
    CHECK(tooltipCount(f.win) == 1);
}

TEST_CASE("moving to another widget, pressing, scrolling or a key-down hides the tooltip") {
    Fixture f;
    f.showA();
    SUBCASE("another widget") {
        ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
        CHECK_FALSE(shown(f.win));
        f.ctx.update(1);  // b has no tooltip
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("leaving the window") {
        ptr(f.ctx, f.win, PointerAction::Leave, f.a.bounds().center());
        CHECK_FALSE(shown(f.win));
        f.ctx.update(1);
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("a press") {
        ptr(f.ctx, f.win, PointerAction::Down, f.a.bounds().center());
        CHECK_FALSE(shown(f.win));
        f.ctx.update(1);  // held: nothing comes back
        CHECK_FALSE(shown(f.win));
        ptr(f.ctx, f.win, PointerAction::Up, f.a.bounds().center());
        f.ctx.update(1);  // the hover did not change: still hidden
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("a press by another pointer") {
        ptr(f.ctx, f.win, PointerAction::Down, f.b.bounds().center(), PointerType::Touch, 3);
        CHECK_FALSE(shown(f.win));
        ptr(f.ctx, f.win, PointerAction::Up, f.b.bounds().center(), PointerType::Touch, 3);
    }
    SUBCASE("a scroll") {
        f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{f.a.bounds().center(), {0, -1}});
        f.ctx.update(0);
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("a key-down") {
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::A, true});
        f.ctx.update(0);
        CHECK_FALSE(shown(f.win));
    }
    // Hovering again restarts the delay.
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.hoverA();
    f.ctx.update(0.49);
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0.02);
    CHECK(shown(f.win));
}

TEST_CASE("a hover change before the delay cancels the pending tooltip") {
    Fixture f;
    f.hoverA();
    f.ctx.update(0.3);
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.hoverA();
    f.ctx.update(0.3);  // 0.6 s since the first hover, 0.3 s since the second
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0.21);
    CHECK(shown(f.win));
}

TEST_CASE("touch hover never shows a tooltip") {
    Fixture f;
    ptr(f.ctx, f.win, PointerAction::Down, f.a.bounds().center(), PointerType::Touch, 1);
    REQUIRE((f.a.state() & wb::WidgetState::Hovered) != 0);
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    ptr(f.ctx, f.win, PointerAction::Move, f.a.bounds().center() + wb::Vec2{1, 0}, PointerType::Touch, 1);
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    ptr(f.ctx, f.win, PointerAction::Up, f.a.bounds().center(), PointerType::Touch, 1);
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    CHECK(tooltipCount(f.win) == 0);
}

TEST_CASE("the nearest ancestor's tooltip text is used") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& panel = win.root().add<wb::Panel>();
    panel.setTooltip("outer");
    auto& row = panel.add<wb::Row>();
    auto& plain = row.add<wb::Button>("plain");
    auto& own = row.add<wb::Button>("own");
    own.setTooltip("inner");
    ctx.update(0);
    ptr(ctx, win, PointerAction::Move, plain.bounds().center());
    ctx.update(0.5);
    REQUIRE(shown(win));
    CHECK(shown(win)->label() == "outer");
    CHECK(shown(win)->anchor() == &plain);  // below the hovered widget
    ptr(ctx, win, PointerAction::Move, own.bounds().center());
    CHECK_FALSE(shown(win));
    ctx.update(0.5);
    REQUIRE(shown(win));
    CHECK(shown(win)->label() == "inner");
    CHECK(shown(win)->anchor() == &own);
}

TEST_CASE("a shown tooltip never takes hover or clicks") {
    Fixture f;
    f.showA();
    wb::Popup* t = shown(f.win);
    const wb::Vec2 onTooltip = t->bounds().center();
    REQUIRE(f.under.bounds().contains(onTooltip));
    ptr(f.ctx, f.win, PointerAction::Move, onTooltip);
    CHECK((f.under.state() & wb::WidgetState::Hovered) != 0);
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));  // under has no tooltip
    // Show it again and click straight through it.
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.showA();
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, onTooltip});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, onTooltip});
    f.ctx.update(0);
    CHECK(f.underClicks == 1);
}

TEST_CASE("a tooltip over an open popup does not dismiss it") {
    Fixture f;
    auto& pop = f.win.overlay().add<wb::Popup>();
    auto& inPopup = pop.add<wb::Button>("in popup");
    inPopup.setTooltip("tip");
    pop.open(f.b);
    f.ctx.update(0);
    ptr(f.ctx, f.win, PointerAction::Move, inPopup.bounds().center());
    f.ctx.update(0.5);
    REQUIRE(shown(f.win));
    CHECK(pop.isOpen());
    // Escape closes the dropdown-like popup (the tooltip hides on the key-down first).
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Escape, true});
    f.ctx.update(0);
    CHECK_FALSE(shown(f.win));
    CHECK_FALSE(pop.isOpen());
}

TEST_CASE("a long tooltip wraps at 320 and stays inside the window") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {600, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& a = place(canvas.add<wb::Button>("A"), 540, 20, 590, 50);
    a.setTooltip(std::string(200, 'x') + " " + std::string(30, 'y'));
    ctx.update(0);
    ptr(ctx, win, PointerAction::Move, a.bounds().center());
    ctx.update(0.5);
    wb::Popup* t = shown(win);
    REQUIRE(t);
    CHECK(t->bounds().w <= 320 + 16 + 0.01f);
    CHECK(t->bounds().h > 12 * 1.2f * 2);  // more than one line
    CHECK(t->bounds().x + t->bounds().w <= 600 + 0.01f);
}

TEST_CASE("a tooltip wraps at the width it is arranged with after a cached measure") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {600, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& a = place(canvas.add<wb::Button>("A"), 20, 20, 70, 50);
    std::string text;
    for (int i = 0; i < 60; ++i) text += "xxxx ";
    a.setTooltip(text);
    ctx.update(0);
    ptr(ctx, win, PointerAction::Move, a.bounds().center());
    ctx.update(0.5);
    REQUIRE(shown(win));
    // The furthest right a glyph of the tooltip reaches, from the tooltip's left edge.
    auto textWidth = [&] {
        const wb::DrawList& dl = ctx.paintWindow(win);
        float x1 = -1e9f;
        for (auto& c : dl.commands)
            if (c.texture == wb::TextureId{1})
                for (unsigned i = 0; i < c.indexCount; ++i)
                    x1 = std::max(x1, dl.vertices[dl.indices[c.indexOffset + i]].pos.x);
        return x1 - shown(win)->bounds().x;
    };
    const float wide = textWidth();
    CHECK(wide > 250);
    // Measured at 200 wide (wrapping at 184), then at 600 again: that measure is a cache hit.
    win.resize({200, 300});
    ctx.update(0);
    REQUIRE(shown(win));
    CHECK(textWidth() < 200);
    win.resize({600, 300});
    ctx.update(0);
    REQUIRE(shown(win));
    CHECK(shown(win)->bounds().w > 250);
    CHECK(textWidth() == doctest::Approx(wide));
}

TEST_CASE("destroying the window with a pending tooltip, then update(1), is safe") {
    wb::Context ctx;
    auto& keep = ctx.createWindow({.size = {100, 100}});
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& a = win.root().add<wb::Button>("A");
    a.setTooltip("tip");
    ctx.update(0);
    ptr(ctx, win, PointerAction::Move, a.bounds().center());
    SUBCASE("pending") {}
    SUBCASE("shown") {
        ctx.update(0.5);
        REQUIRE(shown(win));
    }
    ctx.destroyWindow(win);
    ctx.update(1);
    ctx.update(1);
    CHECK(ctx.windows().size() == 1);
    CHECK(ctx.windows()[0] == &keep);
}

TEST_CASE("destroying the Context with a pending tooltip is safe") {
    auto ctx = std::make_unique<wb::Context>();
    auto& win = ctx->createWindow({.size = {400, 300}});
    auto& a = win.root().add<wb::Button>("A");
    a.setTooltip("tip");
    ctx->update(0);
    ptr(*ctx, win, PointerAction::Move, a.bounds().center());
    ctx.reset();
}

TEST_CASE("removing the hovered widget while its tooltip shows hides it safely") {
    Fixture f;
    f.showA();
    SUBCASE("directly") { f.a.remove(); }
    SUBCASE("from a timer (deferred)") {
        f.ctx.addTimer(0, [&] { f.a.remove(); });
        f.ctx.update(0);
    }
    SUBCASE("hidden") { f.a.setVisible(false); }
    CHECK_FALSE(shown(f.win));
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    f.ctx.paintWindow(f.win);
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.ctx.update(1);
}

TEST_CASE("removing the hovered widget or its tooltip source while the tooltip is pending is safe") {
    Fixture f;
    auto& panel = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
    panel.setTooltip("panel");
    auto& inner = panel.add<wb::Button>("inner");
    f.ctx.update(0);
    ptr(f.ctx, f.win, PointerAction::Move, inner.bounds().center());
    f.ctx.update(0.3);
    SUBCASE("the hovered widget") { inner.remove(); }
    SUBCASE("the ancestor with the text") { panel.remove(); }
    SUBCASE("a Dropdown with a tooltip") {
        auto& dd = place(f.canvas.add<wb::Dropdown>(std::vector<std::string>{"a", "b"}), 20, 200, 150, 240);
        dd.setTooltip("choose");
        f.ctx.update(0);
        ptr(f.ctx, f.win, PointerAction::Move, dd.bounds().center());
        f.ctx.update(0.3);
        dd.remove();
    }
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    f.ctx.update(1);
}

TEST_CASE("removing the tooltip popup itself is safe") {
    Fixture f;
    f.showA();
    wb::Popup* t = shown(f.win);
    t->remove();
    CHECK(tooltipCount(f.win) == 0);
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.hoverA();
    f.ctx.update(0.5);
    CHECK(shown(f.win));
    CHECK(tooltipCount(f.win) == 1);
}

TEST_CASE("hiding the overlay hides the tooltip, and the next hover shows it again") {
    Fixture f;
    f.showA();
    f.win.overlay().setVisible(false);
    CHECK_FALSE(shown(f.win));
    f.win.overlay().setVisible(true);
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.hoverA();
    f.ctx.update(0.5);
    CHECK(shown(f.win));
}

TEST_CASE("changing or clearing the tooltip text of the hovered widget hides its tooltip") {
    Fixture f;
    SUBCASE("shown, cleared") {
        f.showA();
        f.a.setTooltip("");
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("shown, changed") {
        f.showA();
        f.a.setTooltip("Save as");
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("pending, cleared") {
        f.hoverA();
        f.a.setTooltip("");
        f.ctx.update(1);
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("an ancestor's text cleared") {
        f.a.setTooltip("");
        f.canvas.setTooltip("canvas");
        f.ctx.update(0);
        f.hoverA();
        f.ctx.update(0.5);
        REQUIRE(shown(f.win));
        f.canvas.setTooltip("");
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("unchanged text keeps it") {
        f.showA();
        f.a.setTooltip("Save");
        CHECK(shown(f.win));
    }
    f.ctx.update(1);
}

TEST_CASE("setTooltip keeps the widget's own type in a fluent chain") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& col = win.root().add<wb::Column>();
    int clicks = 0;
    wb::Button& b = col.add<wb::Button>("b").setTooltip("tip").onClick([&] { ++clicks; });
    CHECK(b.tooltip() == "tip");
    static_assert(std::is_same_v<decltype(col.add<wb::Label>("l").setTooltip("t")), wb::Label&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Checkbox>("c").setTooltip("t")), wb::Checkbox&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Radio>("r").setTooltip("t")), wb::Radio&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Slider>().setTooltip("t")), wb::Slider&>);
    static_assert(std::is_same_v<decltype(col.add<wb::ProgressBar>().setTooltip("t")), wb::ProgressBar&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Dropdown>().setTooltip("t")), wb::Dropdown&>);
    static_assert(std::is_same_v<decltype(col.add<wb::TextField>().setTooltip("t")), wb::TextField&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Image>(wb::TextureId{1}, wb::Size{1, 1}).setTooltip("t")),
                                 wb::Image&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Panel>().setTooltip("t")), wb::Panel&>);
    static_assert(std::is_same_v<decltype(col.add<wb::ScrollArea>().setTooltip("t")), wb::ScrollArea&>);
    // Through a base reference it is still Widget::setTooltip.
    wb::Widget& asWidget = b;
    CHECK(&asWidget.setTooltip("other") == &asWidget);
    CHECK(b.tooltip() == "other");
}

namespace {

// Answers "left" over its left half and "right" over its right half, anchored at that half.
// Mode Empty answers an empty text everywhere; Absent answers nothing (nullopt).
struct SpotWidget : wb::Canvas {
    enum class Mode { Halves, Empty, Absent };
    Mode mode = Mode::Halves;
    SpotWidget() { setHitTestVisible(true); }
    wb::Rect leftHalf() const { return {bounds().x, bounds().y, bounds().w * 0.5f, bounds().h}; }
    wb::Rect rightHalf() const {
        return {bounds().x + bounds().w * 0.5f, bounds().y, bounds().w * 0.5f, bounds().h};
    }
    std::optional<wb::TooltipSpot> tooltipAt(wb::Vec2 p) const override {
        if (mode == Mode::Absent || !bounds().contains(p)) return std::nullopt;
        if (mode == Mode::Empty) return wb::TooltipSpot{"", bounds()};
        if (leftHalf().contains(p)) return wb::TooltipSpot{"left", leftHalf()};
        return wb::TooltipSpot{"right", rightHalf()};
    }
};

// A 400 x 300 window with a 200 x 30 SpotWidget at (20, 20), inside an `outer` Canvas.
struct SpotFixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& outer;
    SpotWidget& spot;
    SpotFixture()
        : win(ctx.createWindow({.size = {400, 300}})),
          outer(win.root().add<wb::Canvas>()),
          spot(place(outer.add<SpotWidget>(), 20, 20, 220, 50)) {
        ctx.update(0);
    }
    void moveTo(wb::Vec2 p) { ptr(ctx, win, PointerAction::Move, p); }
};

}  // namespace

TEST_CASE("tooltipAt answers per position and the tooltip opens below the spot") {
    SpotFixture f;
    static_assert(std::is_same_v<decltype(std::declval<const wb::Widget&>().tooltipAt(wb::Vec2{})),
                                 std::optional<wb::TooltipSpot>>);
    CHECK_FALSE(wb::Widget{}.tooltipAt({0, 0}).has_value());
    f.moveTo(f.spot.leftHalf().center());
    f.ctx.update(wb::Window::kTooltipDelay - 0.01);
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0.02);
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    CHECK(t->label() == "left");
    CHECK(t->anchor() == &f.spot);
    CHECK(t->bounds().y == doctest::Approx(bottom(f.spot.leftHalf()) + 4));
    CHECK(t->bounds().center().x == doctest::Approx(f.spot.leftHalf().center().x));
}

TEST_CASE("moving to another spot hides the tooltip and restarts the delay") {
    SpotFixture f;
    f.moveTo(f.spot.leftHalf().center());
    f.ctx.update(wb::Window::kTooltipDelay);
    REQUIRE(shown(f.win));
    f.moveTo(f.spot.rightHalf().center());
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0.3);
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0.3);
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    CHECK(t->label() == "right");
    CHECK(t->bounds().center().x == doctest::Approx(f.spot.rightHalf().center().x));
}

TEST_CASE("the same spot keeps the tooltip while the pointer moves inside it") {
    SpotFixture f;
    const wb::Vec2 c = f.spot.leftHalf().center();
    f.moveTo(c);
    f.ctx.update(0.3);
    f.moveTo(c + wb::Vec2{10, 2});  // pending: the delay is not restarted
    f.ctx.update(0.21);
    REQUIRE(shown(f.win));
    const wb::Rect before = shown(f.win)->bounds();
    f.moveTo(c + wb::Vec2{-15, -3});  // shown: it stays where it is
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "left");
    f.ctx.update(0);
    CHECK(shown(f.win)->bounds() == before);
    // A key-down hides it; moving inside the same spot does not bring it back.
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::A, true});
    f.ctx.update(0);
    CHECK_FALSE(shown(f.win));
    f.moveTo(c + wb::Vec2{5, 0});
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("an empty answer stops the walk and an absent one falls back to tooltip()") {
    SpotFixture f;
    f.outer.setTooltip("parent");
    SUBCASE("empty") {
        f.spot.mode = SpotWidget::Mode::Empty;
        f.moveTo(f.spot.leftHalf().center());
        f.ctx.update(1);
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("absent") {
        f.spot.mode = SpotWidget::Mode::Absent;
        f.moveTo(f.spot.leftHalf().center());
        f.ctx.update(wb::Window::kTooltipDelay);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "parent");
        CHECK(shown(f.win)->anchor() == &f.spot);
        CHECK(shown(f.win)->bounds().center().x == doctest::Approx(f.spot.bounds().center().x));
    }
}

TEST_CASE("an ancestor's tooltipAt answers for a hovered child") {
    SpotFixture f;
    auto& child = place(f.spot.add<wb::Button>("c"), 0, 0, 50, 30);
    f.ctx.update(0);
    REQUIRE(child.tooltip().empty());
    REQUIRE(f.spot.leftHalf().contains(child.bounds().center()));
    f.moveTo(child.bounds().center());
    REQUIRE((child.state() & wb::WidgetState::Hovered) != 0);
    f.ctx.update(wb::Window::kTooltipDelay);
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    CHECK(t->label() == "left");
    CHECK(t->anchor() == &child);
    CHECK(t->bounds().y == doctest::Approx(bottom(f.spot.leftHalf()) + 4));
    CHECK(t->bounds().center().x == doctest::Approx(f.spot.leftHalf().center().x));
}

namespace {

// Removes itself from tooltipAt when `removeOnAsk` is set (breaking the documented contract),
// answering a spot or nothing.
struct RemovingSpot : wb::Canvas {
    bool removeOnAsk = false;
    bool answer = true;
    mutable int asked = 0;
    RemovingSpot() { setHitTestVisible(true); }
    std::optional<wb::TooltipSpot> tooltipAt(wb::Vec2) const override {
        ++asked;
        if (removeOnAsk) const_cast<RemovingSpot*>(this)->remove();
        if (!answer) return std::nullopt;
        return wb::TooltipSpot{"spot", bounds()};
    }
};

}  // namespace

TEST_CASE("a tooltipAt that removes its widget on the hover refresh path is safe") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& outer = win.root().add<wb::Canvas>();
    outer.setTooltip("outer");
    auto& w = place(outer.add<RemovingSpot>(), 20, 20, 220, 50);
    w.setVisible(false);
    bool answer = true;
    SUBCASE("answering a spot") { answer = true; }
    SUBCASE("answering nothing") { answer = false; }
    w.answer = answer;
    w.removeOnAsk = true;
    int destroyed = 0;
    w.destroyed.connect([&] { ++destroyed; });
    ctx.update(0);
    ptr(ctx, win, PointerAction::Move, {100, 35});  // rests over the hidden widget
    REQUIRE(destroyed == 0);
    // Shown under the resting pointer: the hover refresh after layout asks it.
    w.setVisible(true);
    ctx.update(0);
    CHECK(destroyed == 1);
    ctx.update(1);
    CHECK_FALSE(shown(win));
    outer.setTooltip("changed");  // walks the tooltip source, which must not be the dead widget
    ctx.update(1);
}

TEST_CASE("a tooltipAt that removes its widget on the Move path is safe") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& outer = win.root().add<wb::Canvas>();
    outer.setTooltip("outer");
    auto& w = place(outer.add<RemovingSpot>(), 20, 20, 220, 50);
    bool answer = true;
    SUBCASE("answering a spot") { answer = true; }
    SUBCASE("answering nothing") { answer = false; }
    w.answer = answer;
    int destroyed = 0;
    w.destroyed.connect([&] { ++destroyed; });
    ctx.update(0);
    ptr(ctx, win, PointerAction::Move, {100, 35});
    REQUIRE(w.asked > 0);
    w.removeOnAsk = true;
    ptr(ctx, win, PointerAction::Move, {110, 35});  // the same hovered widget: asked again
    CHECK(destroyed == 1);
    ctx.update(1);
    CHECK_FALSE(shown(win));
    outer.setTooltip("changed");
    ctx.update(1);
}
