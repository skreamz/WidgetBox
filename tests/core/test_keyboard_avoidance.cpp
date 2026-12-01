#include <doctest/doctest.h>

#include <memory>
#include <optional>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

constexpr wb::Rect kKeyboard{0, 500, 400, 300};
constexpr float kTop = 500;
constexpr float kMargin = wb::Window::kKeyboardMargin;

// Places a Canvas child at the window-relative rect (x0, y0)-(x1, y1).
template <class T>
T& place(T& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

wb::Widget& block(wb::Widget& parent, float w, float h) {
    auto& b = parent.add<wb::Widget>();
    b.layout().preferred = wb::Size{w, h};
    return b;
}

// Dark, with fields unpadded so a field's input area is its bounds.
std::shared_ptr<wb::Theme> unpadded() {
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"TextField"}, {.padding = wb::Insets{}});
    t->rule({"Popup"}, {.padding = wb::Insets{}});
    return t;
}

// The focused widget's input area in window layout units (as sent to the platform).
wb::Rect area(const wb::Widget& w) {
    const std::optional<wb::TextInputArea> a = w.textInputArea();
    REQUIRE(a);
    return w.mapRectToWindow(a->rect);
}

float bottom(wb::Rect r) { return r.y + r.h; }

void press(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p});
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p});
    c.update(0);
}

// A 400x800 window with a Canvas root and a 40-high TextField at y 700.
struct Rig {
    wb::Context ctx;
    wb::Window& w;
    wb::Canvas& canvas;
    wb::TextField& field;
    explicit Rig(float fieldY = 700)
        : w(ctx.createWindow({.size = {400, 800}})), canvas(w.root().add<wb::Canvas>()),
          field(place(canvas.add<wb::TextField>(), 0, fieldY, 400, fieldY + 40)) {
        ctx.setTheme(unpadded());
        ctx.update(0);
    }
};

// A 400x800 window whose root is a ScrollArea: `before` units of content, a 40-high TextField,
// then `after` units.
struct ScrollRig {
    wb::Context ctx;
    wb::Window& w;
    wb::ScrollArea& scroll;
    wb::TextField* field = nullptr;
    explicit ScrollRig(float before = 700, float after = 1000)
        : w(ctx.createWindow({.size = {400, 800}})), scroll(w.root().add<wb::ScrollArea>()) {
        ctx.setTheme(unpadded());
        block(scroll, 400, before);
        field = &scroll.add<wb::TextField>();
        field->layout().preferred = wb::Size{400, 40};
        block(scroll, 400, after);
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("a field above the keyboard moves nothing") {
    Rig r(300);
    r.field.focus();
    r.ctx.update(0);
    const wb::Rect before = r.field.bounds();
    r.w.setKeyboardRect(kKeyboard);
    r.ctx.update(0);
    CHECK(r.w.keyboardLift() == 0);
    CHECK(r.field.bounds() == before);
    CHECK(r.w.rootRect() == r.w.contentRect());
}

TEST_CASE("a focused field under the keyboard scrolls above it through its ScrollArea") {
    ScrollRig r;
    r.field->focus();
    r.ctx.update(0);
    CHECK(r.scroll.scrollOffset().y == 0);
    r.w.setKeyboardRect(kKeyboard);
    r.ctx.update(0);
    CHECK(bottom(area(*r.field)) <= kTop - kMargin + 0.01f);
    CHECK(bottom(area(*r.field)) == doctest::Approx(kTop - kMargin));
    CHECK(r.w.keyboardLift() == 0);
    CHECK(r.scroll.scrollOffset().y > 0);
}

TEST_CASE("with no ScrollArea the content lifts by the overlap and returns when the keyboard hides") {
    Rig r;
    r.field.focus();
    r.ctx.update(0);
    CHECK(r.field.bounds().h == 40);
    CHECK(area(r.field) == r.field.bounds());
    r.w.setKeyboardRect(kKeyboard);
    r.ctx.update(0);
    const float lift = 700 + 40 + kMargin - kTop;
    CHECK(r.w.keyboardLift() == doctest::Approx(lift));
    CHECK(r.field.bounds().y == doctest::Approx(700 - lift));
    CHECK(r.w.root().bounds().y == doctest::Approx(-lift));
    CHECK(r.w.overlay().bounds().y == doctest::Approx(-lift));
    CHECK(r.w.rootRect().y == doctest::Approx(-lift));
    r.w.setKeyboardRect(std::nullopt);
    r.ctx.update(0);
    CHECK(r.w.keyboardLift() == 0);
    CHECK(r.field.bounds().y == 700);
    CHECK(r.w.root().bounds() == r.w.contentRect());
}

TEST_CASE("the text input area sent to the platform follows the lift") {
    Rig r;
    wb::test::FakePlatform platform;
    r.ctx.setPlatform(&platform);
    r.field.focus();
    r.ctx.update(0);
    REQUIRE_FALSE(platform.textAreas.empty());
    CHECK(platform.textAreas.back().rect.y == 700);
    r.w.setKeyboardRect(kKeyboard);
    r.ctx.update(0);
    CHECK(platform.textAreas.back().rect.y == doctest::Approx(700 - r.w.keyboardLift()));
    CHECK(bottom(platform.textAreas.back().rect) == doctest::Approx(kTop - kMargin));
    r.ctx.setPlatform(nullptr);
}

TEST_CASE("a ScrollArea at its end scrolls what it can and the rest lifts") {
    // Content 740 + 40 + 40 = 820 in an 800 viewport: 20 units of scroll.
    ScrollRig r(740, 40);
    r.field->focus();
    r.ctx.update(0);
    r.w.setKeyboardRect(kKeyboard);
    r.ctx.update(0);
    CHECK(r.scroll.scrollOffset().y == doctest::Approx(20));
    // Scrolled to 720..760, lifted by the rest.
    CHECK(r.w.keyboardLift() == doctest::Approx(760 + kMargin - kTop));
    CHECK(bottom(area(*r.field)) == doctest::Approx(kTop - kMargin));
}

TEST_CASE("the scroll offset goes back when the keyboard hides unless the user scrolled") {
    SUBCASE("untouched") {
        ScrollRig r;
        r.field->focus();
        r.ctx.update(0);
        r.w.setKeyboardRect(kKeyboard);
        r.ctx.update(0);
        CHECK(r.scroll.scrollOffset().y > 0);
        r.w.setKeyboardRect(std::nullopt);
        r.ctx.update(0);
        CHECK(r.scroll.scrollOffset().y == 0);
        CHECK(r.field->bounds().y == 700);
    }
    SUBCASE("the user scrolled meanwhile") {
        ScrollRig r;
        r.scroll.setScrollOffset({0, 50});
        r.ctx.update(0);
        r.field->focus();
        r.ctx.update(0);
        r.w.setKeyboardRect(kKeyboard);
        r.ctx.update(0);
        const float avoided = r.scroll.scrollOffset().y;
        CHECK(avoided > 50);
        r.scroll.setScrollOffset({0, avoided + 30});
        r.ctx.update(0);
        r.w.setKeyboardRect(std::nullopt);
        r.ctx.update(0);
        CHECK(r.scroll.scrollOffset().y == doctest::Approx(avoided + 30));
    }
    SUBCASE("focus leaving text input restores too") {
        ScrollRig r;
        r.field->focus();
        r.ctx.update(0);
        r.w.setKeyboardRect(kKeyboard);
        r.ctx.update(0);
        CHECK(r.scroll.scrollOffset().y > 0);
        r.w.clearFocus();
        r.ctx.update(0);
        CHECK(r.scroll.scrollOffset().y == 0);
    }
}

TEST_CASE("a keyboard height change re-avoids") {
    Rig r;
    r.field.focus();
    r.ctx.update(0);
    r.w.setKeyboardRect(kKeyboard);
    r.ctx.update(0);
    const float lift = r.w.keyboardLift();
    CHECK(lift == doctest::Approx(740 + kMargin - kTop));
    r.w.setKeyboardRect(wb::Rect{0, 400, 400, 400});
    r.ctx.update(0);
    CHECK(r.w.keyboardLift() == doctest::Approx(lift + 100));
    CHECK(bottom(area(r.field)) == doctest::Approx(400 - kMargin));
    r.w.setKeyboardRect(wb::Rect{0, 600, 400, 200});
    r.ctx.update(0);
    CHECK(r.w.keyboardLift() == doctest::Approx(lift - 100));
}

TEST_CASE("focus moving to another field re-avoids from zero") {
    Rig r;
    auto& low = place(r.canvas.add<wb::TextField>(), 0, 650, 400, 690);
    auto& high = place(r.canvas.add<wb::TextField>(), 0, 300, 400, 340);
    r.field.focus();
    r.ctx.update(0);
    r.w.setKeyboardRect(kKeyboard);
    r.ctx.update(0);
    CHECK(r.w.keyboardLift() == doctest::Approx(740 + kMargin - kTop));
    low.focus();
    r.ctx.update(0);
    CHECK(r.w.keyboardLift() == doctest::Approx(690 + kMargin - kTop));
    CHECK(bottom(area(low)) == doctest::Approx(kTop - kMargin));
    high.focus();
    r.ctx.update(0);
    CHECK(r.w.keyboardLift() == 0);
    CHECK(high.bounds().y == 300);
}

TEST_CASE("a caret dropping under the keyboard while typing scrolls again") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {400, 800}});
    auto& scroll = w.root().add<wb::ScrollArea>();
    block(scroll, 400, 300);
    auto& edit = scroll.add<wb::TextEdit>();
    edit.setHeightInLines(1, 0);  // grows with its lines
    edit.setText("a");
    block(scroll, 400, 1000);
    ctx.update(0);
    edit.focus();
    ctx.update(0);
    w.setKeyboardRect(kKeyboard);
    ctx.update(0);
    CHECK(scroll.scrollOffset().y == 0);
    CHECK(w.keyboardLift() == 0);
    int presses = 0;
    while (bottom(area(edit)) + kMargin <= kTop && presses < 200) {
        ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Enter, true});
        ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Enter, false});
        ctx.update(0);
        ++presses;
        if (scroll.scrollOffset().y > 0) break;
    }
    REQUIRE(presses < 200);
    CHECK(scroll.scrollOffset().y > 0);
    CHECK(bottom(area(edit)) <= kTop - kMargin + 0.01f);
    CHECK(w.keyboardLift() == 0);
}

TEST_CASE("hit testing follows the lift") {
    Rig r;
    auto& other = place(r.canvas.add<wb::TextField>(), 0, 300, 400, 340);
    r.field.focus();
    r.ctx.update(0);
    r.w.setKeyboardRect(kKeyboard);
    r.ctx.update(0);
    const float lift = r.w.keyboardLift();
    REQUIRE(lift > 0);
    CHECK(other.bounds().y == doctest::Approx(300 - lift));
    // Where `other` was before the lift is empty canvas now: nothing takes focus there.
    SUBCASE("a press at the lifted position") {
        press(r.ctx, r.w, {200, 300 - lift + 20});
        CHECK(r.w.focusedWidget() == &other);
        CHECK(r.w.keyboardLift() == 0);  // `other` is above the keyboard
    }
    SUBCASE("a press at the field's lifted position keeps it focused") {
        press(r.ctx, r.w, {200, 700 - lift + 20});
        CHECK(r.w.focusedWidget() == &r.field);
        CHECK(r.w.keyboardLift() == doctest::Approx(lift));
    }
}

TEST_CASE("popups move with the lift") {
    Rig r;
    auto& label = place(r.canvas.add<wb::Label>("anchor"), 0, 400, 100, 420);
    auto& popup = r.w.overlay().add<wb::Popup>();
    block(popup, 60, 40);
    auto& pinned = r.w.overlay().add<wb::Widget>();
    pinned.layout().offsets = {10, 600, 50, 640};
    popup.open(label);
    r.field.focus();
    r.ctx.update(0);
    REQUIRE(popup.isOpen());
    const wb::Rect before = popup.bounds();
    const wb::Rect pinnedBefore = pinned.bounds();
    r.w.setKeyboardRect(kKeyboard);
    r.ctx.update(0);
    const float lift = r.w.keyboardLift();
    REQUIRE(lift > 0);
    CHECK(popup.isOpen());
    CHECK(popup.bounds().y == doctest::Approx(before.y - lift));
    CHECK(pinned.bounds().y == doctest::Approx(pinnedBefore.y - lift));
}

TEST_CASE("keyboard avoidance off leaves layout alone") {
    Rig r;
    r.w.setKeyboardAvoidance(false);
    CHECK_FALSE(r.w.keyboardAvoidance());
    r.field.focus();
    r.ctx.update(0);
    r.w.setKeyboardRect(kKeyboard);
    r.ctx.update(0);
    CHECK(r.w.keyboardLift() == 0);
    CHECK(r.field.bounds().y == 700);
    REQUIRE(r.w.keyboardRect());
    CHECK(*r.w.keyboardRect() == kKeyboard);
    // On again: it avoids; off while lifted: back down.
    r.w.setKeyboardAvoidance(true);
    r.ctx.update(0);
    CHECK(r.w.keyboardLift() > 0);
    r.w.setKeyboardAvoidance(false);
    r.ctx.update(0);
    CHECK(r.w.keyboardLift() == 0);
    CHECK(r.field.bounds().y == 700);
}

TEST_CASE("the keyboard rectangle is in platform logical units") {
    wb::Context ctx;
    ctx.setTheme(unpadded());
    ctx.setUserScale(2);
    auto& w = ctx.createWindow({.size = {800, 1600}});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& field = place(canvas.add<wb::TextField>(), 0, 700, 400, 740);
    ctx.update(0);
    field.focus();
    ctx.update(0);
    w.setKeyboardRect(wb::Rect{0, 1000, 800, 600});
    REQUIRE(w.keyboardRect());
    CHECK(*w.keyboardRect() == wb::Rect{0, 1000, 800, 600});
    REQUIRE(w.keyboardLayoutRect());
    CHECK(*w.keyboardLayoutRect() == kKeyboard);
    ctx.update(0);
    CHECK(w.keyboardLift() == doctest::Approx(740 + kMargin - kTop));
}

TEST_CASE("removing the focused field while the keyboard is up drops the lift and restores nothing stale") {
    SUBCASE("the field") {
        ScrollRig r(740, 40);
        r.field->focus();
        r.ctx.update(0);
        r.w.setKeyboardRect(kKeyboard);
        r.ctx.update(0);
        REQUIRE(r.w.keyboardLift() > 0);
        REQUIRE(r.scroll.scrollOffset().y > 0);
        r.field->remove(wb::Transition::Immediate);
        r.ctx.update(0);
        CHECK(r.w.focusedWidget() == nullptr);
        CHECK(r.w.keyboardLift() == 0);
        CHECK(r.w.root().bounds() == r.w.contentRect());
        r.w.setKeyboardRect(std::nullopt);
        r.ctx.update(0);
        CHECK(r.w.keyboardLift() == 0);
    }
    SUBCASE("the ScrollArea it scrolled") {
        wb::Context ctx;
        ctx.setTheme(unpadded());
        auto& w = ctx.createWindow({.size = {400, 800}});
        auto& col = w.root().add<wb::Column>();
        auto& scroll = col.add<wb::ScrollArea>();
        scroll.layout().stretch = 1;
        block(scroll, 400, 700);
        auto& field = scroll.add<wb::TextField>();
        block(scroll, 400, 1000);
        auto& spare = col.add<wb::TextField>();
        ctx.update(0);
        field.focus();
        ctx.update(0);
        w.setKeyboardRect(kKeyboard);
        ctx.update(0);
        REQUIRE(scroll.scrollOffset().y > 0);
        // Focus moves on (the saved offset stays for the keyboard session), then the area goes.
        spare.focus();
        ctx.update(0);
        scroll.remove(wb::Transition::Immediate);
        ctx.update(0);
        w.setKeyboardRect(std::nullopt);
        ctx.update(0);
        CHECK(w.keyboardLift() == 0);
        CHECK(w.focusedWidget() == &spare);
    }
    SUBCASE("the focused field's ScrollArea, keyboard up") {
        ScrollRig r(740, 40);
        r.field->focus();
        r.ctx.update(0);
        r.w.setKeyboardRect(kKeyboard);
        r.ctx.update(0);
        REQUIRE(r.w.keyboardLift() > 0);
        r.scroll.remove(wb::Transition::Immediate);
        r.ctx.update(0);
        CHECK(r.w.keyboardLift() == 0);
        r.w.setKeyboardRect(std::nullopt);
        r.ctx.update(0);
        CHECK(r.w.keyboardLift() == 0);
    }
}

TEST_CASE("keyboardChanged fires once per change") {
    Rig r;
    int changes = 0;
    r.w.keyboardChanged.connect([&] { ++changes; });
    r.w.setKeyboardRect(kKeyboard);
    CHECK(changes == 1);
    r.w.setKeyboardRect(kKeyboard);
    CHECK(changes == 1);
    r.w.setKeyboardRect(wb::Rect{0, 450, 400, 350});
    CHECK(changes == 2);
    r.w.setKeyboardRect(std::nullopt);
    CHECK(changes == 3);
    CHECK_FALSE(r.w.keyboardRect());
    // Hidden in another spelling: no change.
    r.w.setKeyboardRect(wb::Rect{0, 800, 400, 0});
    r.w.setKeyboardRect(wb::Rect{0, 500, 400, -5});
    CHECK(changes == 3);
    CHECK_FALSE(r.w.keyboardRect());
    CHECK_FALSE(r.w.keyboardLayoutRect());
    // A change requests a redraw.
    wb::TestAccess::clearRedraw(r.ctx);
    r.w.setKeyboardRect(kKeyboard);
    CHECK(changes == 4);
    CHECK(r.ctx.needsRedraw());
}

TEST_CASE("a window at rest with the keyboard shown has no timer and asks for no redraw") {
    Rig r;
    r.w.setKeyboardRect(kKeyboard);
    r.ctx.update(0);
    r.ctx.update(0);
    wb::TestAccess::clearRedraw(r.ctx);
    r.ctx.update(0);
    CHECK_FALSE(r.ctx.needsRedraw());
    CHECK_FALSE(r.ctx.timeUntilNextTimer());
}

TEST_CASE("a lifted header does not bleed") {
    wb::Context ctx;
    ctx.setTheme(unpadded());
    auto& w = ctx.createWindow({.size = {400, 800}});
    w.setSafeInsets({0, 40, 0, 0});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& header = place(canvas.add<wb::Widget>(), 0, 0, 400, 50);  // window y 40..90
    header.setSafeAreaBleed({.top = true});
    auto& footer = canvas.add<wb::Widget>();
    footer.layout().anchors = {0, 1, 1, 1};
    footer.layout().offsets = {0, -50, 0, 0};  // window y 750..800
    footer.setSafeAreaBleed({.bottom = true});
    auto& field = place(canvas.add<wb::TextField>(), 0, 660, 400, 700);  // window y 700..740
    ctx.update(0);
    CHECK(header.backgroundRect() == wb::Rect{0, 0, 400, 90});  // at rest it bleeds
    CHECK(footer.backgroundRect() == footer.bounds());
    field.focus();
    ctx.update(0);
    w.setKeyboardRect(kKeyboard);
    ctx.update(0);
    const float lift = w.keyboardLift();
    REQUIRE(lift == doctest::Approx(740 + kMargin - kTop));
    REQUIRE(lift > 40);
    CHECK(header.bounds().y == doctest::Approx(40 - lift));
    // Lifted past the window's top, the header keeps its own box: its background is not cut
    // or stretched to the window edge.
    CHECK(header.backgroundRect() == header.bounds());
    // The footer, lifted off the window's bottom, still lies on the lifted rect's bottom edge:
    // its background reaches down behind the keyboard to the window's bottom.
    CHECK(footer.bounds().y == doctest::Approx(750 - lift));
    CHECK(bottom(footer.backgroundRect()) == doctest::Approx(800));
    CHECK(footer.backgroundRect().y == doctest::Approx(750 - lift));
}

TEST_CASE("a header lifted less than the top inset still bleeds to the window top") {
    wb::Context ctx;
    ctx.setTheme(unpadded());
    auto& w = ctx.createWindow({.size = {400, 800}});
    w.setSafeInsets({0, 40, 0, 0});
    auto& canvas = w.root().add<wb::Canvas>();
    auto& header = place(canvas.add<wb::Widget>(), 0, 0, 400, 50);  // window y 40..90
    header.setSafeAreaBleed({.top = true});
    auto& field = place(canvas.add<wb::TextField>(), 0, 430, 400, 470);  // window y 470..510
    field.focus();
    ctx.update(0);
    w.setKeyboardRect(kKeyboard);
    ctx.update(0);
    const float lift = w.keyboardLift();
    REQUIRE(lift == doctest::Approx(510 + kMargin - kTop));
    REQUIRE(lift > 0);
    REQUIRE(lift < 40);
    CHECK(header.bounds().y == doctest::Approx(40 - lift));
    // Its top still lies on the lifted rect's top edge, below the window's: the background
    // grows up to y 0, so no gap shows under the status bar.
    CHECK(header.backgroundRect() == wb::Rect{0, 0, 400, 90 - lift});
}
