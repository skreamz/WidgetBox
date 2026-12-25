// Animated scrolling: ScrollArea::scrollTo, opt-in smooth scrolling for the public reveals and the
// page keys, and how the animation shares the offset with input, flings and the time scale.
#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/easing.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::Key;
using wb::PointerAction;
using wb::PointerType;

void sendKey(wb::Context& c, wb::Window& w, Key k, wb::Modifiers mods = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, mods});
    c.update(0);
}

bool near(float a, float b, float tol = 0.5f) { return std::abs(a - b) < tol; }

float outCubic(float t) { return wb::Easing(wb::Ease::OutCubic)(t); }

// A 300 x 200 window filled by a ScrollArea of 125 Buttons 40 high: 5000 of content, a range of
// 4800. The area sits in a Column, so a time scale can freeze its parent.
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::ScrollArea& sa = col.add<wb::ScrollArea>();
    std::vector<wb::Button*> buttons;

    explicit Fixture(int rows = 125) {
        col.layout().stretch = 1;
        sa.layout().stretch = 1;
        for (int i = 0; i < rows; ++i) {
            auto& b = sa.add<wb::Button>("b" + std::to_string(i));
            b.layout().preferred.h = 40;
            buttons.push_back(&b);
        }
        ctx.update(0);
    }
    float y() const { return sa.scrollOffset().y; }
    void touch(PointerAction a, float yPos, double dt = 0.01) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, {100, yPos}, 0, 1});
        ctx.update(dt);
    }
};

std::shared_ptr<wb::StringListModel> rows(std::size_t n) {
    std::vector<std::string> r;
    for (std::size_t i = 0; i < n; ++i) r.push_back("row " + std::to_string(i));
    return std::make_shared<wb::StringListModel>(std::move(r));
}

// A 300 x 200 window filled by a ListView of 1000 rows 20 high.
struct ListFixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ListView& list = win.root().add<wb::ListView>();

    ListFixture() {
        list.setRowHeight(20);
        list.setModel(rows(1000));
        ctx.update(0);
    }
    float y() const { return list.scrollOffset().y; }
};

std::string manyLines(int n) {
    std::string s;
    for (int i = 0; i < n; ++i) s += "line " + std::to_string(i) + "\n";
    return s;
}

// A 300 x 200 window filled by a TextEdit of 300 lines.
struct EditFixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::TextEdit& te = win.root().add<wb::TextEdit>();

    EditFixture() {
        ctx.setAppleModifiers(false);  // Ctrl is Primary
        te.setText(manyLines(300));
        ctx.update(0);
    }
    float y() const { return te.scrollOffset().y; }
};

}  // namespace

TEST_CASE("scrollTo animates over its seconds with the ease") {
    Fixture f;
    CHECK_FALSE(f.sa.smoothScrolling());
    std::vector<float> emitted;
    f.sa.onScrolled([&](wb::Vec2 o) { emitted.push_back(o.y); });
    f.sa.scrollTo({0, 1000}, wb::ScrollAnimation{});
    CHECK(f.sa.scrollAnimating());
    CHECK(f.y() == 0);  // nothing moves until the next frame
    f.ctx.update(0.125);
    CHECK(near(f.y(), 1000 * outCubic(0.5f)));
    REQUIRE(emitted.size() == 1);
    CHECK(emitted[0] == f.y());
    CHECK(f.sa.scrollAnimating());
    f.ctx.update(0.125);
    CHECK(f.y() == 1000);
    CHECK_FALSE(f.sa.scrollAnimating());
    REQUIRE(emitted.size() == 2);
    CHECK(emitted[1] == 1000);
    // Over: no more frames, no more signals, nothing keeps the app awake.
    CHECK_FALSE(f.sa.isTicking());
    f.ctx.update(0.1);
    CHECK(emitted.size() == 2);
    CHECK(f.y() == 1000);
}

TEST_CASE("scrollTo with seconds not positive and finite is instant") {
    for (float s : {0.f, -1.f, std::nanf(""), INFINITY}) {
        Fixture f;
        f.sa.scrollTo({0, 600}, wb::ScrollAnimation{s});
        CHECK_FALSE(f.sa.scrollAnimating());
        f.ctx.update(0);
        CHECK(f.y() == 600);
    }
}

TEST_CASE("scrollTo takes its own seconds and ease") {
    Fixture f;
    f.sa.scrollTo({0, 800}, wb::ScrollAnimation{1.f, wb::Ease::Linear});
    f.ctx.update(0.25);
    CHECK(near(f.y(), 200));
    f.ctx.update(0.75);
    CHECK(f.y() == 800);
}

TEST_CASE("a new scrollTo retargets from the current offset") {
    Fixture f;
    f.sa.scrollTo({0, 1000}, wb::ScrollAnimation{});
    f.ctx.update(0.125);
    const float y1 = f.y();
    REQUIRE(y1 > 0);
    f.sa.scrollTo({0, 200}, wb::ScrollAnimation{});
    CHECK(f.sa.scrollAnimating());
    f.ctx.update(0.125);
    CHECK(near(f.y(), y1 + (200 - y1) * outCubic(0.5f)));
    f.ctx.update(0.125);
    CHECK(f.y() == 200);
    CHECK_FALSE(f.sa.scrollAnimating());
}

TEST_CASE("setScrollOffset during the animation stops it and wins") {
    Fixture f;
    f.sa.scrollTo({0, 1000}, wb::ScrollAnimation{});
    f.ctx.update(0.1);
    f.sa.setScrollOffset({0, 300});
    CHECK_FALSE(f.sa.scrollAnimating());
    f.ctx.update(0.2);
    CHECK(f.y() == 300);
    f.ctx.update(0.2);
    CHECK(f.y() == 300);
}

TEST_CASE("a wheel, a drag or a fling stops the animation") {
    Fixture f;
    f.sa.scrollTo({0, 2000}, wb::ScrollAnimation{});
    f.ctx.update(0.05);
    const float y1 = f.y();
    REQUIRE(y1 > 0);
    REQUIRE(f.sa.scrollAnimating());
    SUBCASE("wheel") {
        f.ctx.queueEvent(f.win.id(), wb::ScrollEvent{{100, 100}, {0, -1}});
        f.ctx.update(0);
        CHECK_FALSE(f.sa.scrollAnimating());
        CHECK(f.y() == y1 + wb::ScrollArea::kWheelStep);
        f.ctx.update(0.3);
        CHECK(f.y() == y1 + wb::ScrollArea::kWheelStep);
    }
    SUBCASE("drag") {
        f.touch(PointerAction::Down, 150, 0);
        f.touch(PointerAction::Move, 130, 0);
        CHECK_FALSE(f.sa.scrollAnimating());
        const float y2 = f.y();
        CHECK(near(y2, y1 + 20));
        f.ctx.update(0.3);
        CHECK(f.y() == y2);
    }
    SUBCASE("fling") {
        float yPos = 150;
        f.touch(PointerAction::Down, yPos);
        for (int i = 0; i < 5; ++i) f.touch(PointerAction::Move, yPos -= 20);
        f.touch(PointerAction::Up, yPos);
        CHECK(f.sa.flinging());
        CHECK_FALSE(f.sa.scrollAnimating());
    }
    SUBCASE("scrollTo stops a fling") {
        float yPos = 150;
        f.touch(PointerAction::Down, yPos);
        for (int i = 0; i < 5; ++i) f.touch(PointerAction::Move, yPos -= 20);
        f.touch(PointerAction::Up, yPos);
        REQUIRE(f.sa.flinging());
        f.sa.scrollTo({0, 100}, wb::ScrollAnimation{});
        CHECK_FALSE(f.sa.flinging());
        CHECK(f.sa.scrollAnimating());
        f.ctx.update(0.3);
        CHECK(f.y() == 100);
    }
}

TEST_CASE("reduced motion makes scrollTo instant") {
    Fixture f;
    f.ctx.setReducedMotionOverride(true);
    f.sa.scrollTo({0, 1000}, wb::ScrollAnimation{});
    CHECK_FALSE(f.sa.scrollAnimating());
    f.ctx.update(0);
    CHECK(f.y() == 1000);
    SUBCASE("and ends one that runs") {
        f.ctx.setReducedMotionOverride(false);
        f.sa.scrollTo({0, 0}, wb::ScrollAnimation{});
        f.ctx.update(0.05);
        REQUIRE(f.sa.scrollAnimating());
        f.ctx.setReducedMotionOverride(true);
        f.ctx.update(0.01);
        CHECK_FALSE(f.sa.scrollAnimating());
        CHECK(f.y() == 0);
    }
}

TEST_CASE("the target is clamped again when the content shrinks mid-animation") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& sa = win.root().add<wb::ScrollArea>();
    auto& block = sa.add<wb::Widget>();
    block.layout().preferred.h = 5000;
    ctx.update(0);
    sa.scrollTo({0, 4800}, wb::ScrollAnimation{});
    ctx.update(0.01);
    REQUIRE(sa.scrollAnimating());
    REQUIRE(sa.scrollOffset().y < 800);
    block.layout().preferred.h = 1000;  // a range of 800
    block.invalidateLayout();
    ctx.update(0.05);
    CHECK(sa.scrollOffset().y <= 800);
    CHECK(sa.scrollAnimating());
    SUBCASE("it lands on the new end") {
        ctx.update(0.3);
        CHECK(sa.scrollOffset().y == 800);
        CHECK_FALSE(sa.scrollAnimating());
    }
    SUBCASE("and follows the content when it grows back") {
        block.layout().preferred.h = 5000;
        block.invalidateLayout();
        ctx.update(0.05);  // laid out after this frame's step
        CHECK(sa.scrollAnimating());
        ctx.update(0.3);
        CHECK(sa.scrollOffset().y == 4800);
        CHECK_FALSE(sa.scrollAnimating());
    }
}

TEST_CASE("smooth scrolling animates scrollToIndex and Page Down, not a caret move") {
    SUBCASE("scrollToIndex") {
        ListFixture f;
        f.list.setSmoothScrolling(true);
        CHECK(f.list.smoothScrolling());
        f.list.scrollToIndex(500);
        f.ctx.update(0);
        CHECK(f.list.scrollAnimating());
        CHECK(f.y() == 0);
        f.ctx.update(0.125);
        CHECK(near(f.y(), (501 * 20 - 200) * outCubic(0.5f), 1.f));
        f.ctx.update(0.125);
        CHECK(f.y() == 501 * 20 - 200);
        CHECK_FALSE(f.list.scrollAnimating());
    }
    SUBCASE("Page Down, Home and End on a ScrollArea") {
        Fixture f;
        f.sa.setSmoothScrolling(true);
        f.sa.setKeyboardScroll(wb::KeyboardScroll::Always);
        f.sa.focus();
        const float page = 200 - wb::ScrollArea::kPageMargin;
        sendKey(f.ctx, f.win, Key::PageDown);
        CHECK(f.sa.scrollAnimating());
        CHECK(f.y() == 0);
        // A second press while it runs goes a page past the first one's target.
        sendKey(f.ctx, f.win, Key::PageDown);
        f.ctx.update(0.3);
        CHECK(f.y() == 2 * page);
        sendKey(f.ctx, f.win, Key::End);
        CHECK(f.sa.scrollAnimating());
        f.ctx.update(0.3);
        CHECK(f.y() == 4800);
        sendKey(f.ctx, f.win, Key::Home);
        CHECK(f.sa.scrollAnimating());
        f.ctx.update(0.3);
        CHECK(f.y() == 0);
        // Home at the start moves nothing.
        sendKey(f.ctx, f.win, Key::Home);
        CHECK_FALSE(f.sa.scrollAnimating());
    }
    SUBCASE("End in a list") {
        ListFixture f;
        f.list.setSmoothScrolling(true);
        f.list.focus();
        sendKey(f.ctx, f.win, Key::End);
        CHECK(f.list.scrollAnimating());
        f.ctx.update(0.3);
        CHECK(f.y() == 1000 * 20 - 200);
    }
    SUBCASE("a list's arrow keys stay instant") {
        ListFixture f;
        f.list.setSmoothScrolling(true);
        f.list.focus();
        // The first Down makes row 0 current; the twelfth reaches row 11, below the view.
        for (int i = 0; i < 12; ++i) sendKey(f.ctx, f.win, Key::Down);
        CHECK_FALSE(f.list.scrollAnimating());
        CHECK(f.y() == 12 * 20 - 200);
    }
    SUBCASE("Widget::scrollIntoView") {
        Fixture f;
        f.sa.setSmoothScrolling(true);
        f.buttons[40]->scrollIntoView();
        CHECK(f.sa.scrollAnimating());
        f.ctx.update(0.3);
        CHECK(f.y() == 41 * 40 - 200);
    }
    SUBCASE("scrollToChild") {
        Fixture f;
        f.sa.setSmoothScrolling(true);
        f.sa.scrollToChild(*f.buttons[40], wb::RevealAlign::Start);
        f.ctx.update(0);
        CHECK(f.sa.scrollAnimating());
        CHECK(f.y() < 40 * 40);
        f.ctx.update(0.3);
        CHECK(f.y() == 40 * 40);
    }
    SUBCASE("focus following Tab stays instant") {
        Fixture f;
        f.sa.setSmoothScrolling(true);
        f.buttons[4]->focus();
        f.ctx.update(0);
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::Tab, true, false, {}});
        f.ctx.update(0);
        REQUIRE(f.buttons[5]->hasFocus());
        CHECK_FALSE(f.sa.scrollAnimating());
        CHECK(f.y() > 0);
    }
    SUBCASE("revealPosition animates, a caret move does not") {
        EditFixture f;
        f.te.setSmoothScrolling(true);
        f.te.revealPosition({200, 0}, wb::RevealAlign::Start);
        f.ctx.update(0);
        CHECK(f.te.scrollAnimating());
        CHECK(f.y() == 0);
        f.ctx.update(0.3);
        const float target = f.y();
        CHECK(target > 0);
        CHECK_FALSE(f.te.scrollAnimating());
        // The caret (line 0) moved to the end with Ctrl+End: revealed at once.
        f.te.focus();
        f.ctx.update(0);
        sendKey(f.ctx, f.win, Key::End, {.ctrl = true, .primary = true});
        f.ctx.update(0);
        CHECK_FALSE(f.te.scrollAnimating());
        CHECK(f.y() > target);
    }
}

TEST_CASE("the editor's own reveals stay instant under smooth scrolling") {
    EditFixture f;
    f.te.setSmoothScrolling(true);
    f.te.focus();
    f.ctx.update(0);
    sendKey(f.ctx, f.win, Key::End, {.ctrl = true, .primary = true});  // a caret move: instant
    f.ctx.update(0);
    REQUIRE_FALSE(f.te.scrollAnimating());
    const float bottom = f.y();
    REQUIRE(bottom > 0);
    SUBCASE("Enter at the last visible line") {
        sendKey(f.ctx, f.win, Key::Enter);
        CHECK_FALSE(f.te.scrollAnimating());
        CHECK(f.y() > bottom);  // already at the new end
    }
    SUBCASE("undo") {
        sendKey(f.ctx, f.win, Key::Enter);
        f.te.setScrollOffset({0, 0});
        f.ctx.update(0);
        REQUIRE(f.y() == 0);
        f.te.undo();
        f.ctx.update(0);
        CHECK_FALSE(f.te.scrollAnimating());
        CHECK(f.y() == bottom);
    }
    SUBCASE("the accessibility SetSelection action") {
        wb::test::RecordingAccessBridge bridge;
        f.ctx.setAccessibilityBridge(&bridge);
        f.ctx.setScreenReaderActive(true);
        f.te.setScrollOffset({0, 0});
        f.ctx.update(0);
        f.ctx.render();
        f.ctx.update(0);
        REQUIRE(f.y() == 0);
        wb::AccessArgs sel;
        sel.selectionStart = static_cast<int>(f.te.text().size());
        sel.selectionEnd = sel.selectionStart;
        REQUIRE(f.ctx.requestAccessibilityAction({f.te.serial(), 0}, wb::AccessAction::SetSelection, sel));
        f.ctx.update(0);
        CHECK_FALSE(f.te.scrollAnimating());
        CHECK(f.y() == bottom);
        f.ctx.setAccessibilityBridge(nullptr);
    }
}

TEST_CASE("smooth scrolling off keeps reveals instant") {
    SUBCASE("scrollToIndex") {
        ListFixture f;
        f.list.scrollToIndex(500);
        f.ctx.update(0);
        CHECK_FALSE(f.list.scrollAnimating());
        CHECK(f.y() == 501 * 20 - 200);
    }
    SUBCASE("keys") {
        Fixture f;
        f.sa.setKeyboardScroll(wb::KeyboardScroll::Always);
        f.sa.focus();
        sendKey(f.ctx, f.win, Key::End);
        CHECK_FALSE(f.sa.scrollAnimating());
        CHECK(f.y() == 4800);
    }
    SUBCASE("scrollIntoView and scrollToChild") {
        Fixture f;
        f.buttons[40]->scrollIntoView();
        CHECK_FALSE(f.sa.scrollAnimating());
        CHECK(f.y() == 41 * 40 - 200);
        f.sa.scrollToChild(*f.buttons[0]);
        f.ctx.update(0);
        CHECK_FALSE(f.sa.scrollAnimating());
        CHECK(f.y() == 0);
    }
    SUBCASE("revealPosition") {
        EditFixture f;
        f.te.revealPosition({200, 0}, wb::RevealAlign::Start);
        f.ctx.update(0);
        CHECK_FALSE(f.te.scrollAnimating());
        CHECK(f.y() > 0);
    }
    SUBCASE("smooth on under reduced motion") {
        ListFixture f;
        f.list.setSmoothScrolling(true);
        f.ctx.setReducedMotionOverride(true);
        f.list.scrollToIndex(500);
        f.ctx.update(0);
        CHECK_FALSE(f.list.scrollAnimating());
        CHECK(f.y() == 501 * 20 - 200);
    }
}

TEST_CASE("scrollTo under a frozen subtree") {
    Fixture f;
    f.col.setTimeScale(0);
    f.sa.scrollTo({0, 1000}, wb::ScrollAnimation{});
    for (int i = 0; i < 3; ++i) f.ctx.update(0.1);
    CHECK(f.y() == 0);
    CHECK(f.sa.scrollAnimating());
    CHECK_FALSE(f.ctx.timeUntilNextTimer());  // frozen: nothing keeps the app awake
    f.col.setTimeScale(1);
    f.ctx.update(0.125);
    CHECK(near(f.y(), 1000 * outCubic(0.5f)));
    SUBCASE("a half scale takes twice as long") {
        f.col.setTimeScale(0.5f);
        f.ctx.update(0.125);
        CHECK(near(f.y(), 1000 * outCubic(0.75f)));
        f.ctx.update(0.125);
        CHECK(f.y() == 1000);
    }
}

TEST_CASE("hiding or removing the area ends its animation") {
    SUBCASE("hidden: it lands on the target and stops ticking") {
        Fixture f;
        f.sa.scrollTo({0, 1000}, wb::ScrollAnimation{});
        f.ctx.update(0.05);
        f.sa.setVisible(false);
        f.ctx.update(0.01);
        CHECK_FALSE(f.sa.scrollAnimating());
        CHECK_FALSE(f.sa.isTicking());
        CHECK(f.y() == 1000);
    }
    SUBCASE("removed mid-animation") {
        Fixture f;
        f.sa.scrollTo({0, 1000}, wb::ScrollAnimation{});
        f.ctx.update(0.05);
        f.sa.remove();
        f.ctx.update(0.05);
        f.ctx.update(0.5);
        CHECK_FALSE(f.ctx.timeUntilNextTimer());
    }
}

TEST_CASE("scrollTo before the first layout is instant") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& sa = win.root().add<wb::ScrollArea>();
    sa.add<wb::Widget>().layout().preferred.h = 5000;
    sa.scrollTo({0, 700}, wb::ScrollAnimation{});
    CHECK_FALSE(sa.scrollAnimating());
    ctx.update(0);
    CHECK(sa.scrollOffset().y == 700);
}
