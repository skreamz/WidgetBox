#include <doctest/doctest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/rich_text.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/toolbar.hpp"
#include "widgetbox/widgets.hpp"

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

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
    REQUIRE(f.a.state().has(wb::WidgetState::Hovered));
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
    CHECK(f.under.state().has(wb::WidgetState::Hovered));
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

TEST_CASE("clearing the hovered widget's tooltip text hides its tooltip, changing it updates it") {
    Fixture f;
    SUBCASE("shown, cleared") {
        f.showA();
        f.a.setTooltip("");
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("shown, changed: rebuilt in place") {
        f.showA();
        wb::Popup* t = shown(f.win);
        f.a.setTooltip("Save as");
        REQUIRE(shown(f.win) == t);
        CHECK(t->label() == "Save as");
    }
    SUBCASE("pending, changed: shows the new text when the delay ends") {
        f.hoverA();
        f.ctx.update(0.3);
        f.a.setTooltip("Save as");
        CHECK_FALSE(shown(f.win));
        f.ctx.update(0.25);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "Save as");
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

TEST_CASE("a tooltipAt tooltip is asked again after the strings change") {
    // Answers with the library's own text for Cut.
    struct Translated : wb::Canvas {
        Translated() { setHitTestVisible(true); }
        std::optional<wb::TooltipSpot> tooltipAt(wb::Vec2) const override {
            return wb::TooltipSpot{context()->strings().get(wb::StringId::EditCut), bounds()};
        }
    };
    SpotFixture f;
    auto& w = place(f.outer.add<Translated>(), 20, 100, 220, 130);
    f.ctx.update(0);
    const wb::Vec2 c = w.bounds().center();
    wb::Strings french;
    REQUIRE_FALSE(french.set(wb::StringId::EditCut, "Couper"));
    f.moveTo(c);
    SUBCASE("shown") {
        f.ctx.update(wb::Window::kTooltipDelay);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "Cut");
    }
    SUBCASE("waiting") { f.ctx.update(0.3); }
    f.ctx.setStrings(french);
    f.ctx.update(0);
    CHECK_FALSE(shown(f.win));
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));  // the old text does not come up
    f.moveTo(c + wb::Vec2{1, 0});
    f.ctx.update(wb::Window::kTooltipDelay);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Couper");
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
    REQUIRE(child.state().has(wb::WidgetState::Hovered));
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

// Rich and widget tooltips, and the public showTooltip and hideTooltip.

namespace {

// The tooltip's visible children (a rich tooltip's Label, a content widget).
std::vector<wb::Widget*> visibleChildren(wb::Popup& t) {
    std::vector<wb::Widget*> out;
    for (auto& c : t.children())
        if (c->visible()) out.push_back(c.get());
    return out;
}

// The shown tooltip's rich Label, or null.
wb::Label* richLabel(wb::Window& w) {
    wb::Popup* t = shown(w);
    if (!t) return nullptr;
    for (wb::Widget* c : visibleChildren(*t))
        if (auto* l = dynamic_cast<wb::Label*>(c); l && l->tag() == "tooltip-text") return l;
    return nullptr;
}

// A factory that counts its calls and the widgets it made that were destroyed.
struct Factory {
    int made = 0;
    int gone = 0;
    wb::Widget* last = nullptr;
    std::function<std::unique_ptr<wb::Widget>()> fn() {
        return [this] {
            ++made;
            auto l = std::make_unique<wb::Label>("content " + std::to_string(made));
            l->destroyed.connect([this] { ++gone; });
            last = l.get();
            return std::unique_ptr<wb::Widget>(std::move(l));
        };
    }
};

}  // namespace

TEST_CASE("a rich tooltip shows its spans in a Label") {
    Fixture f;
    const wb::RichText rich = wb::RichText::parse("[b]Bold[/b] and [color=#f00]red[/color]");
    CHECK(&f.a.setTooltip(rich) == &f.a);
    REQUIRE(f.a.richTooltip());
    CHECK(*f.a.richTooltip() == rich);
    CHECK(f.a.tooltip() == "Bold and red");  // the plain text: the accessible description
    f.showA();
    wb::Popup* t = shown(f.win);
    wb::Label* l = richLabel(f.win);
    REQUIRE(l);
    REQUIRE(l->richText());
    CHECK(*l->richText() == rich);
    CHECK(visibleChildren(*t).size() == 1);
    CHECK(t->label() == "Bold and red");
    CHECK(l->accessibilityHidden());  // the tooltip node is named; its Label is not read twice
    CHECK(l->style().fontSize == 12);  // Label.tooltip-text: the tooltip's text size
    CHECK(l->style().foreground == t->style().foreground);
    CHECK_FALSE(t->hitTestVisible());
    // Placed as a plain tooltip: centred below the widget.
    CHECK(t->bounds().center().x == doctest::Approx(f.a.bounds().center().x));
    CHECK(t->bounds().y == doctest::Approx(bottom(f.a.bounds()) + 4));
    CHECK(l->bounds().h > 0);
    CHECK(t->bounds().contains(l->bounds().center()));
    // Setting a plain text replaces the rich one, and the other way round: the shown tooltip is
    // rebuilt in place.
    f.a.setTooltip("plain");
    REQUIRE(shown(f.win) == t);
    CHECK(t->label() == "plain");
    CHECK_FALSE(f.a.richTooltip());
    CHECK(f.a.tooltip() == "plain");
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.showA();
    CHECK(shown(f.win)->label() == "plain");
    CHECK(visibleChildren(*shown(f.win)).empty());
    f.a.setTooltip(rich);
    CHECK(f.a.richTooltip());
    // The same rich text again is a no-op; an empty one clears the tooltip.
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.showA();
    f.a.setTooltip(rich);
    CHECK(shown(f.win));
    f.a.setTooltip(wb::RichText{});
    CHECK_FALSE(shown(f.win));
    CHECK_FALSE(f.a.richTooltip());
    CHECK(f.a.tooltip().empty());
}

TEST_CASE("a long rich tooltip wraps at 320") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {600, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& a = place(canvas.add<wb::Button>("A"), 20, 20, 70, 50);
    std::string markup;
    for (int i = 0; i < 40; ++i) markup += "[b]word[/b] ";
    a.setTooltip(wb::RichText::parse(markup));
    ctx.update(0);
    ptr(ctx, win, PointerAction::Move, a.bounds().center());
    ctx.update(0.5);
    wb::Popup* t = shown(win);
    REQUIRE(t);
    CHECK(t->bounds().w <= 320 + 16 + 0.01f);
    CHECK(t->bounds().h > 12 * 1.2f * 2);  // more than one line
    REQUIRE(richLabel(win));
    CHECK(richLabel(win)->bounds().w <= 320 + 0.01f);
}

TEST_CASE("a content tooltip is built on each open and destroyed after it hides") {
    Fixture f;
    Factory fac;
    CHECK(&f.a.setTooltipContent(fac.fn()) == &f.a);
    CHECK(f.a.hasTooltipContent());
    f.hoverA();
    f.ctx.update(0.3);
    CHECK(fac.made == 0);  // not while pending
    f.ctx.update(0.21);
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    CHECK(fac.made == 1);
    REQUIRE(fac.last);
    CHECK(fac.last->parent() == t);
    CHECK(visibleChildren(*t) == std::vector<wb::Widget*>{fac.last});
    CHECK(t->bounds().contains(fac.last->bounds().center()));
    CHECK(t->bounds().w <= 320 + 16 + 0.01f);
    f.ctx.update(2);  // resting longer builds nothing more
    CHECK(fac.made == 1);
    // The tooltip and its content take no input: a click on them reaches what is below.
    const wb::Vec2 onContent = fac.last->bounds().center();
    REQUIRE(f.under.bounds().contains(onContent));
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, onContent});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, onContent});
    f.ctx.update(0);
    CHECK(f.underClicks == 1);
    CHECK_FALSE(shown(f.win));  // the press hid it
    f.ctx.update(0);
    CHECK(fac.gone == 1);
    CHECK(visibleChildren(*t).empty());
    // Every open builds a new one.
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.showA();
    CHECK(fac.made == 2);
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0);
    CHECK(fac.gone == 2);
    // An empty function clears it: the plain text shows again.
    f.a.setTooltipContent({});
    CHECK_FALSE(f.a.hasTooltipContent());
    f.showA();
    CHECK(shown(f.win)->label() == "Save");
    CHECK(fac.made == 2);
}

TEST_CASE("a content factory that returns null or throws shows nothing") {
    Fixture f;
    int calls = 0;
    SUBCASE("null") {
        f.a.setTooltipContent([&]() -> std::unique_ptr<wb::Widget> {
            ++calls;
            return nullptr;
        });
        f.hoverA();
        f.ctx.update(0.6);
    }
    SUBCASE("throws") {
        f.a.setTooltipContent([&]() -> std::unique_ptr<wb::Widget> {
            ++calls;
            throw std::runtime_error("factory");
        });
        f.hoverA();
        CHECK_THROWS_AS(f.ctx.update(0.6), std::runtime_error);  // the error comes out of update
    }
    CHECK(calls == 1);
    CHECK_FALSE(shown(f.win));
    f.ctx.update(1);
    CHECK(calls == 1);
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("a content factory that removes the anchor or destroys the window is safe") {
    wb::Context ctx;
    auto& keep = ctx.createWindow({.size = {100, 100}});
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& a = win.root().add<wb::Button>("A");
    bool destroyWindow = false;
    SUBCASE("remove the anchor") {}
    SUBCASE("destroy the window") { destroyWindow = true; }
    a.setTooltipContent([&] {
        if (destroyWindow) ctx.destroyWindow(win);
        else a.remove();
        return std::make_unique<wb::Label>("x");
    });
    ctx.update(0);
    ptr(ctx, win, PointerAction::Move, a.bounds().center());
    ctx.update(0.6);
    ctx.update(1);
    if (destroyWindow) {
        CHECK(ctx.windows().size() == 1);
        CHECK(ctx.windows()[0] == &keep);
    } else {
        CHECK_FALSE(shown(win));
    }
}

TEST_CASE("tooltip precedence: a spot, then content, then rich, then plain") {
    SpotFixture f;
    Factory fac;
    // A spot wins over every kind of the widget's tooltip.
    f.spot.setTooltipContent(fac.fn());
    f.spot.setTooltip(wb::RichText::parse("[b]rich[/b]"));
    f.moveTo(f.spot.leftHalf().center());
    f.ctx.update(wb::Window::kTooltipDelay);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "left");
    CHECK(visibleChildren(*shown(f.win)).empty());
    CHECK(fac.made == 0);
    // Without a spot: the content, then the rich text, then the plain text.
    f.spot.mode = SpotWidget::Mode::Absent;
    auto again = [&] {
        f.moveTo({390, 290});
        f.moveTo(f.spot.leftHalf().center());
        f.ctx.update(wb::Window::kTooltipDelay);
        f.ctx.update(0);
        return shown(f.win);
    };
    REQUIRE(again());
    CHECK(fac.made == 1);
    CHECK(visibleChildren(*shown(f.win)) == std::vector<wb::Widget*>{fac.last});
    f.spot.setTooltipContent({});
    REQUIRE(again());
    REQUIRE(richLabel(f.win));
    CHECK(shown(f.win)->label() == "rich");
    f.spot.setTooltip("plain");
    REQUIRE(again());
    CHECK(shown(f.win)->label() == "plain");
    CHECK(visibleChildren(*shown(f.win)).empty());
    // Content and plain text coexist: the content shows, the text stays the description.
    f.spot.setTooltipContent(fac.fn());  // the shown tooltip is rebuilt with it at once
    CHECK(fac.made == 2);
    CHECK(f.spot.tooltip() == "plain");
    REQUIRE(again());
    CHECK(fac.made == 3);
    CHECK(visibleChildren(*shown(f.win)) == std::vector<wb::Widget*>{fac.last});
    // The nearest widget with any kind of tooltip wins over an ancestor's (whose change does not
    // touch the shown tooltip).
    f.outer.setTooltip("outer");
    CHECK(fac.made == 3);
    REQUIRE(again());
    CHECK(fac.made == 4);
}

TEST_CASE("showTooltip shows at once without a hover, and hideTooltip hides it") {
    Fixture f;
    f.win.showTooltip(f.a);
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    CHECK(t->label() == "Save");
    CHECK(t->anchor() == &f.a);
    f.ctx.update(0);
    CHECK(t->bounds().center().x == doctest::Approx(f.a.bounds().center().x));
    CHECK(t->bounds().y == doctest::Approx(bottom(f.a.bounds()) + 4));
    CHECK(tooltipCount(f.win) == 1);
    // It stays: time, pointer movement over widgets without a tooltip, presses, keys, scrolls.
    f.ctx.update(5);
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center() + wb::Vec2{3, 1});
    ptr(f.ctx, f.win, PointerAction::Down, f.b.bounds().center());
    ptr(f.ctx, f.win, PointerAction::Up, f.b.bounds().center());
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::A, true});
    f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{f.b.bounds().center(), {0, -1}});
    f.ctx.update(1);
    CHECK(shown(f.win) == t);
    f.win.hideTooltip();
    CHECK_FALSE(shown(f.win));
    f.win.hideTooltip();  // again: nothing to do
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    // With a given text, on a widget without a tooltip.
    f.win.showTooltip(f.b, "Custom");
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Custom");
    CHECK(shown(f.win)->anchor() == &f.b);
    // Showing another replaces it.
    f.win.showTooltip(f.a);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Save");
    CHECK(tooltipCount(f.win) == 1);
    f.win.hideTooltip();
    // An anchor without a tooltip, a hidden anchor and one in another window show nothing.
    f.win.showTooltip(f.b);
    CHECK_FALSE(shown(f.win));
    f.b.setVisible(false);
    f.win.showTooltip(f.b, "hidden");
    CHECK_FALSE(shown(f.win));
    auto& other = f.ctx.createWindow({.size = {100, 100}});
    auto& elsewhere = other.root().add<wb::Button>("x");
    elsewhere.setTooltip("x");
    f.win.showTooltip(elsewhere);
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("showTooltip shows rich and content tooltips too") {
    Fixture f;
    Factory fac;
    SUBCASE("rich") {
        f.a.setTooltip(wb::RichText::parse("[i]rich[/i]"));
        f.win.showTooltip(f.a);
        REQUIRE(richLabel(f.win));
        CHECK(shown(f.win)->label() == "rich");
    }
    SUBCASE("content") {
        f.a.setTooltipContent(fac.fn());
        f.win.showTooltip(f.a);
        REQUIRE(shown(f.win));
        CHECK(fac.made == 1);
        CHECK(fac.last->parent() == shown(f.win));
        f.win.hideTooltip();
        CHECK_FALSE(shown(f.win));
        f.ctx.update(0);
        CHECK(fac.gone == 1);
    }
    SUBCASE("a given text wins over the anchor's own") {
        f.a.setTooltipContent(fac.fn());
        f.win.showTooltip(f.a, "text");
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "text");
        CHECK(fac.made == 0);
        CHECK(visibleChildren(*shown(f.win)).empty());
    }
}

TEST_CASE("a hover onto another tooltip replaces a programmatic one after the delay") {
    Fixture f;
    f.win.showTooltip(f.b, "Custom");
    f.hoverA();
    f.ctx.update(0.3);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Custom");
    f.ctx.update(0.21);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Save");
    CHECK(shown(f.win)->anchor() == &f.a);
    // Now it is a hover tooltip: leaving hides it.
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    CHECK_FALSE(shown(f.win));
    // A programmatic show replaces a hover one and cancels a pending one.
    f.showA();
    f.win.showTooltip(f.b, "Custom");
    CHECK(shown(f.win)->label() == "Custom");
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.hoverA();
    f.ctx.update(0.2);
    f.win.showTooltip(f.b, "Again");
    f.ctx.update(1);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Again");
    // hideTooltip also cancels a pending hover tooltip.
    f.win.hideTooltip();
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.hoverA();
    f.win.hideTooltip();
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("changing the anchor's tooltip rebuilds a programmatic tooltip that shows it, clearing hides it") {
    Fixture f;
    f.win.showTooltip(f.a);
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    SUBCASE("plain") {
        f.a.setTooltip("other");
        REQUIRE(shown(f.win) == t);
        CHECK(t->label() == "other");
    }
    SUBCASE("rich") {
        f.a.setTooltip(wb::RichText::parse("[b]x[/b]"));
        REQUIRE(shown(f.win) == t);
        CHECK(richLabel(f.win) != nullptr);
        CHECK(t->label() == "x");
    }
    SUBCASE("content") {
        f.a.setTooltipContent([] { return std::make_unique<wb::Label>("made"); });
        REQUIRE(shown(f.win) == t);
        CHECK(visibleChildren(*t).size() == 1);
    }
    SUBCASE("cleared") {
        f.a.setTooltip("");
        CHECK_FALSE(shown(f.win));
    }
    // Still programmatic: hideTooltip hides it, a pointer move leaves it.
    if (shown(f.win)) {
        ptr(f.ctx, f.win, PointerAction::Move, {390, 290});
        f.ctx.update(1);
        CHECK(shown(f.win) == t);
        f.win.hideTooltip();
        CHECK_FALSE(shown(f.win));
    }
}

TEST_CASE("a programmatic tooltip with its own text survives the anchor's tooltip changing") {
    Fixture f;
    f.win.showTooltip(f.a, "given");
    f.a.setTooltip("other");
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "given");
}

TEST_CASE("a programmatic tooltip hides when its anchor is destroyed, hidden or moved away") {
    enum class Away { Removed, RemovedFromTimer, AncestorRemoved, Hidden, AncestorHidden, Moved, AncestorMoved };
    for (const bool withContent : {false, true}) {
        for (const Away away : {Away::Removed, Away::RemovedFromTimer, Away::AncestorRemoved, Away::Hidden,
                                Away::AncestorHidden, Away::Moved, Away::AncestorMoved}) {
            CAPTURE(withContent);
            CAPTURE(static_cast<int>(away));
            Fixture f;
            Factory fac;
            auto& panel = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
            auto& anchor = panel.add<wb::Button>("anchor");
            anchor.setTooltip("anchored");
            if (withContent) anchor.setTooltipContent(fac.fn());
            f.ctx.update(0);
            auto& other = f.ctx.createWindow({.size = {200, 200}});
            f.win.showTooltip(anchor);
            REQUIRE(shown(f.win));
            switch (away) {
            case Away::Removed: anchor.remove(); break;
            case Away::RemovedFromTimer:
                f.ctx.addTimer(0, [&] { anchor.remove(); });
                f.ctx.update(0);
                break;
            case Away::AncestorRemoved: panel.remove(); break;
            case Away::Hidden: anchor.setVisible(false); break;
            case Away::AncestorHidden: panel.setVisible(false); break;
            case Away::Moved: CHECK(anchor.moveTo(other.root())); break;
            case Away::AncestorMoved: CHECK(panel.moveTo(other.root())); break;
            }
            CHECK_FALSE(shown(f.win));
            f.ctx.update(1);
            CHECK_FALSE(shown(f.win));
            CHECK_FALSE(shown(other));
            CHECK(fac.made == (withContent ? 1 : 0));
            CHECK(fac.gone == fac.made);
            f.ctx.paintWindow(f.win);
            f.ctx.paintWindow(other);
            f.win.hideTooltip();  // nothing left to hide
            // A later hover tooltip still works.
            f.showA();
            CHECK(shown(f.win)->label() == "Save");
            CHECK(shown(f.win)->anchor() == &f.a);
        }
    }
}

TEST_CASE("destroying the window or the Context with a programmatic tooltip is safe") {
    auto ctx = std::make_unique<wb::Context>();
    auto& win = ctx->createWindow({.size = {400, 300}});
    auto& a = win.root().add<wb::Button>("A");
    a.setTooltipContent([] { return std::make_unique<wb::Label>("x"); });
    ctx->update(0);
    win.showTooltip(a);
    REQUIRE(shown(win));
    SUBCASE("the window") {
        auto& keep = ctx->createWindow({.size = {100, 100}});
        ctx->destroyWindow(win);
        ctx->update(1);
        CHECK(ctx->windows().size() == 1);
        CHECK(ctx->windows()[0] == &keep);
    }
    SUBCASE("the Context") { ctx.reset(); }
}

TEST_CASE("touch never shows a hover tooltip of any kind, and leaves a programmatic one") {
    Fixture f;
    Factory fac;
    SUBCASE("rich") { f.a.setTooltip(wb::RichText::parse("[b]x[/b]")); }
    SUBCASE("content") { f.a.setTooltipContent(fac.fn()); }
    ptr(f.ctx, f.win, PointerAction::Down, f.a.bounds().center(), PointerType::Touch, 1);
    REQUIRE(f.a.state().has(wb::WidgetState::Hovered));
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    ptr(f.ctx, f.win, PointerAction::Up, f.a.bounds().center(), PointerType::Touch, 1);
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    CHECK(fac.made == 0);
    // The app may still show one on a touch-only device.
    f.win.showTooltip(f.a);
    REQUIRE(shown(f.win));
    ptr(f.ctx, f.win, PointerAction::Down, f.b.bounds().center(), PointerType::Touch, 2);
    ptr(f.ctx, f.win, PointerAction::Up, f.b.bounds().center(), PointerType::Touch, 2);
    f.ctx.update(1);
    CHECK(shown(f.win));
}

TEST_CASE("setTooltip(RichText) and setTooltipContent keep chains working") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& col = win.root().add<wb::Column>();
    const wb::RichText r = wb::RichText::parse("x");
    wb::Button& b = col.add<wb::Button>("b").setTooltip(r).setTooltip("t").setTooltip(r);
    CHECK(b.richTooltip());
    static_assert(std::is_same_v<decltype(col.add<wb::Button>("b").setTooltip(r)), wb::Button&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Label>("l").setTooltip(r)), wb::Label&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Checkbox>("c").setTooltip(r)), wb::Checkbox&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Switch>("s").setTooltip(r)), wb::Switch&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Slider>().setTooltip(r)), wb::Slider&>);
    static_assert(std::is_same_v<decltype(col.add<wb::TextField>().setTooltip(r)), wb::TextField&>);
    static_assert(std::is_same_v<decltype(col.add<wb::ScrollArea>().setTooltip(r)), wb::ScrollArea&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Panel>().setTooltip(r)), wb::Panel&>);
    // The markup string still picks the plain overload.
    static_assert(std::is_same_v<decltype(col.add<wb::Button>("b").setTooltip("t")), wb::Button&>);
    wb::Widget& asWidget = b;
    CHECK(&asWidget.setTooltip(r) == &asWidget);
    CHECK(&b.setTooltipContent({}) == &b);
}

TEST_CASE("rich and content tooltips describe themselves to screen readers") {
    Fixture f;
    f.a.setTooltip(wb::RichText::parse("[b]Bold[/b] text"));
    wb::AccessInfo widgetInfo;
    f.a.describeAccessibilityInto(widgetInfo);
    CHECK(widgetInfo.description == "Bold text");
    f.showA();
    wb::AccessInfo info;
    shown(f.win)->describeAccessibilityInto(info);
    CHECK(info.role == wb::AccessRole::Tooltip);
    CHECK(info.name == "Bold text");
    REQUIRE(richLabel(f.win));
    CHECK(richLabel(f.win)->accessibilityHidden());
    // A content tooltip keeps its widget's own subtree, named by the widget's text when it has one.
    Factory fac;
    f.a.setTooltip("Totals");
    f.a.setTooltipContent(fac.fn());
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.showA();
    REQUIRE(fac.last);
    CHECK(shown(f.win)->label() == "Totals");
    CHECK_FALSE(fac.last->accessibilityHidden());
    CHECK(fac.last->parent() == shown(f.win));
}

TEST_CASE("a modal hides a programmatic tooltip whose anchor is outside it, and refuses new ones") {
    Fixture f;
    auto& card = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
    auto& inside = card.add<wb::Button>("inside");
    inside.setTooltip("in the modal");
    f.ctx.update(0);
    SUBCASE("the tooltip first, then the modal") {
        f.win.showTooltip(f.a);
        REQUIRE(shown(f.win));
        f.win.pushModal(card);
        CHECK_FALSE(shown(f.win));
        f.ctx.update(1);
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("the modal first, then showTooltip") {
        f.win.pushModal(card);
        f.win.showTooltip(f.a);
        CHECK_FALSE(shown(f.win));
        f.win.showTooltip(f.a, "text");
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("an anchor inside the modal keeps its tooltip") {
        f.win.showTooltip(inside);
        REQUIRE(shown(f.win));
        f.win.pushModal(card);
        CHECK(shown(f.win));
        f.win.hideTooltip();
        f.win.showTooltip(inside, "again");
        CHECK(shown(f.win));
    }
    // Once the modal is gone, an outside anchor works again.
    f.win.popModal(card);
    f.win.showTooltip(f.a);
    CHECK(shown(f.win));
}

TEST_CASE("disabling the anchor or an ancestor keeps a programmatic tooltip") {
    Fixture f;
    auto& panel = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
    auto& submit = panel.add<wb::Button>("Submit");
    f.ctx.update(0);
    f.win.showTooltip(submit, "Sending…");
    REQUIRE(shown(f.win));
    SUBCASE("the anchor") { submit.setEnabled(false); }
    SUBCASE("an ancestor") { panel.setEnabled(false); }
    SUBCASE("moved under a disabled parent") {
        auto& off = place(f.canvas.add<wb::Panel>(), 0, 150, 190, 280);
        off.setEnabled(false);
        f.ctx.update(0);
        CHECK(submit.moveTo(off));
    }
    f.ctx.update(1);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Sending…");
    // Showing one on a disabled anchor works too; hiding still drops it.
    f.win.hideTooltip();
    f.win.showTooltip(submit, "Disabled");
    REQUIRE(shown(f.win));
    submit.setVisible(false);
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("moving a programmatic anchor under a hidden parent in the same window hides it") {
    Fixture f;
    auto& hidden = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
    hidden.setVisible(false);
    f.win.showTooltip(f.a);
    REQUIRE(shown(f.win));
    CHECK(f.a.moveTo(hidden));
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("setTooltipContent keeps chains working") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& col = win.root().add<wb::Column>();
    auto make = [] { return std::make_unique<wb::Label>("x"); };
    wb::Button& b = col.add<wb::Button>("b").setTooltipContent(make).setTooltip("t");
    CHECK(b.hasTooltipContent());
    static_assert(std::is_same_v<decltype(col.add<wb::Button>("b").setTooltipContent(make)), wb::Button&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Label>("l").setTooltipContent(make)), wb::Label&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Switch>("s").setTooltipContent(make)), wb::Switch&>);
    static_assert(std::is_same_v<decltype(col.add<wb::TextField>().setTooltipContent(make)), wb::TextField&>);
    static_assert(std::is_same_v<decltype(col.add<wb::Panel>().setTooltipContent(make)), wb::Panel&>);
    wb::Widget& asWidget = b;
    CHECK(&asWidget.setTooltipContent({}) == &asWidget);
}

TEST_CASE("a hover content factory that cancels the hover tooltip shows nothing") {
    Fixture f;
    int made = 0;
    f.a.setTooltipContent([&] {
        ++made;
        f.win.hideTooltip();  // the pending source is gone when the factory returns
        return std::make_unique<wb::Label>("x");
    });
    f.hoverA();
    f.ctx.update(0.6);
    CHECK(made == 1);
    CHECK_FALSE(shown(f.win));
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
}

// showTooltip at a spot inside the anchor (gap 49).

TEST_CASE("showTooltip at a spot opens below or above the spot, centred on it") {
    Fixture f;
    // a's bounds are {20, 20, 100, 30}; the spot is in its own frame (window units here).
    const wb::Rect spot{40, 30, 20, 10};
    SUBCASE("below, the default") {
        f.win.showTooltip(f.a, spot);
        REQUIRE(shown(f.win));
        f.ctx.update(0);
        wb::Popup* t = shown(f.win);
        REQUIRE(t);
        CHECK(t->anchor() == &f.a);
        CHECK(t->label() == "Save");
        CHECK(t->bounds().center().x == doctest::Approx(50));
        CHECK(t->bounds().y == doctest::Approx(bottom(spot) + 4));
    }
    SUBCASE("above") {
        auto& low = place(f.canvas.add<wb::Button>("low"), 20, 200, 120, 240);
        low.setTooltip("Low");
        f.ctx.update(0);
        const wb::Rect s{60, 210, 10, 10};
        f.win.showTooltip(low, s, wb::TooltipSide::Above);
        f.ctx.update(0);
        wb::Popup* t = shown(f.win);
        REQUIRE(t);
        CHECK(t->bounds().center().x == doctest::Approx(65));
        CHECK(bottom(t->bounds()) == doctest::Approx(s.y - 4));
    }
    SUBCASE("a spot of a transformed anchor maps to the window") {
        f.a.setRenderTransform({.translate = {60, 0}});
        f.ctx.update(0);
        f.win.showTooltip(f.a, spot, wb::TooltipSide::Below);
        f.ctx.update(0);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->bounds().center().x == doctest::Approx(110));
    }
}

TEST_CASE("showTooltip at a spot flips to the other side when there is no room") {
    Fixture f;
    auto& low = place(f.canvas.add<wb::Button>("low"), 20, 270, 120, 298);
    low.setTooltip("Low");
    f.ctx.update(0);
    SUBCASE("above at the top edge shows below") {
        f.win.showTooltip(f.a, wb::Rect{30, 20, 10, 6}, wb::TooltipSide::Above);
        f.ctx.update(0);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->bounds().y == doctest::Approx(26 + 4));
    }
    SUBCASE("below at the bottom edge shows above") {
        f.win.showTooltip(low, wb::Rect{30, 280, 10, 10});
        f.ctx.update(0);
        REQUIRE(shown(f.win));
        CHECK(bottom(shown(f.win)->bounds()) == doctest::Approx(280 - 4));
    }
}

TEST_CASE("showTooltip at a spot again moves the tooltip without rebuilding it") {
    Fixture f;
    Factory fac;
    f.a.setTooltipContent(fac.fn());
    f.win.showTooltip(f.a, wb::Rect{95, 25, 10, 10});
    f.ctx.update(0);
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    REQUIRE(fac.made == 1);
    wb::Widget* content = fac.last;
    const float x0 = t->bounds().center().x;
    CHECK(x0 == doctest::Approx(100));
    // Another spot, and the other side: the same popup and content, moved.
    auto& below = place(f.canvas.add<wb::Button>("deep"), 0, 150, 400, 300);
    below.setTooltip("x");
    f.ctx.update(0);
    f.win.showTooltip(f.a, wb::Rect{110, 25, 10, 10});
    f.ctx.update(0);
    CHECK(shown(f.win) == t);
    CHECK(fac.made == 1);
    CHECK(fac.gone == 0);
    CHECK(fac.last == content);
    CHECK(t->bounds().center().x == doctest::Approx(115));
    // The side changes too (room below and above: the side asked for wins).
    f.a.layout().offsets = {20, 120, 120, 150};
    f.ctx.update(0);
    f.win.showTooltip(f.a, wb::Rect{90, 125, 10, 10}, wb::TooltipSide::Above);
    f.ctx.update(0);
    CHECK(shown(f.win) == t);
    CHECK(fac.made == 1);
    CHECK(bottom(t->bounds()) == doctest::Approx(125 - 4));
    // Showing the whole-widget form afterwards rebuilds (it is another show), as before.
    f.win.showTooltip(f.a);
    f.ctx.update(0);
    CHECK(fac.made == 2);
    CHECK(t->bounds().y == doctest::Approx(bottom(f.a.bounds()) + 4));
}

TEST_CASE("a spot tooltip keeps the programmatic rules") {
    Fixture f;
    Factory fac;
    SUBCASE("an anchor without a tooltip, or a hidden one, shows nothing") {
        f.win.showTooltip(f.b, wb::Rect{210, 25, 10, 10});
        CHECK_FALSE(shown(f.win));
        f.a.setVisible(false);
        f.win.showTooltip(f.a, wb::Rect{30, 25, 10, 10});
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("time, presses and keys leave it; hideTooltip hides it") {
        f.win.showTooltip(f.a, wb::Rect{30, 25, 10, 10});
        ptr(f.ctx, f.win, PointerAction::Down, f.b.bounds().center());
        ptr(f.ctx, f.win, PointerAction::Up, f.b.bounds().center());
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::A, true});
        f.ctx.update(5);
        CHECK(shown(f.win));
        f.win.hideTooltip();
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("a modal refuses an anchor outside its region") {
        auto& card = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
        f.ctx.update(0);
        f.win.showTooltip(f.a, wb::Rect{30, 25, 10, 10});
        REQUIRE(shown(f.win));
        f.win.pushModal(card);
        CHECK_FALSE(shown(f.win));
        f.win.showTooltip(f.a, wb::Rect{30, 25, 10, 10});
        CHECK_FALSE(shown(f.win));
        f.win.popModal(card);
    }
    SUBCASE("disabling keeps it") {
        f.win.showTooltip(f.a, wb::Rect{30, 25, 10, 10});
        f.a.setEnabled(false);
        f.ctx.update(1);
        CHECK(shown(f.win));
    }
    SUBCASE("a hover onto another tooltip replaces it after the delay") {
        f.b.setTooltip("B");
        f.win.showTooltip(f.a, wb::Rect{30, 25, 10, 10});
        ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
        f.ctx.update(0.6);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "B");
    }
    SUBCASE("a given text is replaced, not moved") {
        f.a.setTooltipContent(fac.fn());
        f.win.showTooltip(f.a, "text");
        f.win.showTooltip(f.a, wb::Rect{30, 25, 10, 10});
        REQUIRE(shown(f.win));
        CHECK(fac.made == 1);
        CHECK(fac.last->parent() == shown(f.win));
    }
}

TEST_CASE("a spot tooltip hides when its anchor is destroyed, hidden or moved away") {
    enum class Away { Removed, RemovedFromTimer, AncestorRemoved, Hidden, AncestorHidden, Moved, AncestorMoved };
    for (const bool withContent : {false, true}) {
        for (const Away away : {Away::Removed, Away::RemovedFromTimer, Away::AncestorRemoved, Away::Hidden,
                                Away::AncestorHidden, Away::Moved, Away::AncestorMoved}) {
            CAPTURE(withContent);
            CAPTURE(static_cast<int>(away));
            Fixture f;
            Factory fac;
            auto& panel = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
            auto& anchor = panel.add<wb::Button>("anchor");
            anchor.setTooltip("anchored");
            if (withContent) anchor.setTooltipContent(fac.fn());
            f.ctx.update(0);
            auto& other = f.ctx.createWindow({.size = {200, 200}});
            const wb::Rect r = anchor.bounds();
            f.win.showTooltip(anchor, wb::Rect{r.x + 4, r.y + 4, 8, 8}, wb::TooltipSide::Above);
            REQUIRE(shown(f.win));
            f.win.showTooltip(anchor, wb::Rect{r.x + 20, r.y + 4, 8, 8}, wb::TooltipSide::Above);  // a move
            switch (away) {
            case Away::Removed: anchor.remove(); break;
            case Away::RemovedFromTimer:
                f.ctx.addTimer(0, [&] { anchor.remove(); });
                f.ctx.update(0);
                break;
            case Away::AncestorRemoved: panel.remove(); break;
            case Away::Hidden: anchor.setVisible(false); break;
            case Away::AncestorHidden: panel.setVisible(false); break;
            case Away::Moved: CHECK(anchor.moveTo(other.root())); break;
            case Away::AncestorMoved: CHECK(panel.moveTo(other.root())); break;
            }
            CHECK_FALSE(shown(f.win));
            f.ctx.update(1);
            CHECK_FALSE(shown(f.win));
            CHECK_FALSE(shown(other));
            CHECK(fac.made == (withContent ? 1 : 0));
            CHECK(fac.gone == fac.made);
            f.ctx.paintWindow(f.win);
            f.ctx.paintWindow(other);
            f.win.hideTooltip();
            f.showA();
            CHECK(shown(f.win)->label() == "Save");
            CHECK(shown(f.win)->anchor() == &f.a);
            // The next hover tooltip opens below its widget, not at the old spot.
            CHECK(shown(f.win)->bounds().y == doctest::Approx(bottom(f.a.bounds()) + 4));
        }
    }
}

// Window::setTooltipOnFocus: tooltips on keyboard and gamepad focus.

namespace {

void key(wb::Context& c, wb::Window& w, wb::Key k, bool shift = false) {
    wb::KeyEvent e{k, true};
    e.mods.shift = shift;
    c.queueEvent(w.id(), e);
    wb::KeyEvent up{k, false};
    up.mods.shift = shift;
    c.queueEvent(w.id(), up);
    c.update(0);
}

}  // namespace

TEST_CASE("tooltipOnFocus is off by default: keyboard focus shows no tooltip") {
    Fixture f;
    CHECK_FALSE(f.win.tooltipOnFocus());
    key(f.ctx, f.win, wb::Key::Tab);
    REQUIRE(f.a.hasFocus());
    REQUIRE(f.win.focusVisible());
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("tooltipOnFocus shows the keyboard-focused widget's tooltip after the delay, below it") {
    Fixture f;
    CHECK(&f.win.setTooltipOnFocus(true) == &f.win);
    CHECK(f.win.tooltipOnFocus());
    key(f.ctx, f.win, wb::Key::Tab);
    REQUIRE(f.a.hasFocus());
    f.ctx.update(0.49);
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0.02);
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    CHECK(t->label() == "Save");
    CHECK(t->anchor() == &f.a);
    f.ctx.update(0);
    CHECK(t->bounds().center().x == doctest::Approx(f.a.bounds().center().x));
    CHECK(t->bounds().y == doctest::Approx(bottom(f.a.bounds()) + 4));
    // It stays: time, a key that moves no focus, a pointer move over a widget without a tooltip.
    f.ctx.update(5);
    key(f.ctx, f.win, wb::Key::A);
    ptr(f.ctx, f.win, PointerAction::Move, {390, 290});
    CHECK(shown(f.win) == t);
    CHECK(tooltipCount(f.win) == 1);
}

TEST_CASE("tooltipOnFocus: a focus change hides it and the next focus starts afresh") {
    Fixture f;
    f.win.setTooltipOnFocus(true);
    f.under.setTooltip("Under");
    key(f.ctx, f.win, wb::Key::Tab);
    f.ctx.update(0.6);
    REQUIRE(shown(f.win));
    key(f.ctx, f.win, wb::Key::Tab);  // b: no tooltip
    REQUIRE(f.b.hasFocus());
    CHECK_FALSE(shown(f.win));
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    key(f.ctx, f.win, wb::Key::Tab);  // under
    REQUIRE(f.under.hasFocus());
    f.ctx.update(0.3);
    CHECK_FALSE(shown(f.win));
    key(f.ctx, f.win, wb::Key::Tab, true);  // back to b before the delay: nothing shows
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    key(f.ctx, f.win, wb::Key::Tab, true);  // a
    REQUIRE(f.a.hasFocus());
    f.ctx.update(0.6);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Save");
}

TEST_CASE("tooltipOnFocus: gamepad navigation shows it too") {
    Fixture f;
    f.win.setTooltipOnFocus(true);
    f.under.setTooltip("Under");
    f.a.focus();  // programmatic, focus ring hidden: nothing
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::DPadDown, true});
    f.ctx.update(0);
    REQUIRE(f.under.hasFocus());
    REQUIRE(f.win.focusVisible());
    f.ctx.update(0.6);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Under");
}

TEST_CASE("tooltipOnFocus: a key that makes focus visible shows the focused widget's tooltip") {
    Fixture f;
    f.win.setTooltipOnFocus(true);
    f.a.focus();
    REQUIRE_FALSE(f.win.focusVisible());
    key(f.ctx, f.win, wb::Key::Enter);  // activates and shows the ring
    REQUIRE(f.win.focusVisible());
    f.ctx.update(0.6);
    REQUIRE(shown(f.win));
    // Activating again keeps it, and does not restart it.
    key(f.ctx, f.win, wb::Key::Enter);
    CHECK(shown(f.win));
}

TEST_CASE("tooltipOnFocus never shows for pointer focus") {
    Fixture f;
    f.win.setTooltipOnFocus(true);
    ptr(f.ctx, f.win, PointerAction::Down, f.a.bounds().center());
    ptr(f.ctx, f.win, PointerAction::Up, f.a.bounds().center());
    REQUIRE(f.a.hasFocus());
    ptr(f.ctx, f.win, PointerAction::Move, {390, 290});
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    // A touch tap neither.
    ptr(f.ctx, f.win, PointerAction::Down, f.b.bounds().center(), PointerType::Touch, 1);
    ptr(f.ctx, f.win, PointerAction::Up, f.b.bounds().center(), PointerType::Touch, 1);
    ptr(f.ctx, f.win, PointerAction::Down, f.a.bounds().center(), PointerType::Touch, 1);
    ptr(f.ctx, f.win, PointerAction::Up, f.a.bounds().center(), PointerType::Touch, 1);
    REQUIRE(f.a.hasFocus());
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("tooltipOnFocus: a pointer press hides it, pending or shown") {
    Fixture f;
    f.win.setTooltipOnFocus(true);
    SUBCASE("shown") {
        key(f.ctx, f.win, wb::Key::Tab);
        f.ctx.update(0.6);
        REQUIRE(shown(f.win));
        ptr(f.ctx, f.win, PointerAction::Down, {390, 290});
        CHECK_FALSE(shown(f.win));
        CHECK_FALSE(f.win.focusVisible());
    }
    SUBCASE("pending") {
        key(f.ctx, f.win, wb::Key::Tab);
        f.ctx.update(0.3);
        ptr(f.ctx, f.win, PointerAction::Down, {390, 290});
    }
    ptr(f.ctx, f.win, PointerAction::Up, {390, 290});
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("tooltipOnFocus: a pointer move that starts a hover tooltip hides it, the latest cause wins") {
    Fixture f;
    f.win.setTooltipOnFocus(true);
    f.b.setTooltip("B");
    SUBCASE("the hover after the focus tooltip") {
        key(f.ctx, f.win, wb::Key::Tab);
        f.ctx.update(0.6);
        REQUIRE(shown(f.win));
        ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
        CHECK_FALSE(shown(f.win));
        f.ctx.update(0.6);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "B");
    }
    SUBCASE("the hover while the focus tooltip is pending") {
        key(f.ctx, f.win, wb::Key::Tab);
        f.ctx.update(0.3);
        ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
        f.ctx.update(0.3);  // the focus timer would have fired here
        CHECK_FALSE(shown(f.win));
        f.ctx.update(0.3);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "B");
    }
    SUBCASE("the focus after a hover tooltip") {
        ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
        f.ctx.update(0.6);
        REQUIRE(shown(f.win)->label() == "B");
        key(f.ctx, f.win, wb::Key::Tab);  // the key-down hides the hover tooltip
        REQUIRE(f.a.hasFocus());
        CHECK_FALSE(shown(f.win));
        f.ctx.update(0.6);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "Save");
        f.ctx.update(2);  // the resting pointer starts nothing new
        CHECK(shown(f.win)->label() == "Save");
    }
    SUBCASE("a hover pending when the focus moves is cancelled") {
        ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
        f.ctx.update(0.2);
        key(f.ctx, f.win, wb::Key::Tab);
        f.ctx.update(0.35);  // the hover timer would have fired here
        CHECK_FALSE(shown(f.win));
        f.ctx.update(0.2);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "Save");
    }
    CHECK(tooltipCount(f.win) == 1);
}

TEST_CASE("tooltipOnFocus: content, an ancestor's tooltip, and the programmatic calls") {
    Fixture f;
    Factory fac;
    f.win.setTooltipOnFocus(true);
    SUBCASE("a content tooltip is built when it shows") {
        f.a.setTooltipContent(fac.fn());
        key(f.ctx, f.win, wb::Key::Tab);
        f.ctx.update(0.3);
        CHECK(fac.made == 0);
        f.ctx.update(0.3);
        REQUIRE(shown(f.win));
        CHECK(fac.made == 1);
        CHECK(fac.last->parent() == shown(f.win));
        key(f.ctx, f.win, wb::Key::Tab);
        CHECK_FALSE(shown(f.win));
        f.ctx.update(0);
        CHECK(fac.gone == 1);
    }
    SUBCASE("the nearest ancestor's tooltip") {
        auto& panel = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
        panel.setTooltip("Panel");
        auto& inner = panel.add<wb::Button>("inner");
        f.ctx.update(0);
        inner.focus();
        key(f.ctx, f.win, wb::Key::Space);  // shows the ring on the focused widget
        f.ctx.update(0.6);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "Panel");
        CHECK(shown(f.win)->anchor() == &inner);
    }
    SUBCASE("showTooltip replaces it, hideTooltip hides it and cancels a pending one") {
        key(f.ctx, f.win, wb::Key::Tab);
        f.ctx.update(0.6);
        f.win.showTooltip(f.b, "Given");
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "Given");
        f.win.hideTooltip();
        CHECK_FALSE(shown(f.win));
        key(f.ctx, f.win, wb::Key::Tab);
        key(f.ctx, f.win, wb::Key::Tab, true);
        f.ctx.update(0.3);
        f.win.hideTooltip();
        f.ctx.update(1);
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("turning it off hides it") {
        key(f.ctx, f.win, wb::Key::Tab);
        f.ctx.update(0.6);
        REQUIRE(shown(f.win));
        f.win.setTooltipOnFocus(false);
        CHECK_FALSE(shown(f.win));
        key(f.ctx, f.win, wb::Key::Tab);
        key(f.ctx, f.win, wb::Key::Tab, true);
        f.ctx.update(1);
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("changing the focused widget's tooltip rebuilds it, clearing it hides it") {
        key(f.ctx, f.win, wb::Key::Tab);
        f.ctx.update(0.6);
        REQUIRE(shown(f.win));
        f.a.setTooltip("Changed");
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "Changed");
        key(f.ctx, f.win, wb::Key::A);  // still a focus tooltip: other keys leave it
        CHECK(shown(f.win));
        f.a.setTooltip("");
        CHECK_FALSE(shown(f.win));
    }
}

TEST_CASE("tooltipOnFocus: the focused widget going away, pending or shown, is safe") {
    enum class Away { Removed, Hidden, Disabled, Moved, ModalElsewhere };
    for (const bool pending : {true, false}) {
        for (const Away away : {Away::Removed, Away::Hidden, Away::Disabled, Away::Moved, Away::ModalElsewhere}) {
            CAPTURE(pending);
            CAPTURE(static_cast<int>(away));
            Fixture f;
            Factory fac;
            f.win.setTooltipOnFocus(true);
            f.a.setTooltipContent(fac.fn());
            auto& card = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
            card.add<wb::Button>("in");
            f.ctx.update(0);
            auto& other = f.ctx.createWindow({.size = {200, 200}});
            key(f.ctx, f.win, wb::Key::Tab);
            REQUIRE(f.a.hasFocus());
            f.ctx.update(pending ? 0.3 : 0.6);
            REQUIRE(static_cast<bool>(shown(f.win)) == !pending);
            switch (away) {
            case Away::Removed: f.a.remove(); break;
            case Away::Hidden: f.a.setVisible(false); break;
            case Away::Disabled: f.a.setEnabled(false); break;
            case Away::Moved: CHECK(f.a.moveTo(other.root())); break;
            case Away::ModalElsewhere: f.win.pushModal(card); break;
            }
            CHECK_FALSE(shown(f.win));
            f.ctx.update(1);
            CHECK_FALSE(shown(f.win));
            CHECK_FALSE(shown(other));
            CHECK(fac.gone == fac.made);
            f.ctx.paintWindow(f.win);
            f.win.hideTooltip();
        }
    }
}

TEST_CASE("tooltipOnFocus: destroying the window or the Context with a pending focus tooltip is safe") {
    auto ctx = std::make_unique<wb::Context>();
    auto& win = ctx->createWindow({.size = {400, 300}});
    auto& a = win.root().add<wb::Button>("A");
    a.setTooltip("A");
    win.setTooltipOnFocus(true);
    ctx->update(0);
    key(*ctx, win, wb::Key::Tab);
    REQUIRE(a.hasFocus());
    SUBCASE("the window") {
        ctx->destroyWindow(win);
        ctx->update(1);
    }
    SUBCASE("the Context") { ctx.reset(); }
}

TEST_CASE("showTooltip at the same spot and side again changes nothing") {
    Fixture f;
    Factory fac;
    f.a.setTooltipContent(fac.fn());
    f.win.showTooltip(f.a, wb::Rect{95, 25, 10, 10});
    f.ctx.update(0);
    REQUIRE(shown(f.win));
    wb::test::clearRedraw(f.ctx);
    f.win.showTooltip(f.a, wb::Rect{95, 25, 10, 10});
    CHECK_FALSE(f.ctx.needsRedraw());  // no relayout, no repaint: a per-frame call stays idle
    f.ctx.update(0);
    CHECK(fac.made == 1);
    CHECK(shown(f.win));
}

// Window::tooltipAnchor and Window::refreshTooltip.

TEST_CASE("tooltipAnchor is the shown tooltip's anchor, else null") {
    Fixture f;
    CHECK(f.win.tooltipAnchor() == nullptr);
    f.hoverA();
    CHECK(f.win.tooltipAnchor() == nullptr);  // pending is not shown
    f.ctx.update(0.6);
    CHECK(f.win.tooltipAnchor() == &f.a);
    f.win.hideTooltip();
    CHECK(f.win.tooltipAnchor() == nullptr);
    f.win.showTooltip(f.b, "Given");
    CHECK(f.win.tooltipAnchor() == &f.b);
    f.win.showTooltip(f.a, wb::Rect{95, 25, 10, 10}, wb::TooltipSide::Above);
    CHECK(f.win.tooltipAnchor() == &f.a);
    f.a.remove();
    CHECK(f.win.tooltipAnchor() == nullptr);
}

TEST_CASE("refreshTooltip with nothing shown does nothing") {
    Factory fac;
    Fixture f;
    f.a.setTooltipContent(fac.fn());
    f.win.refreshTooltip();
    CHECK_FALSE(shown(f.win));
    f.hoverA();
    f.win.refreshTooltip();  // pending: still nothing, and the timer still runs
    CHECK_FALSE(shown(f.win));
    CHECK(fac.made == 0);
    f.ctx.update(0.6);
    REQUIRE(shown(f.win));
    CHECK(fac.made == 1);
}

TEST_CASE("refreshTooltip rebuilds a spot tooltip in place, keeping its spot, side and rules") {
    Factory fac;
    Fixture f;
    f.a.setTooltipContent(fac.fn());
    auto& low = place(f.canvas.add<wb::Button>("low"), 20, 200, 120, 240);
    low.setTooltipContent(fac.fn());
    f.ctx.update(0);
    f.win.showTooltip(low, wb::Rect{60, 210, 10, 10}, wb::TooltipSide::Above);
    f.ctx.update(0);
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    const wb::Rect before = t->bounds();
    wb::Widget* first = fac.last;
    f.win.refreshTooltip();
    f.ctx.update(0);
    CHECK(shown(f.win) == t);
    CHECK(fac.made == 2);
    CHECK(fac.gone == 1);
    CHECK(fac.last != first);
    CHECK(fac.last->parent() == t);
    CHECK(t->bounds().center().x == doctest::Approx(before.center().x));
    CHECK(bottom(t->bounds()) == doctest::Approx(210 - 4));
    // Still programmatic: pointer moves, presses and keys leave it; a repeat call moves it.
    ptr(f.ctx, f.win, PointerAction::Down, {390, 290});
    ptr(f.ctx, f.win, PointerAction::Up, {390, 290});
    f.ctx.update(1);
    CHECK(shown(f.win) == t);
    f.win.showTooltip(low, wb::Rect{80, 210, 10, 10}, wb::TooltipSide::Above);
    CHECK(fac.made == 2);
    f.win.hideTooltip();
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("refreshTooltip keeps a given text and the anchor's own text") {
    Fixture f;
    f.win.showTooltip(f.b, "Given");
    f.win.refreshTooltip();
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Given");
    f.win.showTooltip(f.a);
    f.win.refreshTooltip();
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Save");
    CHECK(shown(f.win)->anchor() == &f.a);
}

TEST_CASE("refreshTooltip rebuilds a hover tooltip, which keeps the hover rules") {
    Factory fac;
    Fixture f;
    f.a.setTooltipContent(fac.fn());
    f.showA();
    REQUIRE(fac.made == 1);
    f.win.refreshTooltip();
    f.ctx.update(0);
    REQUIRE(shown(f.win));
    CHECK(fac.made == 2);
    CHECK(fac.gone == 1);
    CHECK(f.win.tooltipAnchor() == &f.a);
    // A hover change still hides it.
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0);
    CHECK(fac.gone == 2);
}

TEST_CASE("refreshTooltip rebuilds a focus tooltip, which keeps the focus rules") {
    Factory fac;
    Fixture f;
    f.win.setTooltipOnFocus(true);
    f.a.setTooltipContent(fac.fn());
    key(f.ctx, f.win, wb::Key::Tab);
    f.ctx.update(0.6);
    REQUIRE(shown(f.win));
    f.win.refreshTooltip();
    f.ctx.update(0);
    REQUIRE(shown(f.win));
    CHECK(fac.made == 2);
    // A key that moves no focus leaves it (a focus tooltip); a focus change hides it.
    key(f.ctx, f.win, wb::Key::A);
    CHECK(shown(f.win));
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("refreshTooltip hides when the content is gone, and survives a factory that removes the anchor") {
    Fixture f;
    bool give = true;
    int made = 0;
    SUBCASE("a factory that now returns null hides it") {
        f.a.setTooltipContent([&]() -> std::unique_ptr<wb::Widget> {
            ++made;
            return give ? std::make_unique<wb::Label>("x") : nullptr;
        });
        f.win.showTooltip(f.a);
        REQUIRE(shown(f.win));
        give = false;
        f.win.refreshTooltip();
        CHECK_FALSE(shown(f.win));
        CHECK(f.win.tooltipAnchor() == nullptr);
        CHECK(made == 2);
    }
    SUBCASE("a factory that removes the anchor during the refresh") {
        f.a.setTooltipContent([&]() -> std::unique_ptr<wb::Widget> {
            if (++made == 2) f.a.remove();
            return std::make_unique<wb::Label>("x");
        });
        f.win.showTooltip(f.a);
        REQUIRE(shown(f.win));
        f.win.refreshTooltip();
        CHECK_FALSE(shown(f.win));
        f.ctx.update(1);
        CHECK_FALSE(shown(f.win));
        f.ctx.paintWindow(f.win);
        f.win.refreshTooltip();
        f.win.hideTooltip();
    }
    SUBCASE("the anchor destroyed before the refresh") {
        f.a.setTooltipContent([&] { return std::make_unique<wb::Label>("x"); });
        f.win.showTooltip(f.a);
        f.a.remove();
        f.win.refreshTooltip();
        CHECK_FALSE(shown(f.win));
        f.ctx.update(1);
    }
    // A later hover tooltip still works.
    f.b.setTooltip("B");
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.ctx.update(0.6);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "B");
}

TEST_CASE("showTooltip at a spot, moved, cancels pending hover and focus tooltips, the same spot does not") {
    Factory fac;  // before the Fixture: a content widget's destroyed slot may run in its teardown
    Fixture f;
    f.b.setTooltip("B");
    f.win.showTooltip(f.a, wb::Rect{95, 25, 10, 10});
    SUBCASE("a pending hover tooltip, then a move") {
        ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
        f.ctx.update(0.3);
        f.win.showTooltip(f.a, wb::Rect{105, 25, 10, 10});
        f.ctx.update(0.5);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->anchor() == &f.a);
    }
    SUBCASE("a pending focus tooltip, then a move") {
        f.a.setTooltipContent(fac.fn());  // hides the shown "Save" (the anchor's tooltip changed)
        f.win.showTooltip(f.a, wb::Rect{95, 25, 10, 10});  // built with the content: made 1
        REQUIRE(fac.made == 1);
        f.win.setTooltipOnFocus(true);
        key(f.ctx, f.win, wb::Key::Tab);
        REQUIRE(f.a.hasFocus());
        f.ctx.update(0.3);
        f.win.showTooltip(f.a, wb::Rect{105, 25, 10, 10});
        f.ctx.update(0.5);
        REQUIRE(shown(f.win));
        CHECK(fac.made == 1);  // the focus timer was cancelled: nothing rebuilt the card
    }
    SUBCASE("the same spot again leaves a pending hover tooltip") {
        ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
        f.ctx.update(0.3);
        f.win.showTooltip(f.a, wb::Rect{95, 25, 10, 10});
        f.ctx.update(0.3);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "B");
    }
}

// A shown tooltip follows its anchor's tooltip changes (Widget::setTooltip, setTooltipContent).

TEST_CASE("a hover tooltip follows its anchor's rich text and factory changes") {
    Factory fac;
    Fixture f;
    f.showA();
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    f.a.setTooltip(wb::RichText::parse("[i]Save now[/i]"));
    REQUIRE(shown(f.win) == t);
    REQUIRE(richLabel(f.win));
    CHECK(t->label() == "Save now");
    f.a.setTooltipContent(fac.fn());
    REQUIRE(shown(f.win) == t);
    CHECK(fac.made == 1);
    CHECK(fac.last->parent() == t);
    f.a.setTooltipContent(fac.fn());  // a new factory: built again
    f.ctx.update(0);
    REQUIRE(shown(f.win) == t);
    CHECK(fac.made == 2);
    CHECK(fac.gone == 1);
    // Still a hover tooltip: a hover change hides it.
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("a live text update while the pointer drags keeps the tooltip, as a volume readout does") {
    Fixture f;
    f.win.showTooltip(f.a, wb::Rect{95, 25, 10, 10}, wb::TooltipSide::Above);
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    f.ctx.update(0);
    const wb::Rect at = t->bounds();
    for (int v = 40; v <= 44; ++v) {
        f.a.setTooltip("Volume " + std::to_string(v) + "%");
        f.ctx.update(0.016);
        REQUIRE(shown(f.win) == t);
        CHECK(t->label() == "Volume " + std::to_string(v) + "%");
        CHECK(bottom(t->bounds()) == doctest::Approx(bottom(at)));  // the same spot and side
    }
}

TEST_CASE("a tooltip change on a widget that is not the shown anchor changes nothing") {
    Factory fac;
    Fixture f;
    f.b.setTooltipContent(fac.fn());
    f.ctx.update(0);
    f.showA();
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    f.b.setTooltip("B");
    f.b.setTooltipContent(fac.fn());
    f.b.setTooltip("");
    CHECK(shown(f.win) == t);
    CHECK(t->label() == "Save");
    CHECK(fac.made == 0);
    // An ancestor whose tooltip the anchor's own tooltip hides: no rebuild either.
    f.canvas.setTooltip("canvas");
    CHECK(shown(f.win) == t);
    CHECK(t->label() == "Save");
}

// Tooltips on disabled widgets.

namespace {

void rest(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    ptr(c, w, PointerAction::Move, p);
    c.update(wb::Window::kTooltipDelay + 0.1);
}

// Its tooltipAt tells its state; `asked` counts the calls.
struct StateSpot : wb::Canvas {
    mutable int asked = 0;
    StateSpot() { setHitTestVisible(true); }
    WB_TEST_NOINLINE std::optional<wb::TooltipSpot> tooltipAt(wb::Vec2) const override {
        ++asked;
        return wb::TooltipSpot{enabled() ? "ready" : "not ready", bounds()};
    }
};

}  // namespace

TEST_CASE("a disabled widget shows its tooltip after the delay, and nothing else of a hover") {
    wb::test::FakePlatform plat;
    Fixture f;
    f.ctx.setPlatform(&plat);
    std::vector<bool> hovers;
    int feedback = 0;
    f.a.setCursor(wb::PlatformBackend::Cursor::Hand);
    f.a.hoverChanged.connect([&](bool in) { hovers.push_back(in); });
    const auto heard = f.ctx.feedback.connect([&](wb::UiFeedback, wb::Widget*) { ++feedback; });
    f.a.setEnabled(false);
    f.ctx.update(0);
    SUBCASE("the mouse") {
        f.hoverA();
        f.ctx.update(0.49);
        CHECK_FALSE(shown(f.win));
        f.ctx.update(0.02);
    }
    SUBCASE("a pen") {
        ptr(f.ctx, f.win, PointerAction::Move, f.a.bounds().center(), PointerType::Pen, 7);
        f.ctx.update(0.51);
    }
    wb::Popup* t = shown(f.win);
    REQUIRE(t);
    CHECK(t->label() == "Save");
    CHECK(t->anchor() == &f.a);
    CHECK(t->bounds().center().x == doctest::Approx(f.a.bounds().center().x));
    CHECK(t->bounds().y == doctest::Approx(bottom(f.a.bounds()) + 4));
    CHECK_FALSE(f.a.state().has(wb::WidgetState::Hovered));
    CHECK_FALSE(f.a.hasHoverWithin());
    CHECK_FALSE(f.canvas.hasHoverWithin());
    CHECK(hovers.empty());
    CHECK(feedback == 0);
    CHECK(plat.cursor == wb::PlatformBackend::Cursor::Arrow);
    f.ctx.setPlatform(nullptr);
}

TEST_CASE("a disabled widget's tooltip ends as any hover tooltip does") {
    Fixture f;
    f.a.setEnabled(false);
    f.ctx.update(0);
    const wb::Vec2 at = f.a.bounds().center();
    rest(f.ctx, f.win, at);
    REQUIRE(shown(f.win));
    bool again = false;  // whether a Move over the same widget may show it again
    SUBCASE("another widget") { ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center()); again = true; }
    SUBCASE("nothing") { ptr(f.ctx, f.win, PointerAction::Move, {390, 290}); again = true; }
    SUBCASE("the window left") { ptr(f.ctx, f.win, PointerAction::Leave, at); again = true; }
    SUBCASE("a press") { ptr(f.ctx, f.win, PointerAction::Down, at); ptr(f.ctx, f.win, PointerAction::Up, at); }
    SUBCASE("the wheel") { f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{at, {0, -1}}); }
    SUBCASE("a key") { f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::A, true}); }
    SUBCASE("hideTooltip") { f.win.hideTooltip(); }
    f.ctx.update(0);
    CHECK_FALSE(shown(f.win));
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    rest(f.ctx, f.win, at);
    CHECK((shown(f.win) != nullptr) == again);
}

TEST_CASE("leaving a disabled widget before the delay cancels its tooltip") {
    Fixture f;
    f.a.setEnabled(false);
    f.ctx.update(0);
    f.hoverA();
    f.ctx.update(0.3);
    SUBCASE("to another widget") { ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center()); }
    SUBCASE("out of the window") { ptr(f.ctx, f.win, PointerAction::Leave, {}); }
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("between disabled widgets the tooltip is the nearest one's, the delay starting again") {
    Fixture f;
    f.b.setTooltip("Open");
    f.canvas.setHitTestVisible(true);
    f.canvas.setTooltip("canvas");
    f.canvas.setEnabled(false);
    f.ctx.update(0);
    rest(f.ctx, f.win, f.a.bounds().center());
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Save");
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0.6);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "Open");
    // A whole disabled form: a child without a tooltip shows the form's, below the child.
    rest(f.ctx, f.win, f.under.bounds().center());
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "canvas");
    CHECK(shown(f.win)->anchor() == &f.under);
    CHECK(tooltipCount(f.win) == 1);
}

TEST_CASE("a disabled child without a tooltip shows its enabled parent's, as an enabled child does") {
    for (const bool on : {true, false}) {
        CAPTURE(on);
        Fixture f;
        auto& panel = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
        panel.setTooltip("panel");
        auto& child = place(panel.add<wb::Canvas>().add<wb::Button>("child"), 10, 10, 90, 40);
        child.setEnabled(on);
        f.ctx.update(0);
        const wb::Vec2 inPanel{370, 270};
        rest(f.ctx, f.win, inPanel);
        REQUIRE(shown(f.win));
        // Crossing into the child: hidden once, and back after one delay, below the child.
        ptr(f.ctx, f.win, PointerAction::Move, child.bounds().center());
        CHECK_FALSE(shown(f.win));
        f.ctx.update(0.49);
        CHECK_FALSE(shown(f.win));
        f.ctx.update(0.02);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "panel");
        CHECK(shown(f.win)->anchor() == &child);
        for (int i = 0; i < 5; ++i) {
            ptr(f.ctx, f.win, PointerAction::Move, child.bounds().center() + wb::Vec2{static_cast<float>(i), 0});
            CHECK(shown(f.win));
        }
    }
}

TEST_CASE("a widget enabled or disabled keeps its hover tooltip, waiting or shown") {
    Fixture f;
    auto& panel = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
    auto& child = place(panel.add<wb::Canvas>().add<wb::Button>("child"), 10, 10, 90, 40);
    child.setTooltip("why");
    wb::Widget* flipped = &child;
    bool to = false;
    SUBCASE("disabled") {}
    SUBCASE("its parent disabled") { flipped = &panel; }
    SUBCASE("enabled") { to = true; }
    SUBCASE("its parent enabled") {
        flipped = &panel;
        to = true;
    }
    flipped->setEnabled(!to);
    f.ctx.update(0);
    ptr(f.ctx, f.win, PointerAction::Move, child.bounds().center());
    f.ctx.update(0.3);
    flipped->setEnabled(to);
    f.ctx.update(0);
    CHECK(child.state().has(wb::WidgetState::Hovered) == to);
    f.ctx.update(0.19);
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0.02);  // one delay from the Move, not from the change
    wb::Popup* const t = shown(f.win);
    REQUIRE(t);
    CHECK(t->label() == "why");
    for (const bool on : {!to, to, !to}) {
        flipped->setEnabled(on);
        CHECK(shown(f.win) == t);
        f.ctx.update(0);
        CHECK(shown(f.win) == t);
        CHECK(child.state().has(wb::WidgetState::Hovered) == on);
    }
    // A change of the text is followed in place.
    child.setTooltip("because");
    REQUIRE(shown(f.win) == t);
    CHECK(t->label() == "because");
    child.setTooltip("");
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("a tooltipAt answer that follows the enabled state is asked again when it changes") {
    Fixture f;
    auto& s = place(f.canvas.add<StateSpot>(), 200, 150, 380, 280);
    f.ctx.update(0);
    rest(f.ctx, f.win, s.bounds().center());
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "ready");
    s.setEnabled(false);
    f.ctx.update(0);
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0.6);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "not ready");
    const int asked = s.asked;
    f.ctx.update(1);
    CHECK(s.asked == asked);  // nothing asks while the mouse rests
}

TEST_CASE("a disabled tooltip source removed, hidden or moved away is forgotten, pending or shown") {
    for (const bool isShown : {false, true})
        for (int how = 0; how < 4; ++how) {
            CAPTURE(isShown);
            CAPTURE(how);
            Fixture f;
            auto& other = f.ctx.createWindow({.size = {200, 200}});
            auto& panel = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
            auto& child = place(panel.add<wb::Canvas>().add<wb::Button>("child"), 10, 10, 90, 40);
            child.setTooltip("why");
            child.setEnabled(false);
            f.ctx.update(0);
            ptr(f.ctx, f.win, PointerAction::Move, child.bounds().center());
            f.ctx.update(isShown ? 0.6 : 0.3);
            CHECK((shown(f.win) != nullptr) == isShown);
            if (how == 0) child.remove();
            else if (how == 1) panel.remove();
            else if (how == 2) panel.setVisible(false);
            else CHECK(panel.moveTo(other.root()));
            CHECK_FALSE(shown(f.win));
            f.ctx.update(1);
            CHECK_FALSE(shown(f.win));
            CHECK_FALSE(shown(other));
            f.showA();
            CHECK(shown(f.win)->label() == "Save");
        }
}

TEST_CASE("a layout that moves a disabled widget under the resting mouse starts its tooltip") {
    Fixture f;
    f.a.setEnabled(false);
    f.ctx.update(0);
    const wb::Vec2 at{350, 250};
    ptr(f.ctx, f.win, PointerAction::Move, at);
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    bool left = false;
    SUBCASE("resting") {}
    SUBCASE("the mouse has left the window") {
        ptr(f.ctx, f.win, PointerAction::Leave, at);
        left = true;
    }
    place(f.a, 300, 230, 390, 270);
    f.canvas.invalidateLayout();
    f.ctx.update(0);
    REQUIRE(f.a.bounds().contains(at));
    f.ctx.update(0.6);
    CHECK((shown(f.win) != nullptr) == !left);
    // And away again: it hides.
    place(f.a, 20, 20, 120, 50);
    f.canvas.invalidateLayout();
    f.ctx.update(0);
    CHECK_FALSE(shown(f.win));
}

TEST_CASE("what hides a disabled widget from the mouse hides its tooltip too") {
    Fixture f;
    f.a.setEnabled(false);
    f.ctx.update(0);
    const wb::Vec2 at = f.a.bounds().center();
    SUBCASE("a modal above, and again once it is gone") {
        auto& card = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
        f.ctx.update(0);
        rest(f.ctx, f.win, at);
        REQUIRE(shown(f.win));
        f.win.pushModal(card);
        CHECK_FALSE(shown(f.win));
        f.ctx.update(1);
        rest(f.ctx, f.win, at);
        CHECK_FALSE(shown(f.win));
        f.win.popModal(card);
        f.ctx.update(0);
        f.ctx.update(0.6);
        CHECK(shown(f.win));
    }
    SUBCASE("a modal pushed and popped at once: the delay starts again, as for an enabled widget") {
        auto& card = place(f.canvas.add<wb::Panel>(), 200, 150, 380, 280);
        f.ctx.update(0);
        rest(f.ctx, f.win, at);
        f.win.pushModal(card);
        f.win.popModal(card);
        f.ctx.update(0);
        CHECK_FALSE(shown(f.win));
        f.ctx.update(0.6);
        CHECK(shown(f.win));
    }
    SUBCASE("a popup over it") {
        auto& p = f.win.overlay().add<wb::Popup>();
        p.add<wb::Button>("a button as wide as the one below");
        p.openAt(f.b, {25, 25});
        f.ctx.update(0);
        REQUIRE(p.bounds().contains(at));
        rest(f.ctx, f.win, at);
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("hit-test invisible") {
        f.a.setHitTestVisible(false);
        rest(f.ctx, f.win, at);
        CHECK_FALSE(shown(f.win));
    }
    SUBCASE("moved by its transform") {
        wb::RenderTransform t;
        t.translate = {0, 200};
        f.a.setRenderTransform(t);
        rest(f.ctx, f.win, at);
        CHECK_FALSE(shown(f.win));
        rest(f.ctx, f.win, at + wb::Vec2{0, 200});
        CHECK(shown(f.win));
    }
}

TEST_CASE("disabled widgets show the other kinds of tooltip: per position, rich and content") {
    SUBCASE("per position") {
        SpotFixture f;
        f.spot.setEnabled(false);
        f.ctx.update(0);
        f.moveTo(f.spot.leftHalf().center());
        f.ctx.update(0.6);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "left");
        f.moveTo(f.spot.leftHalf().center() + wb::Vec2{3, 0});
        CHECK(shown(f.win));
        f.moveTo(f.spot.rightHalf().center());
        CHECK_FALSE(shown(f.win));
        f.ctx.update(0.6);
        REQUIRE(shown(f.win));
        CHECK(shown(f.win)->label() == "right");
    }
    SUBCASE("rich") {
        Fixture f;
        f.a.setTooltip(wb::RichText::parse("[b]why[/b]"));
        f.a.setEnabled(false);
        f.ctx.update(0);
        f.showA();
        CHECK(shown(f.win)->label() == "why");
    }
    SUBCASE("content, kept while the widget is enabled") {
        Fixture f;
        Factory fac;
        f.a.setTooltipContent(fac.fn());
        f.a.setEnabled(false);
        f.ctx.update(0);
        f.showA();
        CHECK(fac.made == 1);
        f.a.setEnabled(true);
        f.ctx.update(1);
        CHECK(shown(f.win));
        CHECK(fac.made == 1);
    }
}

TEST_CASE("a disabled tool button, a disabled tab bar and a disabled list show their tooltips") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    SUBCASE("a tool button, whose toolbar has a tooltip too") {
        auto& save = ctx.commands().add("save", "Save");
        auto& bar = place(canvas.add<wb::Toolbar>(), 0, 0, 400, 40);
        bar.setTooltip("bar");
        auto& button = bar.addCommand(save);
        save.setEnabled(false);
        ctx.update(0);
        REQUIRE_FALSE(button.enabled());
        rest(ctx, win, button.bounds().center());
        REQUIRE(shown(win));
        CHECK(shown(win)->label() == "Save");
        wb::Popup* const t = shown(win);
        save.setEnabled(true);
        ctx.update(0);
        CHECK(shown(win) == t);
        CHECK(button.state().has(wb::WidgetState::Hovered));
        CHECK(tooltipCount(win) == 1);
    }
    SUBCASE("a tab") {
        auto& bar = place(canvas.add<wb::TabBar>(), 0, 0, 400, 30);
        bar.addTab({.text = "one", .tooltip = "first"});
        bar.addTab({.text = "two", .tooltip = "second"});
        bar.setEnabled(false);
        ctx.update(0);
        rest(ctx, win, bar.tabRect(1).center());
        REQUIRE(shown(win));
        CHECK(shown(win)->label() == "second");
    }
    SUBCASE("a row whose text is cut short") {
        auto& list = place(canvas.add<wb::ListView>(), 0, 0, 100, 100);
        const std::string text = "A row much too long for a list of a hundred units";
        list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"short", text}));
        list.setEnabled(false);
        ctx.update(0);
        rest(ctx, win, list.itemRect(1).center());
        REQUIRE(shown(win));
        CHECK(shown(win)->label() == text);
        rest(ctx, win, list.itemRect(0).center());
        CHECK_FALSE(shown(win));
    }
}

TEST_CASE("touch shows no tooltip on a disabled widget, nor does a long press") {
    for (const bool on : {true, false}) {
        CAPTURE(on);
        Fixture f;
        f.a.setEnabled(on);
        f.ctx.update(0);
        const wb::Vec2 at = f.a.bounds().center();
        ptr(f.ctx, f.win, PointerAction::Down, at, PointerType::Touch, 3);
        f.ctx.update(2);
        CHECK_FALSE(shown(f.win));
        ptr(f.ctx, f.win, PointerAction::Up, at, PointerType::Touch, 3);
        f.ctx.update(2);
        CHECK_FALSE(shown(f.win));
        // The mouse there afterwards shows it.
        f.showA();
    }
    // A widget disabled under the finger leaves nothing behind for the mouse.
    Fixture f;
    const wb::Vec2 at = f.a.bounds().center();
    ptr(f.ctx, f.win, PointerAction::Down, at, PointerType::Touch, 3);
    f.a.setEnabled(false);
    ptr(f.ctx, f.win, PointerAction::Up, at, PointerType::Touch, 3);
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    f.showA();
}

TEST_CASE("a button that its own click disables shows no tooltip until the mouse comes back") {
    Fixture f;
    f.a.onClick([&] { f.a.setEnabled(false); });
    f.showA();
    const wb::Vec2 at = f.a.bounds().center();
    ptr(f.ctx, f.win, PointerAction::Down, at);
    ptr(f.ctx, f.win, PointerAction::Up, at);
    REQUIRE_FALSE(f.a.enabled());
    f.ctx.update(1);
    CHECK_FALSE(shown(f.win));
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.showA();
}

TEST_CASE("a mouse resting on a disabled widget costs nothing, its tooltip shown or without one") {
    Fixture f;
    bool has = false;
    SUBCASE("without a tooltip") {}
    SUBCASE("its tooltip shown") {
        f.b.setTooltip("B");
        has = true;
    }
    f.b.setEnabled(false);
    f.ctx.update(0);
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    f.ctx.update(1);
    REQUIRE((shown(f.win) != nullptr) == has);
    f.ctx.update(1);
    wb::test::clearRedraw(f.ctx);
    f.ctx.update(1);
    CHECK_FALSE(f.ctx.needsRedraw());
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center() + wb::Vec2{1, 0});
    CHECK_FALSE(f.ctx.needsRedraw());
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    CHECK((shown(f.win) != nullptr) == has);
}

TEST_CASE("dragging a slider or a splitter's handle shows no tooltip, during it or right after it") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    wb::Widget* dragged = nullptr;
    wb::Widget* pane = nullptr;
    float width = 0;
    wb::Vec2 from, to, off;
    SUBCASE("a slider") {
        auto& s = place(canvas.add<wb::Slider>(), 20, 20, 220, 50);
        dragged = &s;
        ctx.update(0);
        from = s.bounds().center();
        to = from + wb::Vec2{40, 0};
        off = {390, 290};
    }
    SUBCASE("a splitter") {
        auto& s = place(canvas.add<wb::Splitter>(), 0, 0, 400, 200);
        pane = &s.add<wb::Canvas>();
        auto& second = s.add<wb::Canvas>();
        dragged = &s;
        ctx.update(0);
        width = pane->bounds().w;
        from = {(pane->bounds().x + width + second.bounds().x) * 0.5f, 100};  // the handle
        to = from + wb::Vec2{40, 0};
        off = {390, 290};
    }
    dragged->setTooltip("drag me");
    rest(ctx, win, from);
    REQUIRE(shown(win));
    ptr(ctx, win, PointerAction::Down, from);
    CHECK_FALSE(shown(win));
    ptr(ctx, win, PointerAction::Move, to);
    ctx.update(1);
    CHECK_FALSE(shown(win));
    if (pane) CHECK(pane->bounds().w > width);
    // Off it and back, still pressed.
    ptr(ctx, win, PointerAction::Move, off);
    ptr(ctx, win, PointerAction::Move, to);
    ctx.update(1);
    CHECK_FALSE(shown(win));
    ptr(ctx, win, PointerAction::Up, to);
    ctx.update(1);
    CHECK_FALSE(shown(win));
    ptr(ctx, win, PointerAction::Move, off);
    rest(ctx, win, to);
    CHECK(shown(win));
}

TEST_CASE("a disabled widget scrolled under a resting mouse shows its tooltip, below where it is drawn") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& area = place(canvas.add<wb::ScrollArea>(), 0, 0, 200, 100);
    auto& col = area.add<wb::Column>();
    std::vector<wb::Button*> rows;
    for (int i = 0; i < 20; ++i) {
        rows.push_back(&col.add<wb::Button>("row"));
        rows.back()->setTooltip("tip " + std::to_string(i)).setEnabled(false);
    }
    ctx.update(0);
    const wb::Vec2 at = rows[1]->bounds().center();
    rest(ctx, win, at);
    REQUIRE(shown(win));
    CHECK(shown(win)->label() == "tip 1");
    area.setScrollOffset({0, rows[6]->bounds().y - rows[1]->bounds().y});
    ctx.update(0);
    CHECK_FALSE(shown(win));
    ctx.update(0.6);
    REQUIRE(shown(win));
    CHECK(shown(win)->label() == "tip 6");
    CHECK(shown(win)->bounds().y == doctest::Approx(bottom(rows[6]->bounds()) + 4));
}

TEST_CASE("the mouse on a disabled widget takes over from a focus tooltip") {
    Fixture f;
    f.win.setTooltipOnFocus(true);
    f.b.setTooltip("B");
    f.b.setEnabled(false);
    f.ctx.update(0);
    key(f.ctx, f.win, wb::Key::Tab);
    f.ctx.update(0.6);
    REQUIRE(shown(f.win));
    REQUIRE(shown(f.win)->label() == "Save");
    ptr(f.ctx, f.win, PointerAction::Move, f.b.bounds().center());
    CHECK_FALSE(shown(f.win));
    f.ctx.update(0.6);
    REQUIRE(shown(f.win));
    CHECK(shown(f.win)->label() == "B");
}

TEST_CASE("a disabled widget's tooltip is its accessible description, as for an enabled one") {
    Fixture f;
    f.a.setEnabled(false);
    f.ctx.update(0);
    wb::AccessInfo before, after;
    f.a.describeAccessibilityInto(before);
    CHECK(before.description == "Save");
    f.showA();
    f.a.describeAccessibilityInto(after);
    CHECK(after.description == before.description);
    CHECK(after.name == before.name);
}
