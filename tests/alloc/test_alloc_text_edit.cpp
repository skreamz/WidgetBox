#include <cstddef>
#include <string>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

namespace {

struct Counts {
    std::size_t painting = 0, typing = 0;
    std::size_t vertices = 0, typed = 0;
};

// What 100 frames that paint the editor again allocate, and 100 typed letters with their frames.
Counts editorAllocations(wb::LayoutDirection direction, bool wrap) {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    ctx.setLayoutDirection(direction);
    auto& te = win.root().add<wb::TextEdit>();
    std::string text;
    for (int i = 0; i < 200; ++i)
        text += "line number with words, and some more of them to be wider than the box is made to be\n";
    te.setText(text);
    if (wrap) te.setWrapMode(wb::WrapMode::Viewport);
    te.focus();
    te.setSelection({{2, 4}, {2, 4}});
    const auto frame = [&](int i) {
        te.setOpacity(i % 2 == 0 ? 1.f : 0.5f);  // painted again each frame
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    const auto type = [&](int i) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{"x"});
        frame(i);
    };
    Counts out;
    for (int i = 0; i < 16; ++i) frame(i);
    std::size_t before = wb::test::allocations();
    for (int i = 0; i < 100; ++i) out.vertices += frame(i);
    out.painting = wb::test::allocations() - before;
    for (int i = 0; i < 16; ++i) type(i);
    before = wb::test::allocations();
    for (int i = 0; i < 100; ++i) type(i);
    out.typing = wb::test::allocations() - before;
    out.typed = te.document().lineLength(2) - text.find('\n');
    return out;
}

}  // namespace

TEST_CASE("a plain editor paints without allocating and types within its count in both layouts") {
    for (const bool wrap : {false, true}) {
        CAPTURE(wrap);
        const Counts ltr = editorAllocations(wb::LayoutDirection::LeftToRight, wrap);
        const Counts rtl = editorAllocations(wb::LayoutDirection::RightToLeft, wrap);
        CHECK(ltr.vertices > 0);
        CHECK(ltr.typed == 116);
        CHECK(ltr.painting == 0);
        CHECK(rtl.painting == 0);
        // About 90 a letter with libstdc++. Other libraries' strings and vectors grow otherwise.
        CHECK(ltr.typing <= 13000);
        CHECK(rtl.typing == ltr.typing);
    }
}
