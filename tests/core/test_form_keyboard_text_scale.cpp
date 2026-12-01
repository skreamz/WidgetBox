// A form of twelve labelled text fields in a ScrollArea (the shape of the editor kit's property
// and dialog forms) under the on-screen keyboard and at large system text (Layer 4c Task 9).
#include <doctest/doctest.h>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "glyph_bounds.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

constexpr wb::Size kPhone{411, 842};
constexpr float kMargin = wb::Window::kKeyboardMargin;

struct Form {
    wb::Context ctx;
    wb::Window& win;
    wb::ScrollArea& scroll;
    std::vector<wb::TextField*> fields;

    Form() : win(ctx.createWindow({.size = kPhone})), scroll(win.root().add<wb::ScrollArea>()) {
        auto& col = scroll.add<wb::Column>();
        col.setSpacing(8);
        for (int i = 0; i < 12; ++i) {
            auto& row = col.add<wb::Row>();
            row.setSpacing(8);
            row.layout().preferred = wb::Size{0, 80};  // tall rows: the form is taller than the window
            auto& label = row.add<wb::Label>("Property number " + std::to_string(i + 1));
            label.layout().preferred = wb::Size{140, 0};
            auto& field = row.add<wb::TextField>();
            field.layout().stretch = 1;
            field.setText("value " + std::to_string(i + 1));
            fields.push_back(&field);
        }
        ctx.update(0);
    }

    wb::Rect keyboard(float h) const { return {0, kPhone.h - h, kPhone.w, h}; }
    wb::Rect inputArea(const wb::TextField& f) const {
        const std::optional<wb::TextInputArea> a = f.textInputArea();
        REQUIRE(a);
        return f.mapRectToWindow(a->rect);
    }
};

}  // namespace

TEST_CASE("a form's focused field is above the keyboard at 0, 260 and 400") {
    for (const std::size_t index : {std::size_t{0}, std::size_t{5}, std::size_t{11}}) {
        Form f;
        wb::TextField& field = *f.fields[index];
        field.focus();
        f.ctx.update(0);
        INFO("field ", index);
        for (const float h : {0.f, 260.f, 400.f}) {
            INFO("keyboard height ", h);
            f.win.setKeyboardRect(h > 0 ? std::optional<wb::Rect>(f.keyboard(h)) : std::nullopt);
            f.ctx.update(0);
            const wb::Rect a = f.inputArea(field);
            CHECK(a.y >= 0);  // never pushed off the top
            if (h == 0) continue;
            const float top = f.keyboard(h).y;
            if (index < 11) {
                // The form is taller than the window: it scrolls the field up, so nothing lifts.
                CHECK(a.y + a.h <= top - kMargin + 0.01f);
                CHECK(f.win.keyboardLift() == 0);
            } else {
                // The last field is at the end of the content, which cannot scroll further: the
                // window lifts, by at most the keyboard's height (the field then sits above it).
                CHECK(a.y + a.h <= top);
                CHECK(f.win.keyboardLift() > 0);
                CHECK(f.win.keyboardLift() <= h);
            }
        }
        f.win.setKeyboardRect(std::nullopt);
        f.ctx.update(0);
        CHECK(f.win.keyboardLift() == 0);
        CHECK(f.scroll.scrollOffset().y == 0);  // the avoidance's scroll is undone
    }
}

TEST_CASE("a field already clear of the keyboard moves nothing") {
    Form f;
    f.fields[0]->focus();
    f.ctx.update(0);
    const wb::Rect before = f.fields[0]->bounds();
    f.win.setKeyboardRect(f.keyboard(400));
    f.ctx.update(0);
    CHECK(f.fields[0]->bounds() == before);
    CHECK(f.scroll.scrollOffset().y == 0);
    CHECK(f.win.keyboardLift() == 0);
}

TEST_CASE("a form at text scale 2 paints no glyph outside its widgets and keeps the field above the keyboard") {
    Form f;
    for (const float s : {1.f, 1.3f, 2.f}) {
        INFO("text scale ", s);
        f.ctx.setTextScaleSettings({.followSystem = true});
        f.ctx.setSystemTextScale(s);
        f.ctx.update(0);
        std::size_t quads = 0;
        CHECK(wb::test::treeGlyphEscapes(f.ctx, f.win, f.scroll, &quads) == 0);
        CHECK(quads > 0);
    }
    wb::TextField& field = *f.fields[6];
    field.focus();
    f.win.setKeyboardRect(f.keyboard(400));
    f.ctx.update(0);
    CHECK(f.inputArea(field).y + f.inputArea(field).h <= f.keyboard(400).y - kMargin + 0.01f);
    CHECK(f.win.keyboardLift() == 0);
    std::size_t quads = 0;
    CHECK(wb::test::treeGlyphEscapes(f.ctx, f.win, f.scroll, &quads) == 0);
}
