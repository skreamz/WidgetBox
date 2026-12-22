// Modifiers::primary (gap 46): the Context fills it on every key and pointer event it delivers,
// Ctrl without Apple modifiers and Cmd (super) with them, and the library's widgets follow it.
#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::Key;
using wb::Modifiers;
using wb::PointerAction;
using wb::PointerType;

constexpr Modifiers kCtrl{.ctrl = true};
constexpr Modifiers kCmd{.super = true};

// Records the key and pointer events it is given; consumes pointer downs so it gets their ups.
struct Sink : wb::Widget {
    std::vector<wb::KeyEvent> keys;
    std::vector<wb::PointerEvent> pointers;
    Sink() { setFocusable(true); }
    wb::Size measure(wb::Size) override { return {100, 100}; }
    bool handleEvent(const wb::Event& e) override {
        if (const auto* k = std::get_if<wb::KeyEvent>(&e)) {
            keys.push_back(*k);
            return true;
        }
        if (const auto* p = std::get_if<wb::PointerEvent>(&e)) {
            pointers.push_back(*p);
            return true;
        }
        return false;
    }
};

struct SinkFixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    Sink& sink = win.root().add<Sink>();

    explicit SinkFixture(bool apple) {
        ctx.setAppleModifiers(apple);
        ctx.update(0);
        sink.focus();
        ctx.update(0);
    }
    const wb::KeyEvent& key(Modifiers m) {
        ctx.queueEvent(win.id(), wb::KeyEvent{Key::A, true, false, m});
        ctx.update(0);
        REQUIRE_FALSE(sink.keys.empty());
        return sink.keys.back();
    }
    const wb::PointerEvent& down(Modifiers m) {
        wb::PointerEvent e{PointerAction::Down, PointerType::Mouse, {10, 10}, 0, 0};
        e.clicks = 1;
        e.mods = m;
        ctx.queueEvent(win.id(), e);
        ctx.update(0);
        e.action = PointerAction::Up;
        e.clicks = 0;
        ctx.queueEvent(win.id(), e);
        ctx.update(1);
        REQUIRE(sink.pointers.size() >= 2);
        return sink.pointers[sink.pointers.size() - 2];
    }
};

}  // namespace

TEST_CASE("primaryModifier is Ctrl, or Cmd with Apple modifiers") {
    CHECK(wb::primaryModifier(kCtrl, false));
    CHECK_FALSE(wb::primaryModifier(kCmd, false));
    CHECK_FALSE(wb::primaryModifier(kCtrl, true));
    CHECK(wb::primaryModifier(kCmd, true));
    CHECK_FALSE(wb::primaryModifier(Modifiers{}, false));
    CHECK_FALSE(wb::primaryModifier(Modifiers{}, true));
    // Shortcut's Primary resolves by the same rule.
    const auto s = wb::Shortcut::parse("Primary+A");
    REQUIRE(s);
    CHECK(s->matches(wb::KeyEvent{Key::A, true, false, kCtrl}, false));
    CHECK(s->matches(wb::KeyEvent{Key::A, true, false, kCmd}, true));
    CHECK_FALSE(s->matches(wb::KeyEvent{Key::A, true, false, kCmd}, false));
    CHECK_FALSE(s->matches(wb::KeyEvent{Key::A, true, false, kCtrl}, true));
}

TEST_CASE("the Context fills primary on the key events it delivers") {
    for (const bool apple : {false, true}) {
        CAPTURE(apple);
        SinkFixture f(apple);
        CHECK(f.key(kCtrl).mods.primary == !apple);
        CHECK(f.key(kCmd).mods.primary == apple);
        CHECK_FALSE(f.key(Modifiers{}).mods.primary);
        CHECK_FALSE(f.key(Modifiers{.shift = true, .alt = true}).mods.primary);
        // A primary queued without its modifier is corrected.
        CHECK_FALSE(f.key(Modifiers{.primary = true}).mods.primary);
        // The other fields arrive as queued.
        const wb::KeyEvent& k = f.key(Modifiers{.shift = true, .ctrl = true, .super = true});
        CHECK(k.mods.shift);
        CHECK(k.mods.ctrl);
        CHECK(k.mods.super);
        CHECK_FALSE(k.mods.alt);
        CHECK(k.mods.primary);
    }
}

TEST_CASE("the Context fills primary on the pointer events it delivers") {
    for (const bool apple : {false, true}) {
        CAPTURE(apple);
        SinkFixture f(apple);
        CHECK(f.down(kCtrl).mods.primary == !apple);
        CHECK(f.sink.pointers.back().mods.primary == !apple);  // the up too
        CHECK(f.down(kCmd).mods.primary == apple);
        CHECK(f.sink.pointers.back().mods.primary == apple);
        CHECK_FALSE(f.down(Modifiers{}).mods.primary);
        CHECK_FALSE(f.down(Modifiers{.primary = true}).mods.primary);
    }
}

TEST_CASE("the Context's Apple setting at delivery decides primary") {
    SinkFixture f(false);
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{Key::A, true, false, kCmd});
    f.ctx.setAppleModifiers(true);
    f.ctx.update(0);
    REQUIRE(f.sink.keys.size() == 1);
    CHECK(f.sink.keys[0].mods.primary);
}

TEST_CASE("TextEdit's Primary+A follows primary") {
    for (const bool apple : {false, true}) {
        CAPTURE(apple);
        wb::test::FakePlatform platform;
        wb::Context ctx;
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(apple);
        auto& win = ctx.createWindow({.size{600, 400}});
        auto& te = win.root().add<wb::TextEdit>("hello world");
        ctx.update(0);
        te.focus();
        ctx.update(0);
        const auto press = [&](Modifiers m) {
            ctx.queueEvent(win.id(), wb::KeyEvent{Key::A, true, false, m});
            ctx.queueEvent(win.id(), wb::KeyEvent{Key::A, false, false, m});
            ctx.update(0);
        };
        // The modifier that is not Primary here selects nothing.
        press(apple ? kCtrl : kCmd);
        CHECK(te.selectedText().empty());
        press(apple ? kCmd : kCtrl);
        CHECK(te.selectedText() == "hello world");
        ctx.setPlatform(nullptr);
    }
}

TEST_CASE("TextField's Primary+A follows primary") {
    for (const bool apple : {false, true}) {
        CAPTURE(apple);
        wb::test::FakePlatform platform;
        wb::Context ctx;
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(apple);
        auto& win = ctx.createWindow({.size{400, 200}});
        auto& tf = win.root().add<wb::TextField>();
        tf.setText("hello");
        ctx.update(0);
        tf.focus();
        ctx.update(0);
        const auto press = [&](Modifiers m) {
            ctx.queueEvent(win.id(), wb::KeyEvent{Key::A, true, false, m});
            ctx.queueEvent(win.id(), wb::KeyEvent{Key::A, false, false, m});
            ctx.update(0);
        };
        // Cmd+A off Apple, Ctrl+A on Apple: no select all.
        press(apple ? kCtrl : kCmd);
        CHECK(tf.selectedText().empty());
        press(apple ? kCmd : kCtrl);
        CHECK(tf.selectedText() == "hello");
        ctx.setPlatform(nullptr);
    }
}

TEST_CASE("the find bar's Primary+H follows primary") {
    for (const bool apple : {false, true}) {
        CAPTURE(apple);
        wb::test::FakePlatform platform;
        wb::Context ctx;
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(apple);
        auto& win = ctx.createWindow({.size{600, 400}});
        auto& te = win.root().add<wb::TextEdit>("alpha beta");
        ctx.update(0);
        te.openFind(false);
        ctx.update(0);
        REQUIRE(te.findBar() != nullptr);
        REQUIRE(te.findBar()->findField().hasFocus());
        REQUIRE_FALSE(te.findBar()->replaceShown());
        const auto press = [&](Modifiers m) {
            ctx.queueEvent(win.id(), wb::KeyEvent{Key::H, true, false, m});
            ctx.queueEvent(win.id(), wb::KeyEvent{Key::H, false, false, m});
            ctx.update(0);
        };
        // From the find field, the modifier that is not Primary here is refused.
        press(apple ? kCtrl : kCmd);
        CHECK_FALSE(te.findBar()->replaceShown());
        press(apple ? kCmd : kCtrl);
        CHECK(te.findBar()->replaceShown());
        ctx.setPlatform(nullptr);
    }
}

TEST_CASE("ItemView's Primary+click follows primary") {
    for (const bool apple : {false, true}) {
        CAPTURE(apple);
        wb::Context ctx;
        ctx.setAppleModifiers(apple);
        auto& win = ctx.createWindow({.size{300, 200}});
        auto& list = win.root().add<wb::ListView>();
        list.setRowHeight(20);
        list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"a", "b", "c", "d", "e"}));
        list.setSelectionMode(wb::SelectionMode::Multi);
        ctx.update(0);
        double t = 0;
        const auto click = [&](std::size_t row, Modifiers m) {
            wb::PointerEvent e{PointerAction::Down, PointerType::Mouse, {50, static_cast<float>(row) * 20 + 10}, 0, 0};
            e.clicks = 1;
            e.mods = m;
            ctx.queueEvent(win.id(), e);
            ctx.update(t);
            e.action = PointerAction::Up;
            e.clicks = 0;
            ctx.queueEvent(win.id(), e);
            ctx.update(t);
            t += 1;  // past the double-click interval
        };
        click(1, {});
        // The modifier that is not Primary here replaces the selection.
        click(3, apple ? kCtrl : kCmd);
        CHECK_FALSE(list.isSelected(1));
        CHECK(list.isSelected(3));
        // Primary adds to it.
        click(1, apple ? kCmd : kCtrl);
        CHECK(list.isSelected(1));
        CHECK(list.isSelected(3));
    }
}

TEST_CASE("the property text editor's Primary+Enter follows primary") {
    for (const bool apple : {false, true}) {
        CAPTURE(apple);
        wb::test::FakePlatform platform;
        wb::Context ctx;
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(apple);
        auto& win = ctx.createWindow({.size{600, 800}});
        auto& grid = win.root().add<wb::PropertyGrid>();
        grid.setSearchVisible(false);
        std::string notes = "x";
        int sets = 0;
        wb::PropertyDesc d;
        d.id = "notes";
        d.type = wb::PropertyType::String;
        d.editor = "text";
        d.get = [&](std::size_t) { return wb::PropertyValue(notes); };
        d.set = [&](std::size_t, const wb::PropertyValue& v) {
            ++sets;
            notes = std::get<std::string>(v);
        };
        wb::PropertySet set;
        set.objects = 1;
        set.properties.push_back(std::move(d));
        grid.setProperties(std::move(set));
        ctx.update(0);
        wb::PropertyRow* row = grid.rowFor({"notes"});
        REQUIRE(row != nullptr);
        auto* te = dynamic_cast<wb::TextEdit*>(row->editor());
        REQUIRE(te != nullptr);
        te->focus();
        te->selectAll();
        ctx.update(0);
        ctx.queueEvent(win.id(), wb::TextInputEvent{"y"});
        ctx.update(0);
        const auto enter = [&](Modifiers m) {
            ctx.queueEvent(win.id(), wb::KeyEvent{Key::Enter, true, false, m});
            ctx.update(0);
        };
        // Not Primary here: no commit (the editor's own Enter handling applies).
        enter(apple ? kCtrl : kCmd);
        CHECK(sets == 0);
        // Primary commits without inserting a break.
        const std::string before = te->text();
        enter(apple ? kCmd : kCtrl);
        CHECK(sets == 1);
        CHECK(te->text() == before);
        CHECK(notes == before);
        // Primary with Alt (AltGr off Apple) is no commit.
        ctx.queueEvent(win.id(), wb::TextInputEvent{"z"});
        ctx.update(0);
        enter(apple ? Modifiers{.alt = true, .super = true} : Modifiers{.ctrl = true, .alt = true});
        CHECK(sets == 1);
        ctx.setPlatform(nullptr);
    }
}
