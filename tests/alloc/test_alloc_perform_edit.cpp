// Window::canPerformEdit, which command updaters may call in every frame.
#include <cstddef>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/widgetbox.hpp"

TEST_CASE("canPerformEdit allocates nothing, in the field and while a menu is open") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& bar = col.add<wb::MenuBar>();
    wb::Menu& edit = bar.addMenu("&Edit");
    edit.addAction("Copy", [] {});
    auto& field = col.add<wb::TextField>("a text that is longer than a short string");
    auto& text = col.add<wb::TextEdit>("another text that is longer than a short string");
    ctx.update(0);
    int yes = 0;
    const auto cost = [&] {
        const std::size_t before = wb::test::allocations();
        for (int i = 0; i < 20; ++i)
            for (const wb::EditAction a : {wb::EditAction::Undo, wb::EditAction::Redo, wb::EditAction::Cut,
                                           wb::EditAction::Copy, wb::EditAction::Paste, wb::EditAction::SelectAll})
                yes += win.canPerformEdit(a) ? 1 : 0;
        return wb::test::allocations() - before;
    };
    field.focus();
    CHECK(cost() == 0);
    edit.showBelow(bar);
    ctx.update(0);
    REQUIRE(edit.isOpen());
    CHECK(cost() == 0);
    edit.close();
    text.focus();
    CHECK(cost() == 0);
    CHECK(yes >= 60);
}
