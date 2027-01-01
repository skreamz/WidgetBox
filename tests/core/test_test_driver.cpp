// TestDriver (widgetbox/test_driver.hpp): the mouse, the keyboard and time, against real widgets.
// The header comes first and alone, so it must stand on its own.
#include "widgetbox/test_driver.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "widgetbox/animation.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/transform.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_screen.hpp"

namespace {

using wb::Rect;
using wb::TestDriver;
using wb::TestDriverError;
using wb::TestTarget;
using wb::Vec2;

void place(wb::Widget& w, Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

// A 400 x 300 window (platform units) filled by a Canvas, and its driver. Off Apple keyboards unless a test says so.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    TestDriver ui;

    explicit Fixture(float userScale = 1)
        : win(ctx.createWindow({.size = {400, 300}})), canvas(win.root().add<wb::Canvas>()), ui(win) {
        ctx.setAppleModifiers(false);
        ctx.setUserScale(userScale);
        ctx.update(0);
    }
    // A Button that counts its clicks.
    wb::Button& button(std::string text, Rect r, int& clicks) {
        auto& b = canvas.add<wb::Button>(std::move(text));
        place(b, r);
        b.onClick([&clicks] { ++clicks; });
        return b;
    }
};

// What the call threw, or "" when it threw nothing.
std::string errorOf(const std::function<void()>& call) {
    try {
        call();
    } catch (const TestDriverError& e) {
        return e.what();
    }
    return {};
}

// Records the pointer and text events it gets.
struct Recorder : wb::Widget {
    std::vector<wb::PointerEvent> pointers;
    std::vector<std::string> texts;
    std::vector<wb::Key> keys;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (const auto* p = std::get_if<wb::PointerEvent>(&e)) pointers.push_back(*p);
        else if (const auto* t = std::get_if<wb::TextInputEvent>(&e)) texts.push_back(t->utf8);
        else if (const auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down) keys.push_back(k->key);
        return true;
    }
};

// A 200 x 150 ScrollArea with `count` Buttons 40 high.
struct Scrolled : Fixture {
    wb::ScrollArea& area;
    std::vector<wb::Button*> buttons;
    std::vector<int> clicks;

    explicit Scrolled(int count = 40, float userScale = 1)
        : Fixture(userScale), area(canvas.add<wb::ScrollArea>()), clicks(static_cast<std::size_t>(count)) {
        place(area, {0, 0, 200, 150});
        for (int i = 0; i < count; ++i) {
            auto& b = area.add<wb::Button>("b" + std::to_string(i));
            b.layout().preferred.h = 40;
            b.onClick([this, i] { ++clicks[static_cast<std::size_t>(i)]; });
            buttons.push_back(&b);
        }
        ctx.update(0);
    }
};

// Slides from 200 units to the right to its place over `seconds`.
wb::Animation slideIn(float seconds, int repeat = 0) {
    wb::Animation a;
    a.tracks.push_back({.property = wb::AnimProperty::TranslateX,
                        .duration = seconds,
                        .keys = {wb::AnimationKey{.at = 0, .value = 200}, wb::AnimationKey{.at = 1, .value = 0}}});
    a.repeat = repeat;
    return a;
}

// A handle whose drag moves `moves` along.
struct Grip : Recorder {
    wb::Widget* moves = nullptr;
    bool handleEvent(const wb::Event& e) override {
        if (const auto* p = std::get_if<wb::PointerEvent>(&e);
            p && moves && p->action == wb::PointerAction::Move && pressed) {
            const Vec2 d = p->pos - start;
            place(*moves, {was.x + d.x, was.y + d.y, was.w, was.h});
        } else if (p) {
            pressed = p->action == wb::PointerAction::Down;
            start = p->pos;
            if (moves) was = moves->bounds();
        }
        return Recorder::handleEvent(e);
    }
    bool pressed = false;
    Vec2 start{};
    Rect was{};
};

// A widget whose drags carry a text, and one that counts what is dropped on it.
void dragsText(wb::Widget& w) {
    w.setDragSource([](wb::DragData& d, wb::DragOptions&) {
        d.setText(std::string(wb::kTextFormat), "chip");
        return true;
    });
}
void countsDrops(wb::Widget& w, int& drops) {
    w.setDropHandler({.over = [](const wb::DragEvent&) { return wb::DropAction::Copy; },
                      .drop = [&drops](const wb::DragEvent&, wb::DropAction) {
                          ++drops;
                          return true;
                      }});
}

bool hovered(const wb::Widget& w) { return w.state().has(wb::WidgetState::Hovered); }
bool pressed(const wb::Widget& w) { return w.state().has(wb::WidgetState::Pressed); }

constexpr float kZooms[] = {1.f, 1.5f, 0.75f};

}  // namespace

TEST_CASE("test driver clicks a button") {
    for (const float zoom : kZooms) {
        CAPTURE(zoom);
        Fixture f(zoom);
        int clicks = 0, others = 0;
        auto& b = f.button("Save", {150, 120, 90, 30}, clicks);
        f.button("Other", {20, 20, 60, 30}, others);

        SUBCASE("in place") {
            f.ui.click(b);
            CHECK(clicks == 1);
            CHECK(others == 0);
            CHECK(hovered(b));
            CHECK_FALSE(pressed(b));
            CHECK(b.hasFocus());
            CHECK_FALSE(f.win.focusVisible());
            CHECK(f.ctx.time() == 0);
        }
        SUBCASE("by a point and by an area") {
            f.ctx.update(0);
            f.ui.click(b.bounds().center());
            f.ui.click(b.bounds());
            CHECK(clicks == 2);
        }
        SUBCASE("rotated and scaled") {
            b.setRenderTransform({.translate = {-40, 30}, .scale = {0.5f, 0.8f}, .rotate = 60});
            f.ui.click(b);
            CHECK(clicks == 1);
            CHECK(f.ctx.time() == 0);
        }
        SUBCASE("in a popup") {
            auto& p = f.win.overlay().add<wb::Popup>();
            int inside = 0;
            auto& ok = p.add<wb::Button>("OK");
            ok.onClick([&] { ++inside; });
            f.ctx.update(0);
            p.open(b);
            f.ui.click(ok);
            CHECK(inside == 1);
            CHECK(p.isOpen());
        }
    }
}

TEST_CASE("test driver clicks the part of a widget that shows") {
    SUBCASE("a rotated one at the window's edge") {
        // Its corners reach into the window, while the centre of the box around that part is outside the button.
        for (const float degrees : {45.f, -45.f, 135.f}) {
            CAPTURE(degrees);
            Fixture f;
            int clicks = 0;
            auto& b = f.button("Ribbon", {-120, 100, 200, 40}, clicks);
            b.setRenderTransform({.rotate = degrees});
            f.ui.click(b);
            CHECK(clicks == 1);
            CHECK(f.ctx.time() == 0);
        }
    }
    SUBCASE("a rotated one at the corner of a clip") {
        Fixture f;
        auto& area = f.canvas.add<wb::ScrollArea>();
        place(area, {100, 20, 150, 250});
        auto& inside = area.add<wb::Canvas>();
        inside.layout().preferred.h = 250;
        int clicks = 0;
        auto& b = inside.add<wb::Button>("Ribbon");
        place(b, {-120, 100, 200, 40});
        b.setRenderTransform({.rotate = 45});
        b.onClick([&] { ++clicks; });
        f.ctx.update(0);
        REQUIRE_FALSE(b.visibleAt(b.mapToWindow(b.visibleBounds().center())));
        f.ui.click(b);
        CHECK(clicks == 1);
    }
    SUBCASE("a rotated one that only its box brings into the window") {
        Fixture f;
        int clicks = 0;
        auto& b = f.button("Ribbon", {-150, -90, 200, 40}, clicks);
        b.setRenderTransform({.rotate = -45});
        CHECK(errorOf([&] { f.ui.click(b); }) == "Ribbon is out of view, and scrolling does not bring it in");
        CHECK(clicks == 0);
    }
    Fixture f;
    int clicks = 0;
    auto& clip = f.canvas.add<wb::ScrollArea>();
    place(clip, {0, 0, 100, 60});
    auto& tall = clip.add<wb::Button>("Tall");
    tall.layout().preferred.w = 80;
    tall.layout().preferred.h = 600;
    tall.onClick([&] { ++clicks; });
    f.ui.click(tall);  // its own centre is out of the clip
    CHECK(clicks == 1);
}

TEST_CASE("test driver clicks through a label to its button") {
    Fixture f;
    auto& r = f.canvas.add<wb::Button>("");
    place(r, {10, 10, 120, 40});
    int clicks = 0;
    r.onClick([&] { ++clicks; });
    auto& l = r.add<wb::Label>("Name");
    l.setHitTestVisible(false);
    f.ctx.update(0);
    l.arrange({20, 15, 60, 20});  // a Button lays out no children of its own
    f.ui.click(l);
    CHECK(clicks == 1);
}

TEST_CASE("test driver click count and buttons") {
    Fixture f;
    auto& field = f.canvas.add<wb::TextField>();
    place(field, {20, 20, 200, 30});
    field.setText("incomprehensibilities");

    SUBCASE("two clicks are not a double click") {
        f.ui.click(field);
        f.ui.click(field);
        CHECK(field.hasFocus());
        CHECK(field.selectedText().empty());
        CHECK(f.ctx.time() == 0);
    }
    SUBCASE("nor in a TextEdit") {
        auto& edit = f.canvas.add<wb::TextEdit>();
        place(edit, {20, 100, 200, 80});
        edit.setText("incomprehensibilities");
        f.ctx.update(0);
        const Rect r = edit.bounds();
        const Vec2 word{r.x + 60, r.y + 12};
        f.ui.click(word);
        f.ui.click(word);
        CHECK(edit.hasFocus());
        CHECK(edit.selectedText().empty());
        f.ui.doubleClick(word);
        CHECK(edit.selectedText() == "incomprehensibilities");
    }
    SUBCASE("a double click selects the word") {
        f.ui.doubleClick(field);
        CHECK(field.selectedText() == "incomprehensibilities");
    }
    SUBCASE("a double click after a click counts from one") {
        auto& r = f.canvas.add<Recorder>();
        place(r, {20, 100, 100, 50});
        f.ui.click(r);
        f.ui.doubleClick(r);
        std::vector<int> counts;
        for (const auto& e : r.pointers)
            if (e.action == wb::PointerAction::Down) counts.push_back(e.clicks);
        CHECK(counts == std::vector<int>{1, 1, 2});
    }
    SUBCASE("a right click opens the context menu") {
        auto& menu = f.win.overlay().add<wb::Menu>();
        int chosen = 0;
        auto& item = menu.addAction("Rename", [&] { ++chosen; });
        auto& b = f.canvas.add<wb::Button>("File");
        place(b, {20, 100, 100, 30});
        b.setContextMenu(&menu);
        f.ui.rightClick(b);
        REQUIRE(menu.isOpen());
        f.ui.click(item);
        CHECK(chosen == 1);
        CHECK_FALSE(menu.isOpen());
    }
    SUBCASE("a click outside an open menu only closes it") {
        auto& menu = f.win.overlay().add<wb::Menu>();
        int chosen = 0, clicks = 0;
        menu.addAction("Rename", [&] { ++chosen; });
        auto& file = f.canvas.add<wb::Button>("File");
        place(file, {20, 100, 60, 30});
        file.setContextMenu(&menu);
        auto& b = f.button("Save", {300, 20, 80, 30}, clicks);
        f.ui.rightClick(file);
        REQUIRE(menu.isOpen());
        f.ui.click(b);
        CHECK_FALSE(menu.isOpen());
        CHECK(clicks == 0);
        CHECK(chosen == 0);
        f.ui.click(b);
        CHECK(clicks == 1);
    }
    SUBCASE("the primary modifier") {
        auto& r = f.canvas.add<Recorder>();
        place(r, {20, 100, 100, 50});
        for (const bool apple : {false, true}) {
            f.ctx.setAppleModifiers(apple);
            r.pointers.clear();
            f.ui.click(r, {.mods = {.shift = true, .primary = true}});
            REQUIRE(r.pointers.size() == 3);
            for (const auto& e : r.pointers) {
                CHECK(e.mods.shift);
                CHECK(e.mods.primary);
                CHECK(e.mods.ctrl == !apple);
                CHECK(e.mods.super == apple);
            }
        }
    }
}

TEST_CASE("test driver scrolls to its target") {
    for (const bool smooth : {false, true})
        for (const float zoom : kZooms) {
            CAPTURE(smooth);
            CAPTURE(zoom);
            Scrolled f(40, zoom);
            f.area.setSmoothScrolling(smooth);
            f.ui.click(*f.buttons[26]);
            for (std::size_t i = 0; i < f.clicks.size(); ++i) CHECK(f.clicks[i] == (i == 26 ? 1 : 0));
            CHECK_FALSE(f.area.scrollAnimating());
            CHECK(f.area.scrollOffset().y > 600);
            CHECK((f.ctx.time() > 0) == smooth);
        }
}

TEST_CASE("test driver waits for a moving target") {
    Fixture f;
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::StylePatch patch;
    patch.onAppear = std::make_shared<const wb::Animation>(slideIn(0.3f));
    theme->rule({"Dialog"}, patch);
    f.ctx.setTheme(theme);

    SUBCASE("a dialog sliding in") {
        auto& d = f.win.overlay().add<wb::Dialog>("Delete");
        auto& ok = d.addButton("OK", wb::Dialog::Accepted);
        std::optional<int> result;
        d.onFinished([&](int r) { result = r; });
        d.open();
        f.ui.click(ok);
        CHECK(result == wb::Dialog::Accepted);
        CHECK(f.ctx.time() >= 0.29);
        CHECK(f.ctx.time() < 0.5);
    }
    SUBCASE("a delayed animation is not waited for") {
        int clicks = 0;
        auto& b = f.button("Later", {20, 20, 80, 30}, clicks);
        auto a = slideIn(0.3f);
        a.delay = 5;
        a.tracks[0].keys[0].value = 0;
        f.ctx.animator().start(b, std::make_shared<const wb::Animation>(a));
        f.ui.click(b);
        CHECK(clicks == 1);
        CHECK(f.ctx.time() == 0);
    }
    SUBCASE("an endless fade is not waited for") {
        int clicks = 0;
        auto& b = f.button("Glow", {20, 20, 80, 30}, clicks);
        wb::animate(b).fade(0.5f, 1).duration(0.4f).repeat(-1).start();
        f.ui.click(b);
        CHECK(clicks == 1);
        CHECK(f.ctx.time() == 0);
    }
    SUBCASE("pushed by a neighbour that grows") {
        auto& col = f.canvas.add<wb::Column>();
        place(col, {0, 0, 200, 300});
        auto& top = col.add<wb::Panel>();
        top.layout().preferred.h = 0;
        top.setAnimatableProperty(
            "height", [&](float h) { top.layout().preferred.h = h; }, [&] { return top.bounds().h; });
        auto& b = col.add<wb::Button>("Below");
        int clicks = 0;
        b.onClick([&] { ++clicks; });
        f.ctx.update(0);
        const float before = b.bounds().y;
        wb::animate(top).property("height", 0, 120).duration(0.2f).start();
        f.ui.click(b);
        CHECK(clicks == 1);
        CHECK(b.bounds().y == doctest::Approx(before + 120));
        CHECK(f.ctx.time() >= 0.19);
    }
    SUBCASE("moved by a tick") {
        int clicks = 0;
        auto& b = f.button("Lift", {20, 20, 80, 30}, clicks);
        float x = 0;
        b.onTick([&](float dt) {
            x = std::min(x + dt * 400, 100.f);
            b.setRenderTransform({.translate = {x, 0}});
            return x < 100;
        });
        f.ui.click(b);
        CHECK(clicks == 1);
        CHECK(x == 100);
    }
    SUBCASE("one that never stops") {
        int clicks = 0;
        auto& b = f.button("Comet", {20, 20, 80, 30}, clicks);
        f.ctx.animator().start(b, std::make_shared<const wb::Animation>(slideIn(0.7f, -1)));
        f.ui.click(b);  // where it is after 2 s
        CHECK(clicks == 1);
        CHECK(f.ctx.time() == doctest::Approx(2));
        auto& over = f.canvas.add<wb::Panel>();
        place(over, {0, 0, 400, 300});
        CHECK(errorOf([&] { f.ui.click(b); }) == "Comet is covered by Panel");
        CHECK(clicks == 1);
    }
    SUBCASE("one that pulses for ever") {
        int clicks = 0;
        auto& b = f.button("Play", {100, 100, 80, 30}, clicks);
        wb::animate(b).scale(1, 1.2f).duration(0.35f).repeat(-1).yoyo().start();
        f.ui.click(b);
        CHECK(clicks == 1);
        CHECK(f.ctx.time() == doctest::Approx(2));
    }
    SUBCASE("one that pulses below the fold of a smooth ScrollArea") {
        Scrolled s;
        s.area.setSmoothScrolling(true);
        wb::animate(*s.buttons[26]).scale(1, 1.1f).duration(0.35f).repeat(-1).yoyo().start();
        s.ui.click(*s.buttons[26]);
        CHECK(s.clicks[26] == 1);
        CHECK_FALSE(s.area.scrollAnimating());
    }
}

TEST_CASE("test driver drags") {
    SUBCASE("a slider's thumb") {
        for (const float zoom : kZooms) {
            CAPTURE(zoom);
            Fixture f(zoom);
            auto& s = f.canvas.add<wb::Slider>(0.f, 100.f, 0.f);
            place(s, {20, 40, 200, 24});
            f.ctx.update(0);
            const Rect r = s.bounds();
            f.ui.drag(Vec2{r.x + 8, r.center().y}, s);
            CHECK(s.value() == doctest::Approx(50).epsilon(0.05));
            CHECK_FALSE(pressed(s));
            CHECK(f.ctx.time() == 0);
        }
    }
    SUBCASE("an item in a list") {
        Fixture f;
        auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>{"a", "b", "c", "d", "e"});
        auto& list = f.canvas.add<wb::ListView>();
        place(list, {0, 0, 200, 200});
        list.setModel(model).setRowHeight(20).setDragEnabled(true).setDropEnabled(true);
        list.onDropped([&](const wb::DragEvent& e, const wb::DropPosition& p, wb::DropAction) {
            const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
            REQUIRE(items);
            model->moveRows(items->keys, p.index);
        });
        f.ctx.update(0);
        const Rect last = list.itemRect(4);
        f.ui.drag(list.itemRect(0), Vec2{last.center().x, last.y + last.h - 2});
        CHECK(model->at(0) == "b");
        CHECK(model->at(4) == "a");
        CHECK_FALSE(f.ctx.dragActive());
    }
    SUBCASE("held half way") {
        Fixture f;
        auto& s = f.canvas.add<wb::Slider>(0.f, 100.f, 0.f);
        place(s, {20, 40, 200, 24});
        f.ctx.update(0);
        const float y = s.bounds().center().y;
        f.ui.press(Vec2{28, y});
        f.ui.moveTo(s);
        CHECK(pressed(s));
        CHECK(s.value() == doctest::Approx(50).epsilon(0.05));
        f.ui.moveTo(Vec2{390, y});
        CHECK(s.value() == 100);
        CHECK(pressed(s));
        f.ui.release();
        CHECK_FALSE(pressed(s));
        f.ui.moveTo(s);
        CHECK(s.value() == 100);
    }
    SUBCASE("between two widgets below the fold") {
        for (const bool smooth : {false, true}) {
            CAPTURE(smooth);
            Scrolled f;
            f.area.setSmoothScrolling(smooth);
            int drops = 0;
            f.buttons[30]->setDragSource([](wb::DragData& d, wb::DragOptions&) {
                d.setText(std::string(wb::kTextFormat), "thirty");
                return true;
            });
            f.buttons[32]->setDropHandler({.over = [](const wb::DragEvent&) { return wb::DropAction::Copy; },
                                           .drop = [&](const wb::DragEvent&, wb::DropAction) {
                                               ++drops;
                                               return true;
                                           }});
            f.ui.drag(*f.buttons[30], *f.buttons[32]);
            CHECK(drops == 1);
        }
    }
    SUBCASE("ends that cannot both show") {
        Scrolled f;
        CHECK(errorOf([&] { f.ui.drag(*f.buttons[0], *f.buttons[30]); }) ==
              "b30 does not show at the same time as b0, so nothing can be dragged between them");
        CHECK_FALSE(pressed(*f.buttons[0]));
        CHECK(f.clicks[0] == 0);
    }
    SUBCASE("to a disabled widget") {
        Fixture f;
        auto& from = f.canvas.add<Recorder>();
        place(from, {20, 20, 60, 30});
        auto& to = f.canvas.add<wb::Button>("Off");
        place(to, {120, 100, 60, 30});
        to.setEnabled(false);
        f.ui.drag(from, to, {.steps = 4});
        REQUIRE(from.pointers.size() == 7);  // a move, the press, 4 moves, the release
        CHECK(from.pointers.back().action == wb::PointerAction::Up);
        CHECK(from.pointers.back().pos.x == doctest::Approx(150));
        CHECK(from.pointers.back().pos.y == doctest::Approx(115));
    }
    SUBCASE("to a widget under what is dragged") {
        // A floating window over its target: its other parts cover the target, and go with the drag.
        Fixture f;
        auto& to = f.canvas.add<wb::Button>("Dock");
        place(to, {60, 80, 60, 30});
        auto& floating = f.canvas.add<wb::Panel>();
        place(floating, {20, 20, 200, 150});
        auto& inside = floating.add<wb::Canvas>();
        auto& bar = inside.add<Grip>();
        bar.moves = &floating;
        place(bar, {0, 0, 100, 20});
        f.ctx.update(0);
        REQUIRE(f.win.widgetAt({90, 95}) != &to);
        const Vec2 grip = bar.bounds().center();
        f.ui.drag(bar, to);
        REQUIRE_FALSE(bar.pointers.empty());
        CHECK(bar.pointers.back().action == wb::PointerAction::Up);
        CHECK(bar.pointers.back().pos.x == doctest::Approx(90));
        CHECK(bar.pointers.back().pos.y == doctest::Approx(95));
        CHECK(floating.bounds().x == doctest::Approx(20 + 90 - grip.x));  // it went along, and still covers the target
        CHECK(f.win.widgetAt({90, 95}) != &to);
    }
    SUBCASE("to a widget under what holds the dragged one and stays") {
        // A palette over the bin: a drop there lands on the palette.
        Fixture f;
        int binned = 0, returned = 0;
        auto& to = f.canvas.add<wb::Button>("Bin");
        place(to, {60, 80, 60, 30});
        countsDrops(to, binned);
        auto& palette = f.canvas.add<wb::Panel>();
        palette.setAccessibleName("Palette");
        place(palette, {20, 20, 200, 150});
        countsDrops(palette, returned);
        auto& chip = palette.add<wb::Canvas>().add<Recorder>();
        place(chip, {0, 0, 60, 20});
        dragsText(chip);
        f.ctx.update(0);
        const std::string error = errorOf([&] { f.ui.drag(chip, to); });
        CHECK(error.starts_with("Bin is covered by "));
        CHECK(binned == 0);
        CHECK(returned == 0);
        CHECK_FALSE(f.ctx.dragActive());
        f.ui.click(chip);  // no button stayed down
        // Out of the palette's way it lands.
        place(to, {300, 80, 60, 30});
        f.ui.drag(chip, to);
        CHECK(binned == 1);
        CHECK(returned == 0);
    }
    SUBCASE("to a widget under what holds the dragged one and only changes size") {
        // The palette makes room as the drag starts and still lies over the bin, whichever edge moves.
        for (const Rect smaller : {Rect{20, 20, 200, 140}, Rect{20, 30, 200, 140}, Rect{25, 25, 190, 140}}) {
            CAPTURE(smaller.x);
            CAPTURE(smaller.y);
            Fixture f;
            int binned = 0, returned = 0;
            auto& to = f.canvas.add<wb::Button>("Bin");
            place(to, {60, 80, 60, 30});
            countsDrops(to, binned);
            auto& palette = f.canvas.add<wb::Panel>();
            place(palette, {20, 20, 200, 150});
            countsDrops(palette, returned);
            auto& chip = palette.add<wb::Canvas>().add<Recorder>();
            place(chip, {0, 0, 60, 20});
            chip.setDragSource([&](wb::DragData& d, wb::DragOptions&) {
                d.setText(std::string(wb::kTextFormat), "chip");
                place(palette, smaller);
                return true;
            });
            f.ctx.update(0);
            CHECK(errorOf([&] { f.ui.drag(chip, to); }).starts_with("Bin is covered by "));
            CHECK(palette.bounds() == smaller);
            CHECK(binned == 0);
            CHECK(returned == 0);
            CHECK_FALSE(f.ctx.dragActive());
        }
    }
    SUBCASE("to a widget under a panel that a grip resizes") {
        // No drag and drop runs: the panel stays where it is, so it still covers the target.
        Fixture f;
        auto& to = f.canvas.add<wb::Button>("Bin");
        place(to, {60, 80, 60, 30});
        auto& panel = f.canvas.add<wb::Panel>();
        place(panel, {20, 20, 200, 150});
        struct Shrinks : Recorder {
            wb::Widget* panel = nullptr;
            bool handleEvent(const wb::Event& e) override {
                if (const auto* p = std::get_if<wb::PointerEvent>(&e);
                    p && p->action == wb::PointerAction::Move && holdsCapture(*p))
                    place(*panel, {20, 20, 200, 140});
                return Recorder::handleEvent(e);
            }
        };
        auto& grip = panel.add<wb::Canvas>().add<Shrinks>();
        place(grip, {0, 0, 60, 20});
        grip.panel = &panel;
        f.ctx.update(0);
        CHECK(errorOf([&] { f.ui.drag(grip, to); }).starts_with("Bin is covered by "));
        CHECK(panel.bounds().h == 140);
        CHECK(grip.pointers.back().action == wb::PointerAction::Cancel);
    }
    SUBCASE("a dock frame by its tab strip to a button under it") {
        wb::Context ctx;
        auto& win = ctx.createWindow({.size = {1000, 700}});
        auto& space = win.root().add<wb::DockSpace>();
        auto& to = space.addPanel("scene", "Scene").add<wb::Canvas>().add<wb::Button>("Deploy");
        place(to, {350, 250, 80, 30});
        auto& console = space.addPanel("console", "Console", {"scene", wb::DockSide::Bottom, 0.3f});
        ctx.update(0);
        REQUIRE(space.floatPanel(console, {300, 200, 320, 240}));
        ctx.update(0);
        REQUIRE(space.frames().size() == 1);
        const wb::DockFrame& frame = *space.frames()[0];
        const Vec2 target = to.bounds().center();
        REQUIRE(frame.bounds().contains(target));
        const auto* stack = dynamic_cast<const wb::DockStack*>(console.parent());
        REQUIRE(stack != nullptr);
        const Rect strip = stack->bar().stripRect();
        const Vec2 grip{strip.x + strip.w - 10, strip.y + strip.h * 0.5f};
        const Rect was = frame.bounds();
        TestDriver ui(win);
        ui.drag(grip, to);
        CHECK(frame.bounds().x == doctest::Approx(was.x + target.x - grip.x));
        CHECK(frame.bounds().y == doctest::Approx(was.y + target.y - grip.y));
    }
    SUBCASE("to a widget that something covers during the drag") {
        // A preview shown over the target once the drag moves is part of the drag.
        Fixture f;
        auto& to = f.canvas.add<wb::Button>("Dock");
        place(to, {260, 80, 60, 30});
        auto& preview = f.canvas.add<wb::Panel>();
        place(preview, {250, 70, 100, 60});
        preview.setVisible(false);
        struct Shows : Recorder {
            wb::Widget* preview = nullptr;
            bool handleEvent(const wb::Event& e) override {
                if (const auto* p = std::get_if<wb::PointerEvent>(&e); p && p->action == wb::PointerAction::Down)
                    preview->setVisible(true);
                return Recorder::handleEvent(e);
            }
        };
        auto& from = f.canvas.add<Shows>();
        from.preview = &preview;
        place(from, {20, 20, 60, 30});
        f.ui.drag(from, to);
        CHECK(from.pointers.back().action == wb::PointerAction::Up);
        CHECK(f.win.widgetAt({290, 95}) != &to);
    }
    SUBCASE("to a covered widget") {
        Fixture f;
        auto& from = f.canvas.add<Recorder>();
        place(from, {20, 20, 60, 30});
        auto& to = f.canvas.add<wb::Button>("Bin");
        place(to, {120, 100, 60, 30});
        auto& over = f.canvas.add<wb::Button>("Cover");
        place(over, {110, 90, 90, 50});
        CHECK(errorOf([&] { f.ui.drag(from, to); }) == "Bin is covered by Cover");
        CHECK(from.pointers.empty());
    }
}

TEST_CASE("test driver lets go of a drag that fails") {
    Fixture f;
    int clicks = 0;
    auto& b = f.button("Next", {200, 200, 80, 30}, clicks);
    auto& s = f.canvas.add<wb::Slider>(0.f, 100.f, 0.f);
    place(s, {20, 40, 200, 24});
    bool fail = true;
    s.onChange([&](float v) {
        if (fail && v > 25) throw std::runtime_error("handler");
    });
    f.ctx.update(0);
    CHECK_THROWS_WITH_AS(f.ui.drag(Vec2{28, s.bounds().center().y}, s), "handler", std::runtime_error);
    CHECK_FALSE(pressed(s));
    fail = false;
    f.ui.click(b);
    CHECK(clicks == 1);

    // A click whose handler throws, on the press or on the release.
    int calls = 0;
    b.onClick([&] {
        if (++calls == 1) throw std::runtime_error("click");
    });
    CHECK_THROWS_WITH_AS(f.ui.click(b), "click", std::runtime_error);
    CHECK_FALSE(pressed(b));
    f.ui.click(b);
    CHECK(calls == 2);
}

TEST_CASE("test driver wheel and hover") {
    SUBCASE("a notch scrolls as an event does") {
        for (const float zoom : kZooms) {
            CAPTURE(zoom);
            Scrolled f(40, zoom);
            f.ui.wheel(f.area, {0, -1});
            CHECK(f.area.scrollOffset().y == doctest::Approx(wb::ScrollArea::kWheelStep));
            f.ui.wheel(f.area, {0, 1});
            CHECK(f.area.scrollOffset().y == doctest::Approx(0));
        }
    }
    SUBCASE("a notch over a disabled widget scrolls the area around it") {
        Scrolled f(40, 1.f);
        f.buttons[0]->setEnabled(false);
        f.ui.wheel(*f.buttons[0], {0, -1});
        CHECK(f.area.scrollOffset().y == doctest::Approx(wb::ScrollArea::kWheelStep));
    }
    SUBCASE("a tooltip shows") {
        Fixture f;
        int clicks = 0;
        auto& b = f.button("Save", {20, 20, 80, 30}, clicks);
        b.setTooltip("Writes the file");
        f.ui.hover(b);
        CHECK(hovered(b));
        CHECK(f.win.tooltipAnchor() == nullptr);
        f.ui.wait(1);
        CHECK(f.win.tooltipAnchor() == &b);
        CHECK(clicks == 0);
    }
    SUBCASE("a tooltip shows again once the mouse has left and come back") {
        Fixture f;
        int clicks = 0;
        auto& b = f.button("Save", {20, 20, 80, 30}, clicks);
        auto& other = f.button("Open", {20, 60, 80, 30}, clicks);
        b.setTooltip("Writes the file");
        for (const auto& input : std::vector<std::function<void()>>{
                 [&] { f.ui.click(b); }, [&] { f.ui.key(wb::Key::F5); }, [&] { f.ui.wheel(b, {0, -1}); }}) {
            f.ui.hover(other);
            f.ui.hover(b);
            f.ui.wait(1);
            CHECK(f.win.tooltipAnchor() == &b);
            input();
            CHECK(f.win.tooltipAnchor() == nullptr);
            f.ui.hover(b);
            f.ui.wait(1);
            CHECK(f.win.tooltipAnchor() == nullptr);
        }
        f.ui.hover(other);
        f.ui.hover(b);
        f.ui.wait(1);
        CHECK(f.win.tooltipAnchor() == &b);
    }
    SUBCASE("a disabled widget") {
        Fixture f;
        int clicks = 0;
        auto& on = f.button("Save", {20, 20, 80, 30}, clicks);
        auto& off = f.button("Send", {20, 60, 80, 30}, clicks);
        off.setTooltip("Write something first");
        off.setEnabled(false);
        f.ui.hover(on);
        REQUIRE(hovered(on));
        CHECK(errorOf([&] { f.ui.hover(off); }).empty());
        CHECK_FALSE(hovered(on));
        // It is not hovered, but its tooltip shows: it may say why the widget is disabled.
        f.ui.wait(1);
        CHECK_FALSE(hovered(off));
        CHECK(f.win.tooltipAnchor() == &off);
        CHECK(errorOf([&] { f.ui.wheel(off, {0, -1}); }).empty());
        for (const auto& call : std::vector<std::function<void()>>{
                 [&] { f.ui.click(off); }, [&] { f.ui.doubleClick(off); }, [&] { f.ui.rightClick(off); },
                 [&] { f.ui.press(off); }, [&] { f.ui.moveTo(off); }, [&] { f.ui.drag(off, on); }})
            CHECK(errorOf(call) == "Send is disabled");
        CHECK(clicks == 0);
    }
}

TEST_CASE("test driver types") {
    Fixture f;
    SUBCASE("one event for each character") {
        auto& r = f.canvas.add<Recorder>();
        place(r, {0, 0, 50, 50});
        r.focus();
        f.ui.type("a\u00e9\U0001F600");
        CHECK(r.texts == std::vector<std::string>{"a", "\u00e9", "\U0001F600"});
        CHECK(r.keys.empty());
        r.texts.clear();
        f.ui.type("e\u0301x\ny\t");
        CHECK(r.texts == std::vector<std::string>{"e\u0301", "x", "y"});
        CHECK(r.keys == std::vector<wb::Key>{wb::Key::Enter, wb::Key::Tab});
        r.texts.clear();
        r.keys.clear();
        f.ui.type("a\r\nb\rc\n\r\n");
        CHECK(r.texts == std::vector<std::string>{"a", "b", "c"});
        CHECK(r.keys.size() == 4);
        CHECK(r.keys == std::vector<wb::Key>(4, wb::Key::Enter));
    }
    SUBCASE("into fields") {
        auto& a = f.canvas.add<wb::TextField>();
        place(a, {10, 10, 100, 30});
        auto& b = f.canvas.add<wb::TextField>();
        place(b, {10, 50, 100, 30});
        b.setMaxLength(2);
        std::string submitted;
        a.onSubmit([&](const std::string& s) { submitted = s; });
        f.ui.click(a);
        f.ui.type("Ada\n\twxyz");
        CHECK(submitted == "Ada");
        CHECK(a.text() == "Ada");
        CHECK(b.hasFocus());
        CHECK(b.text() == "wx");
        f.ui.key(wb::Key::Backspace);
        CHECK(b.text() == "w");
        f.ui.key(wb::Key::A, {.primary = true});
        CHECK(b.selectedText() == "w");
    }
}

TEST_CASE("test driver shortcuts") {
    Fixture f;
    int saves = 0;
    f.ctx.commands().add("save", "Save", wb::Shortcut::parse("Primary+S")).onTriggered([&] { ++saves; });
    for (const bool apple : {false, true}) {
        f.ctx.setAppleModifiers(apple);
        saves = 0;
        f.ui.shortcut("Primary+S");
        CHECK(saves == 1);
        f.ui.shortcut(apple ? "Cmd+S" : "Ctrl+S");
        CHECK(saves == 2);
        f.ui.shortcut(apple ? "Ctrl+S" : "Super+S");
        f.ui.shortcut("Primary+Shift+S");
        CHECK(saves == 2);
    }
    CHECK(errorOf([&] { f.ui.shortcut("Nope+S"); }).starts_with("\"Nope+S\" is not a shortcut"));
}

TEST_CASE("test driver time") {
    Fixture f;
    int frames = 0;
    double sum = 0;
    const auto count = [&](double dt) {
        ++frames;
        sum += dt;
        f.ctx.update(dt);
    };
    SUBCASE("wait") {
        f.ui.setFrame(count);
        f.ui.wait(0.5);
        CHECK(frames == 30);
        CHECK(f.ctx.time() == doctest::Approx(0.5));
        CHECK(sum == doctest::Approx(0.5));
        frames = 0;
        f.ui.wait(0.05 + 0.001);  // three frames and a bit
        CHECK(frames == 4);
        CHECK(f.ctx.time() == doctest::Approx(0.551));
        frames = 0;
        f.ui.wait(0);
        CHECK(frames == 1);
        CHECK(f.ctx.time() == doctest::Approx(0.551));
    }
    SUBCASE("a timer due at the end of a wait has run") {
        for (const double s : {0.1, 0.3, 0.7, 1.1}) {
            bool fired = false;
            f.ctx.addTimer(s, [&] { fired = true; });
            f.ui.wait(s);
            CHECK(fired);
        }
    }
    SUBCASE("waitUntil") {
        f.ui.setFrame(count);
        f.ui.waitUntil([&] { return frames == 7; });
        CHECK(frames == 7);
        f.ui.waitUntil([] { return true; });
        CHECK(frames == 7);
        CHECK(errorOf([&] { f.ui.waitUntil([] { return false; }); }) == "the condition did not hold within 5 s");
        CHECK(frames == 307);
        CHECK(errorOf([&] { f.ui.waitUntil([] { return false; }, 0.25); }) == "the condition did not hold within 0.25 s");
        CHECK(errorOf([&] { f.ui.waitUntil([] { return false; }, 0.25, "the dialog closing"); }) ==
              "gave up waiting for the dialog closing after 0.25 s");
        CHECK_THROWS_AS(f.ui.waitUntil(nullptr), TestDriverError);
    }
    SUBCASE("setFrame gets the frames of input too") {
        int clicks = 0;
        auto& b = f.button("Go", {10, 10, 60, 30}, clicks);
        f.ui.setFrame(count);
        f.ui.click(b);
        CHECK(clicks == 1);
        CHECK(frames > 0);
        CHECK(sum == 0);
        frames = 0;
        f.ui.setFrame([&](double) { ++frames; });  // forgets the update
        f.ui.click(b.bounds());
        CHECK(clicks == 1);
        CHECK(frames == 3);
        f.ui.setFrame(nullptr);
        f.ui.wait(0);
        CHECK(clicks == 2);
    }
    SUBCASE("a frame function that replaces itself") {
        // It goes on using what it captured, after it is no longer the driver's.
        const auto log = std::make_shared<std::vector<std::string>>();
        f.ui.setFrame([&f, log, name = std::string("the first function, with a long name")](double dt) {
            f.ui.setFrame([&f, log, second = std::string("the second function, with a long name")](double t) {
                f.ui.setFrame(nullptr);
                f.ctx.update(t);
                log->push_back(second);
            });
            f.ctx.update(dt);
            log->push_back(name);
        });
        f.ui.wait(0.05);
        CHECK(*log == std::vector<std::string>{"the first function, with a long name",
                                               "the second function, with a long name"});
        CHECK(f.ctx.time() == doctest::Approx(0.05));
    }
    SUBCASE("a frame function keeps its own state") {
        std::vector<int> seen;
        f.ui.setFrame([&, n = 0](double dt) mutable {
            seen.push_back(++n);
            f.ctx.update(dt);
        });
        f.ui.wait(0.05);
        CHECK(seen == std::vector<int>{1, 2, 3});
    }
    SUBCASE("a time that is none") {
        for (const double s : {-1.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
            CHECK_THROWS_AS(f.ui.wait(s), TestDriverError);
            CHECK_THROWS_AS(f.ui.waitUntil([] { return true; }, s), TestDriverError);
        }
        CHECK(f.ctx.time() == 0);
    }
}

TEST_CASE("test driver says what is wrong") {
    Fixture f;
    int clicks = 0;
    auto& panel = f.canvas.add<wb::Panel>();
    place(panel, {0, 0, 200, 200});
    panel.setAccessibleName("Settings");
    auto& save = panel.add<wb::Button>("Save");
    save.onClick([&] { ++clicks; });
    f.ctx.update(0);
    const auto clickError = [&](wb::Widget& w) { return errorOf([&] { f.ui.click(w); }); };

    SUBCASE("hidden") {
        save.setVisible(false);
        CHECK(clickError(save) == "Save is hidden");
        save.setVisible(true);
        panel.setVisible(false);
        CHECK(clickError(save) == "Save is hidden, because Settings around it is hidden");
    }
    SUBCASE("disabled") {
        save.setEnabled(false);
        CHECK(clickError(save) == "Save is disabled");
        save.setEnabled(true);
        panel.setEnabled(false);
        CHECK(clickError(save) == "Save is disabled, because Settings around it is disabled");
    }
    SUBCASE("something disabled in the middle of it") {
        auto& row = f.canvas.add<wb::Canvas>();
        row.setTag("row");
        place(row, {220, 20, 100, 40});
        auto& off = row.add<wb::Button>("Off");
        place(off, {0, 0, 100, 40});
        off.setEnabled(false);
        f.ctx.update(0);
        REQUIRE(f.win.widgetAt(row.bounds().center()) == &off);
        const std::string error = "a press on row lands on Off in it, which is disabled";
        CHECK(clickError(row) == error);
        CHECK(errorOf([&] { f.ui.press(row); }) == error);
        CHECK(errorOf([&] { f.ui.drag(row, save); }) == error);
        f.ui.hover(row);
        f.ui.drag(save, row);  // where a drag ends may be disabled
    }
    SUBCASE("no size") {
        auto& w = f.canvas.add<wb::Widget>();
        w.setTag("dot");
        CHECK(clickError(w) == "dot has no size");
    }
    SUBCASE("out of view") {
        auto& far = f.canvas.add<wb::Button>("Far");
        place(far, {900, 900, 50, 30});
        CHECK(clickError(far) == "Far is out of view, and scrolling does not bring it in");
    }
    SUBCASE("covered") {
        auto& over = f.canvas.add<wb::Panel>();
        place(over, {0, 0, 200, 200});
        CHECK(clickError(save) == "Save is covered by Panel");
        over.setTag("shade");
        CHECK(clickError(save) == "Save is covered by shade");
        over.setAccessibleName("Curtain");
        CHECK(clickError(save) == "Save is covered by Curtain");
    }
    SUBCASE("behind a modal") {
        auto& d = f.win.overlay().add<wb::Dialog>("Sure?");
        d.addButton("OK", wb::Dialog::Accepted);
        d.open();
        CHECK(clickError(save) == "Save is behind Sure?, which is modal");
        d.close(wb::Dialog::Rejected);
        panel.setVisible(true);
        auto& form = f.canvas.add<wb::Panel>();
        place(form, {250, 0, 100, 100});
        form.setAccessibleName("Form");
        f.win.pushModal(form);
        CHECK(clickError(save) == "Save is behind Form, which is modal");
        f.win.popModal(form);
        CHECK(clickError(save).empty());
    }
    SUBCASE("a system dialog") {
        auto owner = std::make_shared<int>(0);
        wb::detail::InputBlockHook::block(f.win, owner);
        CHECK(clickError(save) == "Save cannot be reached: a system dialog is open over the window");
        wb::detail::InputBlockHook::release(f.win, owner.get());
    }
    SUBCASE("in another window") {
        auto& other = f.ctx.createWindow({.size = {200, 200}});
        auto& b = other.root().add<wb::Button>("Away");
        CHECK(clickError(b) == "Away is not in this window");
        auto loose = std::make_unique<wb::Button>("Loose");
        CHECK(clickError(*loose) == "Loose is not in this window");
    }
    SUBCASE("covered once the mouse is there") {
        // Hovering opens something over the target: the press never lands on it.
        auto& over = f.canvas.add<wb::Panel>();
        place(over, {0, 0, 200, 200});
        over.setVisible(false);
        save.hoverChanged.connect([&](bool on) {
            if (on) over.setVisible(true);
        });
        CHECK(clickError(save) == "Save is covered by Panel");
        CHECK(clicks == 0);
    }
    SUBCASE("a point that is none") {
        CHECK_THROWS_AS(f.ui.click(Vec2{std::nanf(""), 0}), TestDriverError);
    }
    SUBCASE("typing with nothing focused") {
        CHECK(errorOf([&] { f.ui.type("hi"); }) ==
              "nothing has the keyboard focus, so \"h\" cannot be typed: click a field first");
    }
    SUBCASE("the button's state") {
        CHECK(errorOf([&] { f.ui.release(); }) == "no mouse button is down to release: call press first");
        f.ui.press(save);
        CHECK(pressed(save));
        for (const auto& call : std::vector<std::function<void()>>{[&] { f.ui.press(save); }, [&] { f.ui.click(save); },
                                                                  [&] { f.ui.drag(save, panel); }})
            CHECK(errorOf(call) == "a mouse button is already down: call release first");
        f.ui.release();
        CHECK(clicks == 1);
        CHECK(clickError(save).empty());
    }
    SUBCASE("inside an update") {
        std::string error;
        save.onClick([&] { error = errorOf([&] { f.ui.wait(1); }); });
        f.ui.click(save);
        CHECK(error == "a TestDriver cannot be used from inside an update");
    }
    SUBCASE("a window whose input is not queued") {
        wb::WorldScreen screen(f.ctx, {.size = {100, 100}});
        CHECK_THROWS_AS(TestDriver{screen.window()}, TestDriverError);
        auto& preview = f.ctx.createWindow({.size = {50, 50}, .kind = wb::WindowKind::Preview});
        CHECK_THROWS_AS(TestDriver{preview}, TestDriverError);
    }
}

TEST_CASE("test driver survives destruction") {
    Fixture f;
    SUBCASE("of the button") {
        int clicks = 0;
        auto& b = f.button("Close", {10, 10, 60, 30}, clicks);
        const TestTarget t = b;
        CHECK(t.widget() == &b);
        b.onClick([&] { b.remove(); });
        f.ui.click(t);
        CHECK(clicks == 1);
        CHECK(t.widget() == nullptr);
        CHECK(errorOf([&] { f.ui.click(t); }) == "Close is gone: it was destroyed or removed");
        CHECK(errorOf([&] { f.ui.drag(Vec2{1, 1}, t); }) == "Close is gone: it was destroyed or removed");
    }
    SUBCASE("on the first press of a double click") {
        auto& r = f.canvas.add<wb::Button>("Once");
        place(r, {10, 10, 60, 30});
        const TestTarget t = r;
        r.onClick([&] { r.remove(); });
        f.ui.doubleClick(t);
        CHECK(t.widget() == nullptr);
    }
    SUBCASE("of its dialog") {
        auto& d = f.win.overlay().add<wb::Dialog>("Quit");
        auto& ok = d.addButton("OK", wb::Dialog::Accepted);
        const TestTarget dialog = d, button = ok;
        d.onFinished([&](int) { d.remove(); });
        d.open();
        f.ui.click(button);
        CHECK(dialog.widget() == nullptr);
        CHECK(errorOf([&] { f.ui.click(button); }) == "OK is gone: it was destroyed or removed");
        CHECK(errorOf([&] { f.ui.hover(dialog); }) == "Quit is gone: it was destroyed or removed");
    }
    SUBCASE("of the window") {
        int clicks = 0;
        auto& b = f.button("Exit", {10, 10, 60, 30}, clicks);
        const TestTarget t = b;
        b.onClick([&] { f.ctx.destroyWindow(f.win); });
        f.ui.press(t);
        f.ui.release();
        CHECK(clicks == 1);
        for (const auto& call : std::vector<std::function<void()>>{
                 [&] { f.ui.click(t); }, [&] { f.ui.click(Vec2{5, 5}); }, [&] { f.ui.key(wb::Key::A); },
                 [&] { f.ui.type("a"); }, [&] { f.ui.release(); }, [&] { f.ui.wheel(Vec2{5, 5}, {0, 1}); },
                 [&] { f.ui.send(wb::KeyEvent{wb::Key::A, true}); }, [&] { static_cast<void>(f.ui.tree()); }})
            CHECK(errorOf(call) == "the driven window is gone");
        f.ui.wait(0.1);
        CHECK(f.ctx.time() == doctest::Approx(0.1));
    }
    SUBCASE("of the window by the press") {
        auto& r = f.canvas.add<wb::Button>("Bye");
        place(r, {10, 10, 60, 30});
        r.focused.connect([&] { f.ctx.destroyWindow(f.win); });
        f.ui.click(r);
        CHECK(f.ctx.windows().empty());
    }
}

TEST_CASE("test driver sends events and prints the tree") {
    Fixture f(1.5f);
    auto& r = f.canvas.add<Recorder>();
    place(r, {0, 0, 100, 100});
    f.ctx.update(0);
    f.ui.send(wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, {30, 60}});
    REQUIRE(r.pointers.size() == 1);
    CHECK(r.pointers[0].pos.x == doctest::Approx(20));
    CHECK(r.pointers[0].pos.y == doctest::Approx(40));
    int clicks = 0;
    f.button("Print", {120, 10, 60, 30}, clicks);
    f.ctx.update(0);
    CHECK(f.ui.tree().find("\"Print\"") != std::string::npos);
}
