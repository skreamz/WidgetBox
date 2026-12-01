#include <cstddef>
#include <string>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

constexpr wb::Size kPhone{411, 842};

// A phone-sized form of twelve labelled fields, the last one focused, following the system
// appearance and text size. `scrolled`: the rows are in a ScrollArea (the avoidance scrolls);
// otherwise they are placed on a Canvas (the avoidance lifts the content).
//
// Box layout (Row, Column, ScrollArea) builds a scratch vector in each layout pass, so only the
// Canvas form can claim that a keyboard change, which lays out again, allocates nothing; the
// ScrollArea form is measured in the steady state, where nothing lays out.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::TextField* field = nullptr;

    explicit Fixture(bool scrolled) : win(ctx.createWindow({.size = kPhone})) {
        ctx.setTextScaleSettings({.followSystem = true});
        ctx.followSystemAppearance();
        ctx.setSystemAppearance(wb::Appearance::Light);
        ctx.setSystemTextScale(1.3f);
        if (scrolled) {
            auto& col = win.root().add<wb::ScrollArea>().add<wb::Column>();
            for (int i = 0; i < 12; ++i) {
                auto& row = col.add<wb::Row>();
                row.layout().preferred = wb::Size{0, 80};
                auto& label = row.add<wb::Label>("Property number " + std::to_string(i + 1));
                label.layout().preferred = wb::Size{140, 0};
                auto& f = row.add<wb::TextField>();
                f.layout().stretch = 1;
                f.setText("value " + std::to_string(i + 1));
                field = &f;
            }
        } else {
            auto& canvas = win.root().add<wb::Canvas>();
            for (int i = 0; i < 12; ++i) {
                const float y = 20 + 66.f * static_cast<float>(i);
                auto& label = canvas.add<wb::Label>("Property number " + std::to_string(i + 1));
                label.layout().offsets = {8, y, 150, y + 40};
                auto& f = canvas.add<wb::TextField>();
                f.layout().offsets = {160, y, 400, y + 40};
                f.setText("value " + std::to_string(i + 1));
                field = &f;
            }
        }
        ctx.update(0);
        field->focus();
        ctx.update(0);
    }

    void frames(int n) {
        for (int i = 0; i < n; ++i) {
            ctx.update(1.0 / 60);
            ctx.paintWindow(win);
        }
    }
    void keyboard(float height) { win.setKeyboardRect(wb::Rect{0, kPhone.h - height, kPhone.w, height}); }
};

}  // namespace

TEST_CASE("a steady frame with the keyboard up, a ScrollArea form and the settings followed allocates nothing") {
    Fixture f(true);
    f.keyboard(400);
    f.frames(30);  // avoided, laid out, the theme and the text rastered
    REQUIRE(f.win.keyboardLift() > 0);
    const std::size_t before = wb::test::allocations();
    f.frames(120);
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
}

TEST_CASE("a steady frame with the keyboard up, the content lifted and the settings followed allocates nothing") {
    Fixture f(false);
    f.keyboard(400);
    f.frames(30);
    REQUIRE(f.win.keyboardLift() > 0);
    const std::size_t before = wb::test::allocations();
    f.frames(120);
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
}

TEST_CASE("an appearance flip and a keyboard height change allocate nothing after their first") {
    Fixture f(false);
    CHECK(f.ctx.fontFactor() == doctest::Approx(1.3f));
    const wb::Theme* light = &f.ctx.theme();
    auto script = [&] {
        f.keyboard(260);
        f.frames(10);
        f.ctx.setSystemAppearance(wb::Appearance::Dark);
        f.frames(30);  // the 0.25 s theme transition and after
        CHECK(&f.ctx.theme() != light);  // the flip took effect
        f.keyboard(400);
        f.frames(10);
        f.ctx.setSystemAppearance(wb::Appearance::Light);
        f.frames(30);
        f.keyboard(260);
        f.frames(10);
    };
    script();  // warm up with the whole script: the first occurrence of everything (MSVC vectors grow 1.5x)
    const std::size_t before = wb::test::allocations();
    script();
    script();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(f.win.keyboardLift() > 0);
}
