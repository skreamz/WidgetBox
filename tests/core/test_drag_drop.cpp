#include <doctest/doctest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using A = wb::PointerAction;
using wb::DropAction;
using wb::PointerType;
using Cursor = wb::PlatformBackend::Cursor;

// Places a Canvas child at the parent-relative rect (x0, y0)-(x1, y1).
template <class T>
T& place(T& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

// The window's DragPreview, or null.
wb::Widget* preview(wb::Window& w) {
    for (const auto& c : w.overlay().children())
        if (c->typeName() == "DragPreview") return c.get();
    return nullptr;
}

std::string str(std::string_view s) { return std::string(s); }

// A 400 x 300 window: panel A (10,10)-(110,60) is a drag source with the text "hello" and the
// label "hello"; panel B (200,10)-(300,60) accepts Copy and Move (a Link proposal is answered
// with Copy).
struct Fixture {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    wb::Panel& a;
    wb::Panel& b;
    std::uint8_t allowed = DropAction::Copy | DropAction::Move;
    std::optional<wb::Size> previewSize;  // DragOptions::previewSize of A's drags
    bool acceptDrop = true;
    std::function<void()> onDrop;
    std::vector<DropAction> finished;
    std::vector<wb::DragResult> results;  // what finished got
    std::vector<DropAction> overs;  // the proposals B saw
    std::vector<std::string> overTexts;
    std::vector<const wb::Widget*> overSources;
    int leaves = 0;
    std::vector<DropAction> drops;

    Fixture()
        : win(ctx.createWindow({.size{400, 300}})), canvas(win.root().add<wb::Canvas>()),
          a(place(canvas.add<wb::Panel>(), 10, 10, 110, 60)), b(place(canvas.add<wb::Panel>(), 200, 10, 300, 60)) {
        ctx.setPlatform(&plat);
        a.setDragSource([this](wb::DragData& d, wb::DragOptions& o) {
            d.setText(str(wb::kTextFormat), "hello");
            o.allowed = allowed;
            o.label = "hello";
            o.previewSize = previewSize;
            o.finished = [this](const wb::DragResult& r) {
                finished.push_back(r.action);
                results.push_back(r);
            };
            return true;
        });
        b.setDropHandler({.over = [this](const wb::DragEvent& e) {
                              overs.push_back(e.proposed);
                              const auto t = e.data.text(wb::kTextFormat);
                              overTexts.push_back(t ? std::string(*t) : std::string());
                              overSources.push_back(e.source);
                              return e.proposed == DropAction::Link ? DropAction::Copy : e.proposed;
                          },
                          .leave = [this] { ++leaves; },
                          .drop = [this](const wb::DragEvent&, DropAction act) {
                              drops.push_back(act);
                              if (onDrop) onDrop();
                              return acceptDrop;
                          }});
        ctx.update(0);
    }
    ~Fixture() { ctx.setPlatform(nullptr); }

    void ptr(A act, wb::Vec2 p, wb::Modifiers m = {}, PointerType t = PointerType::Mouse, std::uint64_t id = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{act, t, p, 0, id, 0, m});
        ctx.update(0);
    }
    void key(wb::Key k, bool down = true, wb::Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, down, false, m});
        ctx.update(0);
    }
    // Presses A, starts the drag and moves over B.
    void dragToB(wb::Modifiers m = {}) {
        ptr(A::Down, {50, 30}, m);
        ptr(A::Move, {60, 30}, m);
        ptr(A::Move, {250, 30}, m);
    }
};

using Actions = std::vector<DropAction>;

// Starts a drag from its own handleEvent at the first Move, through the protected startDrag.
struct Starter : wb::Widget {
    std::vector<A> got;
    std::optional<bool> started;
    bool handleEvent(const wb::Event& e) override {
        auto* p = std::get_if<wb::PointerEvent>(&e);
        if (!p) return false;
        got.push_back(p->action);
        if (p->action == A::Move && !started) {
            wb::DragData d;
            d.setText(str(wb::kTextFormat), "started");
            started = startDrag(*p, std::move(d));
        }
        return true;
    }
};

// A Button that records the pointer actions it is given.
struct RecButton : wb::Button {
    RecButton() : wb::Button("Go") {}
    std::vector<A> got;
    bool handleEvent(const wb::Event& e) override {
        if (auto* p = std::get_if<wb::PointerEvent>(&e)) got.push_back(p->action);
        return wb::Button::handleEvent(e);
    }
};

}  // namespace

TEST_CASE("DragData holds text, values and files by format") {
    wb::DragData d;
    CHECK_FALSE(d.has(wb::kTextFormat));
    d.setText(str(wb::kTextFormat), "a").setText(str(wb::kTextFormat), "b").setValue("app/int", 42);
    d.addFile("/tmp/x.png").addFile("/tmp/y.png");
    CHECK(d.text(wb::kTextFormat) == std::optional<std::string_view>{"b"});
    CHECK_FALSE(d.text("app/int"));
    REQUIRE(d.value<int>("app/int"));
    CHECK(*d.value<int>("app/int") == 42);
    CHECK(d.value<float>("app/int") == nullptr);
    CHECK(d.value<int>("missing") == nullptr);
    CHECK(d.files().size() == 2);
    CHECK(d.files()[1] == "/tmp/y.png");
    CHECK(d.has(wb::kFilesFormat));
    CHECK(d.formats() == std::vector<std::string>{"text/plain", "app/int", "files"});
    CHECK((DropAction::Copy | DropAction::Move) == 3);
    CHECK((DropAction::Copy | DropAction::Move | DropAction::Link) == 7);
}

TEST_CASE("a drag source starts after the threshold and the target receives over and drop") {
    Fixture f;
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {53, 30});
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(A::Move, {60, 30});
    CHECK(f.ctx.dragActive());
    CHECK(f.overs.empty());
    f.ptr(A::Move, {250, 30});
    REQUIRE_FALSE(f.overs.empty());
    CHECK(f.overTexts.back() == "hello");
    CHECK(f.overs.back() == DropAction::Move);
    CHECK(f.overSources.back() == &f.a);
    f.ptr(A::Up, {250, 30});
    CHECK(f.drops == Actions{DropAction::Move});
    CHECK(f.finished == Actions{DropAction::Move});
    CHECK(f.leaves == 0);
    CHECK_FALSE(f.ctx.dragActive());
    // The pointer is free again: a new press and drag works.
    f.dragToB();
    CHECK(f.ctx.dragActive());
    f.ptr(A::Up, {250, 30});
    CHECK(f.finished.size() == 2);
}

TEST_CASE("Ctrl proposes Copy and Ctrl+Shift Link, Option and Option+Cmd on Apple") {
    Fixture f;
    f.ctx.setAppleModifiers(false);
    SUBCASE("Link not allowed: Primary+Shift proposes Copy") {
        f.dragToB({.ctrl = true});
        CHECK(f.overs.back() == DropAction::Copy);
        f.ptr(A::Move, {251, 30}, {.shift = true, .ctrl = true});
        CHECK(f.overs.back() == DropAction::Copy);
        f.ptr(A::Move, {252, 30});
        CHECK(f.overs.back() == DropAction::Move);
        f.ptr(A::Up, {252, 30});
        CHECK(f.finished == Actions{DropAction::Move});
    }
    SUBCASE("Link allowed") {
        f.allowed = DropAction::Copy | DropAction::Move | DropAction::Link;
        f.dragToB({.shift = true, .ctrl = true});
        CHECK(f.overs.back() == DropAction::Link);
        f.ptr(A::Up, {250, 30}, {.shift = true, .ctrl = true});
        CHECK(f.drops == Actions{DropAction::Copy});  // B answered Copy
        CHECK(f.finished == Actions{DropAction::Copy});
    }
    SUBCASE("Move not allowed proposes Copy") {
        f.allowed = DropAction::Copy | DropAction::Link;
        f.dragToB();
        CHECK(f.overs.back() == DropAction::Copy);
    }
    SUBCASE("Apple: Option copies, Option+Cmd links, Cmd and Ctrl alone move") {
        f.ctx.setAppleModifiers(true);
        f.allowed = DropAction::Copy | DropAction::Move | DropAction::Link;
        f.dragToB({.ctrl = true});
        CHECK(f.overs.back() == DropAction::Move);
        f.ptr(A::Move, {251, 30}, {.super = true});
        CHECK(f.overs.back() == DropAction::Move);
        f.ptr(A::Move, {252, 30}, {.shift = true, .ctrl = true});
        CHECK(f.overs.back() == DropAction::Move);
        f.ptr(A::Move, {253, 30}, {.alt = true});
        CHECK(f.overs.back() == DropAction::Copy);
        f.ptr(A::Move, {254, 30}, {.alt = true, .super = true});
        CHECK(f.overs.back() == DropAction::Link);
        f.ptr(A::Move, {255, 30}, {.shift = true, .alt = true});
        CHECK(f.overs.back() == DropAction::Copy);
    }
    SUBCASE("not Apple: Option and Cmd alone move") {
        f.allowed = DropAction::Copy | DropAction::Move | DropAction::Link;
        f.dragToB({.alt = true});
        CHECK(f.overs.back() == DropAction::Move);
        f.ptr(A::Move, {251, 30}, {.alt = true, .super = true});
        CHECK(f.overs.back() == DropAction::Move);
    }
}

TEST_CASE("the innermost accepting widget is the target and leave fires when it changes") {
    Fixture f;
    auto& outer = place(f.canvas.add<wb::Canvas>(), 10, 100, 390, 290);
    outer.setHitTestVisible(true);
    auto& inner = place(outer.add<wb::Panel>(), 10, 10, 100, 100);   // window (20,110)-(110,200)
    place(outer.add<wb::Panel>(), 200, 10, 300, 100);  // plain: window (210,110)-(310,200)
    auto& refuser = place(outer.add<wb::Panel>(), 10, 120, 100, 180);  // window (20,220)-(110,280)
    int outerOvers = 0, outerLeaves = 0, innerOvers = 0, innerLeaves = 0, refuserOvers = 0;
    std::vector<std::string> dropped;
    outer.setDropHandler({.over = [&](const wb::DragEvent&) { ++outerOvers; return DropAction::Move; },
                          .leave = [&] { ++outerLeaves; },
                          .drop = [&](const wb::DragEvent&, DropAction) { dropped.push_back("outer"); return true; }});
    inner.setDropHandler({.over = [&](const wb::DragEvent&) { ++innerOvers; return DropAction::Copy; },
                          .leave = [&] { ++innerLeaves; },
                          .drop = [&](const wb::DragEvent&, DropAction) { dropped.push_back("inner"); return true; }});
    refuser.setDropHandler({.over = [&](const wb::DragEvent&) { ++refuserOvers; return DropAction::Ignore; }});
    f.ctx.update(0);
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    f.ptr(A::Move, {60, 150});  // inner
    CHECK(innerOvers == 1);
    CHECK(outerOvers == 0);
    f.ptr(A::Move, {250, 150});  // plain: outer takes it, inner leaves
    CHECK(innerLeaves == 1);
    CHECK(outerOvers == 1);
    f.ptr(A::Move, {150, 150});  // outer's own space: no leave
    CHECK(outerOvers == 2);
    CHECK(outerLeaves == 0);
    f.ptr(A::Move, {60, 250});  // the refuser refuses: outer is asked next
    CHECK(refuserOvers == 1);
    CHECK(outerOvers == 3);
    CHECK(outerLeaves == 0);
    f.ptr(A::Move, {395, 295});  // nothing
    CHECK(outerLeaves == 1);
    f.ptr(A::Move, {60, 150});
    f.ptr(A::Up, {60, 150});
    CHECK(dropped == std::vector<std::string>{"inner"});
    CHECK(f.finished == Actions{DropAction::Copy});
    CHECK(innerLeaves == 1);  // no leave after a drop
}

TEST_CASE("Escape cancels the drag and finished gets Ignore") {
    Fixture f;
    f.dragToB();
    f.key(wb::Key::Escape);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.finished == Actions{DropAction::Ignore});
    CHECK(f.leaves == 1);
    CHECK(f.drops.empty());
    CHECK(preview(f.win) == nullptr);
    // The rest of the gesture goes nowhere.
    f.ptr(A::Move, {251, 30});
    f.ptr(A::Up, {251, 30});
    CHECK(f.drops.empty());
    CHECK(f.finished.size() == 1);
}

TEST_CASE("releasing over nothing finishes with Ignore") {
    Fixture f;
    f.dragToB();
    f.ptr(A::Move, {350, 200});
    CHECK(f.leaves == 1);
    f.ptr(A::Up, {350, 200});
    CHECK(f.finished == Actions{DropAction::Ignore});
    CHECK(f.drops.empty());
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("a refused drop finishes with Ignore") {
    Fixture f;
    f.acceptDrop = false;
    f.dragToB();
    f.ptr(A::Up, {250, 30});
    CHECK(f.drops == Actions{DropAction::Move});
    CHECK(f.finished == Actions{DropAction::Ignore});
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("a pointer Cancel cancels") {
    Fixture f;
    f.dragToB();
    f.ptr(A::Cancel, {250, 30});
    CHECK(f.finished == Actions{DropAction::Ignore});
    CHECK(f.leaves == 1);
    CHECK(f.drops.empty());
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("cancelDrag from code cancels and is a no-op without a drag") {
    Fixture f;
    f.ctx.cancelDrag();
    f.dragToB();
    f.ctx.cancelDrag();
    CHECK(f.finished == Actions{DropAction::Ignore});
    CHECK(f.leaves == 1);
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("the source no longer gets the pointer once the drag starts") {
    Fixture f;
    auto& btn = place(f.canvas.add<RecButton>(), 10, 100, 110, 140);
    int clicks = 0;
    btn.onClick([&] { ++clicks; });
    btn.setDragSource([](wb::DragData& d, wb::DragOptions&) {
        d.setText(str(wb::kTextFormat), "button");
        return true;
    });
    f.ctx.update(0);
    f.ptr(A::Down, {50, 120});
    CHECK(btn.state().has(wb::WidgetState::Pressed));
    f.ptr(A::Move, {60, 120});
    REQUIRE(f.ctx.dragActive());
    CHECK(btn.got == std::vector<A>{A::Down, A::Cancel});
    CHECK(!btn.state().has(wb::WidgetState::Pressed));
    f.ptr(A::Move, {55, 120});  // back over the button
    f.ptr(A::Up, {55, 120});
    CHECK(btn.got == std::vector<A>{A::Down, A::Cancel});
    CHECK(clicks == 0);
    CHECK_FALSE(f.ctx.dragActive());
    // A prepare that refuses starts nothing: the button keeps its click.
    btn.setDragSource([](wb::DragData&, wb::DragOptions&) { return false; });
    f.ptr(A::Down, {50, 120});
    f.ptr(A::Move, {60, 120});
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(A::Up, {60, 120});
    CHECK(clicks == 1);
    // A cleared source neither.
    btn.setDragSource(nullptr);
    f.ptr(A::Down, {50, 120});
    f.ptr(A::Move, {60, 120});
    CHECK_FALSE(f.ctx.dragActive());
    f.ptr(A::Up, {60, 120});
    CHECK(clicks == 2);
}

TEST_CASE("the preview follows the pointer with the label and is tagged refused over no target") {
    Fixture f;
    f.dragToB();
    wb::Widget* p = preview(f.win);
    REQUIRE(p != nullptr);
    CHECK(p->label() == "hello");
    CHECK_FALSE(p->hitTestVisible());
    CHECK(p->tag().empty());
    CHECK(p->bounds().x == doctest::Approx(262));
    CHECK(p->bounds().y == doctest::Approx(46));
    CHECK(p->bounds().w > 0);
    CHECK(p->bounds().h > 0);
    f.ptr(A::Move, {350, 200});
    CHECK(p->tag() == "refused");
    CHECK(p->bounds().x == doctest::Approx(362));
    CHECK(p->bounds().y == doctest::Approx(216));
    f.ptr(A::Move, {250, 30});
    CHECK(p->tag().empty());
    f.ptr(A::Up, {250, 30});
    CHECK(preview(f.win) == nullptr);
}

TEST_CASE("the cursor shows NotAllowed over no target and is restored after the drop") {
    Fixture f;
    auto& field = place(f.canvas.add<wb::TextField>(), 10, 200, 200, 230);
    field.setDropEnabled(false);  // a widget with a cursor of its own that is no target
    f.ctx.update(0);
    f.ptr(A::Move, {50, 215});
    CHECK(f.plat.cursor == Cursor::IBeam);
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    CHECK(f.plat.cursor == Cursor::NotAllowed);  // over the source: nothing accepts
    f.ptr(A::Move, {250, 30});
    CHECK(f.plat.cursor == Cursor::Arrow);
    f.ptr(A::Move, {50, 215});
    CHECK(f.plat.cursor == Cursor::NotAllowed);
    f.ptr(A::Up, {50, 215});
    CHECK(f.plat.cursor == Cursor::IBeam);  // the hovered field's cursor
    CHECK(field.state().has(wb::WidgetState::Hovered));
    // After a drop on B: B's (Arrow).
    f.dragToB();
    f.ptr(A::Up, {250, 30});
    CHECK(f.plat.cursor == Cursor::Arrow);
}

TEST_CASE("a drag near a scroll area edge auto-scrolls it") {
    Fixture f;
    auto& area = place(f.canvas.add<wb::ScrollArea>(), 10, 100, 390, 290);
    auto& content = area.add<wb::Panel>();
    content.layout().preferred = wb::Size{100, 2000};
    f.ctx.update(0);
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    f.ptr(A::Move, {200, 200});  // the middle: no scroll
    for (int i = 0; i < 5; ++i) f.ctx.update(1.0 / 60);
    CHECK(area.scrollOffset().y == 0);
    f.ptr(A::Move, {200, 285});  // 5 from the bottom edge
    for (int i = 0; i < 10; ++i) f.ctx.update(1.0 / 60);
    const float down = area.scrollOffset().y;
    CHECK(down > 50);
    f.ptr(A::Move, {200, 200});  // away from the edge: it stops
    for (int i = 0; i < 5; ++i) f.ctx.update(1.0 / 60);
    CHECK(area.scrollOffset().y == doctest::Approx(down).epsilon(0.05));
    const float held = area.scrollOffset().y;
    for (int i = 0; i < 5; ++i) f.ctx.update(1.0 / 60);
    CHECK(area.scrollOffset().y == held);
    f.ptr(A::Move, {200, 105});  // the top edge
    for (int i = 0; i < 5; ++i) f.ctx.update(1.0 / 60);
    CHECK(area.scrollOffset().y < held);
    f.ptr(A::Up, {200, 105});
    const float done = area.scrollOffset().y;
    for (int i = 0; i < 5; ++i) f.ctx.update(1.0 / 60);
    CHECK(area.scrollOffset().y == done);
}

TEST_CASE("touch drags start after a long press and a quick swipe pans instead") {
    Fixture f;
    auto& area = place(f.canvas.add<wb::ScrollArea>(), 10, 100, 390, 290);
    auto& content = area.add<wb::Panel>();
    content.layout().preferred = wb::Size{100, 2000};
    std::vector<DropAction> fin;
    content.setDragSource([&](wb::DragData& d, wb::DragOptions& o) {
        d.setText(str(wb::kTextFormat), "touch");
        o.finished = [&](const wb::DragResult& r) { fin.push_back(r.action); };
        return true;
    });
    f.ctx.update(0);
    // A quick swipe pans.
    f.ptr(A::Down, {200, 250}, {}, PointerType::Touch, 1);
    f.ptr(A::Move, {200, 230}, {}, PointerType::Touch, 1);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(area.scrollOffset().y == doctest::Approx(20));
    f.ptr(A::Up, {200, 230}, {}, PointerType::Touch, 1);
    f.ctx.update(5);  // any fling ends
    const float y0 = area.scrollOffset().y;
    // A press held still within the slop, then a move, drags.
    f.ptr(A::Down, {200, 250}, {}, PointerType::Touch, 2);
    f.ptr(A::Move, {203, 250}, {}, PointerType::Touch, 2);  // within the slop
    f.ctx.update(0.6);
    CHECK_FALSE(f.ctx.dragActive());  // judged at the first Move past the slop: no timer
    f.ptr(A::Move, {200, 230}, {}, PointerType::Touch, 2);
    CHECK(f.ctx.dragActive());
    CHECK(area.scrollOffset().y == y0);
    f.ptr(A::Move, {250, 30}, {}, PointerType::Touch, 2);
    CHECK(f.overs.back() == DropAction::Move);
    f.ptr(A::Up, {250, 30}, {}, PointerType::Touch, 2);
    CHECK(f.drops == Actions{DropAction::Move});
    CHECK(fin == Actions{DropAction::Move});
    CHECK(area.scrollOffset().y == y0);
    // A mouse never needs the long press.
    f.ptr(A::Down, {200, 250});
    f.ptr(A::Move, {200, 240});
    CHECK(f.ctx.dragActive());
    f.ptr(A::Up, {200, 240});
}

TEST_CASE("a modifier change during a drag re-asks the target") {
    Fixture f;
    f.ctx.setAppleModifiers(false);
    f.dragToB();
    const std::size_t n = f.overs.size();
    f.key(wb::Key::Unknown, true, {.ctrl = true});
    REQUIRE(f.overs.size() == n + 1);
    CHECK(f.overs.back() == DropAction::Copy);
    f.key(wb::Key::Unknown, true, {.ctrl = true});  // unchanged: not asked again
    CHECK(f.overs.size() == n + 1);
    f.key(wb::Key::Unknown, false, {});
    REQUIRE(f.overs.size() == n + 2);
    CHECK(f.overs.back() == DropAction::Move);
    f.key(wb::Key::Unknown, true, {.ctrl = true});
    f.ptr(A::Up, {250, 30}, {.ctrl = true});
    CHECK(f.drops == Actions{DropAction::Copy});
}

TEST_CASE("startDrag from a subclass hands the pointer to the session") {
    Fixture f;
    auto& s = place(f.canvas.add<Starter>(), 10, 100, 110, 140);
    f.ctx.update(0);
    f.ptr(A::Down, {50, 120});
    f.ptr(A::Move, {51, 120});
    REQUIRE(s.started == std::optional<bool>{true});
    CHECK(f.ctx.dragActive());
    f.ptr(A::Move, {250, 30});
    CHECK(s.got == std::vector<A>{A::Down, A::Move});
    CHECK(f.overTexts.back() == "started");
    CHECK(f.overSources.back() == &s);
    f.ptr(A::Up, {250, 30});
    CHECK(f.drops == Actions{DropAction::Move});
    CHECK(s.got == std::vector<A>{A::Down, A::Move});
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("startDrag without the pointer's capture returns false") {
    Fixture f;
    auto& s = place(f.canvas.add<Starter>(), 10, 100, 110, 140);
    f.ctx.update(0);
    f.ptr(A::Move, {50, 120});  // a hover Move: nothing captured
    CHECK(s.started == std::optional<bool>{false});
    CHECK_FALSE(f.ctx.dragActive());
    // While another drag runs, a second one is refused.
    s.started.reset();
    f.ptr(A::Down, {50, 30}, {}, PointerType::Mouse, 0);
    f.ptr(A::Move, {60, 30});
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Down, {50, 120}, {}, PointerType::Pen, 5);
    f.ptr(A::Move, {52, 120}, {}, PointerType::Pen, 5);
    CHECK(s.started == std::optional<bool>{false});
    f.ptr(A::Up, {52, 120}, {}, PointerType::Pen, 5);
    f.ptr(A::Up, {60, 30});
    CHECK(f.finished == Actions{DropAction::Ignore});
}

TEST_CASE("destroying the source during a drag is safe and finished is not called") {
    Fixture f;
    f.dragToB();
    f.a.remove();
    f.ptr(A::Move, {251, 30});
    CHECK(f.overSources.back() == nullptr);
    f.ptr(A::Up, {251, 30});
    CHECK(f.drops == Actions{DropAction::Move});
    CHECK(f.finished.empty());
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("destroying the target during a drag is safe") {
    Fixture f;
    f.dragToB();
    f.b.remove();
    f.ptr(A::Move, {251, 30});
    CHECK(f.plat.cursor == Cursor::NotAllowed);
    CHECK(f.leaves == 0);  // a destroyed target gets no leave
    f.ptr(A::Up, {251, 30});
    CHECK(f.finished == Actions{DropAction::Ignore});
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("a drop handler that removes the target is safe") {
    Fixture f;
    f.onDrop = [&] { f.b.remove(); };
    f.dragToB();
    f.ptr(A::Up, {250, 30});
    CHECK(f.drops == Actions{DropAction::Move});
    CHECK(f.finished == Actions{DropAction::Move});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.canvas.children().size() == 1);
    CHECK(preview(f.win) == nullptr);
    f.ptr(A::Move, {250, 30});
    CHECK(f.finished.size() == 1);
}

TEST_CASE("a target hidden since the last Move is not dropped on") {
    Fixture f;
    f.dragToB();
    f.b.setVisible(false);
    f.ptr(A::Up, {250, 30});
    CHECK(f.drops.empty());
    CHECK(f.leaves == 1);  // it was replaced (by nothing) when asked again
    CHECK(f.finished == Actions{DropAction::Ignore});
}

TEST_CASE("a drop handler that cancels or starts nothing re-entrantly is safe") {
    Fixture f;
    f.onDrop = [&] { f.ctx.cancelDrag(); };  // the drag is ending: a no-op
    f.dragToB();
    f.ptr(A::Up, {250, 30});
    CHECK(f.finished == Actions{DropAction::Move});
}

TEST_CASE("an over handler that cancels the drag ends it once") {
    Fixture f;
    auto& c = place(f.canvas.add<wb::Panel>(), 200, 100, 300, 150);
    int overs = 0;
    c.setDropHandler({.over = [&](const wb::DragEvent& e) {
        ++overs;
        f.ctx.cancelDrag();
        CHECK(e.data.text(wb::kTextFormat) == std::optional<std::string_view>{"hello"});  // still alive
        return DropAction::Move;
    }});
    f.ctx.update(0);
    f.dragToB();
    f.ptr(A::Move, {250, 120});
    CHECK(overs == 1);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.finished == Actions{DropAction::Ignore});
    CHECK(f.leaves == 1);
}

TEST_CASE("destroying the window or the context during a drag is safe") {
    SUBCASE("the context") {
        auto f = std::make_unique<Fixture>();
        f->dragToB();
        CHECK(f->ctx.dragActive());
        CHECK(preview(f->win) != nullptr);
        f->ctx.setPlatform(nullptr);
        f.reset();
    }
    SUBCASE("the window") {
        Fixture f;
        auto& other = f.ctx.createWindow({.size{100, 100}});
        (void)other;
        f.dragToB();
        f.ctx.destroyWindow(f.win);
        CHECK_FALSE(f.ctx.dragActive());
        CHECK(f.finished == Actions{DropAction::Ignore});
        f.ctx.update(0);
    }
}

TEST_CASE("an interactive child of a source keeps its gesture, a passive one drags") {
    Fixture f;
    auto& card = place(f.canvas.add<wb::Canvas>(), 10, 100, 390, 290);
    card.setHitTestVisible(true);
    auto& slider = place(card.add<wb::Slider>(), 10, 10, 210, 40);  // window (20,110)-(220,140)
    auto& label = place(card.add<wb::Label>("Title"), 10, 60, 210, 90);  // window (20,160)-(220,190)
    (void)label;
    int prepared = 0;
    card.setDragSource([&](wb::DragData& d, wb::DragOptions&) {
        ++prepared;
        d.setText(str(wb::kTextFormat), "card");
        return true;
    });
    f.ctx.update(0);
    const float v0 = slider.value();
    f.ptr(A::Down, {40, 125});
    f.ptr(A::Move, {120, 125});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(prepared == 0);
    CHECK(slider.value() != v0);
    f.ptr(A::Up, {120, 125});
    // A press on the label (which consumes nothing) drags the card.
    f.ptr(A::Down, {50, 175});
    f.ptr(A::Move, {60, 175});
    CHECK(f.ctx.dragActive());
    CHECK(prepared == 1);
    f.ptr(A::Move, {250, 30});
    CHECK(f.overTexts.back() == "card");
    f.ptr(A::Up, {250, 30});
    CHECK(f.drops == Actions{DropAction::Move});
}

TEST_CASE("a startDrag from prepare is honoured and the capturer hears no further Move") {
    Fixture f;
    struct Host : RecButton {
        bool started = false;
        std::optional<wb::PointerEvent> last;
        bool handleEvent(const wb::Event& e) override {
            if (auto* p = std::get_if<wb::PointerEvent>(&e)) last = *p;
            return RecButton::handleEvent(e);
        }
        bool start() {
            wb::DragData d;
            d.setText(str(wb::kTextFormat), "inner");
            return started = startDrag(*last, std::move(d));
        }
    };
    auto& h = place(f.canvas.add<Host>(), 10, 100, 110, 140);
    h.setDragSource([&](wb::DragData&, wb::DragOptions&) {
        h.start();  // starts its own drag (with the Down it saw) and refuses the source's
        return false;
    });
    f.ctx.update(0);
    f.ptr(A::Down, {50, 120});
    f.ptr(A::Move, {60, 120});
    REQUIRE(h.started);
    CHECK(f.ctx.dragActive());
    CHECK(h.got == std::vector<A>{A::Down});  // the caller holds the capture: no Cancel, and not the Move
    f.ptr(A::Move, {250, 30});
    CHECK(f.overTexts.back() == "inner");
    f.ptr(A::Up, {250, 30});
    CHECK(f.drops == Actions{DropAction::Move});
    CHECK(h.got == std::vector<A>{A::Down});
}

TEST_CASE("a throwing re-ask at the release leaves the target and ends the drag") {
    Fixture f;
    f.dragToB();
    f.b.setDropHandler({.over = [](const wb::DragEvent&) -> DropAction { throw std::runtime_error("over"); },
                        .leave = [&] { ++f.leaves; },
                        .drop = [&](const wb::DragEvent&, DropAction a) {
                            f.drops.push_back(a);
                            return true;
                        }});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Up, PointerType::Mouse, {251, 30}, 0, 0, 0, {}});
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK(f.leaves == 1);
    CHECK(f.drops.empty());
    CHECK(f.finished == Actions{DropAction::Ignore});
    CHECK_FALSE(f.ctx.dragActive());
    f.ctx.update(0);
    CHECK(preview(f.win) == nullptr);
}

TEST_CASE("a drag with neither label nor icon shows no preview, only the cursor") {
    Fixture f;
    auto& s = place(f.canvas.add<Starter>(), 10, 100, 110, 140);
    f.ctx.update(0);
    f.ptr(A::Down, {50, 120});
    f.ptr(A::Move, {51, 120});
    REQUIRE(f.ctx.dragActive());
    CHECK(preview(f.win) == nullptr);
    CHECK(f.plat.cursor == Cursor::NotAllowed);
    f.ptr(A::Move, {250, 30});
    CHECK(f.plat.cursor == Cursor::Arrow);
    f.ptr(A::Up, {250, 30});
    CHECK(s.got.size() == 2);
}

TEST_CASE("Escape from another window cancels, a repeat does not") {
    Fixture f;
    auto& other = f.ctx.createWindow({.size{100, 100}});
    f.dragToB();
    f.ctx.queueEvent(other.id(), wb::KeyEvent{wb::Key::Escape, true, true, {}});  // a repeat
    f.ctx.update(0);
    CHECK(f.ctx.dragActive());
    f.ctx.queueEvent(other.id(), wb::KeyEvent{wb::Key::Escape, true, false, {}});
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.finished == Actions{DropAction::Ignore});
    CHECK(f.leaves == 1);
}

TEST_CASE("the cursor is restored after Escape and follows the release of the held button") {
    Fixture f;
    place(f.canvas.add<wb::TextField>(), 10, 200, 200, 230);
    f.ctx.update(0);
    f.dragToB();
    f.ptr(A::Move, {350, 200});
    CHECK(f.plat.cursor == Cursor::NotAllowed);
    f.key(wb::Key::Escape);
    CHECK(f.plat.cursor == Cursor::Arrow);  // nothing hovered there
    f.ptr(A::Move, {50, 215});              // the held button's rest of the gesture: ignored
    f.ptr(A::Up, {50, 215});
    CHECK(f.plat.cursor == Cursor::IBeam);  // the release re-hovers the field
}

TEST_CASE("the cursor is restored when the drag's window is destroyed") {
    Fixture f;
    f.ctx.createWindow({.size{100, 100}});
    f.dragToB();
    f.ptr(A::Move, {350, 200});
    REQUIRE(f.plat.cursor == Cursor::NotAllowed);
    f.ctx.destroyWindow(f.win);
    CHECK(f.plat.cursor == Cursor::Arrow);
    CHECK_FALSE(f.ctx.dragActive());
}

// ---- Between windows (Task 7) ----

namespace {

// A drop target that records what each over and drop saw. Accepts Copy and Move.
struct Recorder {
    struct Seen {
        wb::Vec2 pos;
        std::vector<std::string> files;
        std::optional<std::string> text;
        const wb::Widget* source;
        bool fromOs;
        DropAction proposed;
    };
    std::vector<Seen> overs, drops;
    std::vector<DropAction> dropActions;
    int leaves = 0;
    // Answers over; the default accepts what is proposed.
    std::function<DropAction(const wb::DragEvent&)> answer = [](const wb::DragEvent& e) { return e.proposed; };

    static Seen seen(const wb::DragEvent& e) {
        const auto t = e.data.text(wb::kTextFormat);
        return {e.pos,
                std::vector<std::string>(e.data.files().begin(), e.data.files().end()),
                t ? std::optional<std::string>(std::string(*t)) : std::nullopt,
                e.source,
                e.fromOs,
                e.proposed};
    }
    void attach(wb::Widget& w) {
        w.setDropHandler({.over = [this](const wb::DragEvent& e) {
                              overs.push_back(seen(e));
                              return answer(e);
                          },
                          .leave = [this] { ++leaves; },
                          .drop = [this](const wb::DragEvent& e, DropAction a) {
                              drops.push_back(seen(e));
                              dropActions.push_back(a);
                              return true;
                          }});
    }
};

// Fixture plus a second 400 x 300 window whose panel C (10,10)-(110,60) records drops. With
// `positions`, the platform places window 1 at (0, 0) and window 2 at (500, 0).
struct TwoWindows : Fixture {
    wb::Window& win2;
    wb::Canvas& canvas2;
    wb::Panel& c;
    Recorder rec;

    explicit TwoWindows(bool positions = true)
        : win2(ctx.createWindow({.size{400, 300}})), canvas2(win2.root().add<wb::Canvas>()),
          c(place(canvas2.add<wb::Panel>(), 10, 10, 110, 60)) {
        rec.attach(c);
        if (positions) {
            plat.origins = {{win.id(), {0, 0}}, {win2.id(), {500, 0}}};
            plat.sizes = {{win.id(), {400, 300}}, {win2.id(), {400, 300}}};
        }
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("a drag crosses into another window when the platform reports window positions") {
    TwoWindows f;
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    REQUIRE(f.ctx.dragActive());
    CHECK(preview(f.win) != nullptr);
    f.ptr(A::Move, {520, 30});  // window 2's local (20, 30): over C
    REQUIRE_FALSE(f.rec.overs.empty());
    CHECK(f.rec.overs.back().pos.x == 20);
    CHECK(f.rec.overs.back().pos.y == 30);
    CHECK(preview(f.win) == nullptr);
    REQUIRE(preview(f.win2) != nullptr);
    CHECK(preview(f.win2)->tag() != "refused");
    CHECK(preview(f.win2)->bounds().x == 20 + 12);
    CHECK(f.plat.cursor == Cursor::Arrow);
    f.ptr(A::Up, {520, 30});
    REQUIRE(f.rec.drops.size() == 1);
    CHECK(f.rec.drops[0].pos.x == 20);
    CHECK(f.rec.drops[0].source == &f.a);
    CHECK(f.rec.dropActions == Actions{DropAction::Move});
    CHECK(f.finished == Actions{DropAction::Move});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(preview(f.win) == nullptr);
    CHECK(preview(f.win2) == nullptr);
}

TEST_CASE("a cross-window drag also follows its pointer reported by the other window") {
    // A platform that does not capture the pointer reports it to the window under it.
    TwoWindows f;
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    auto ptr2 = [&](A act, wb::Vec2 p) {
        f.ctx.queueEvent(f.win2.id(), wb::PointerEvent{act, PointerType::Mouse, p, 0, 0, 0, {}});
        f.ctx.update(0);
    };
    ptr2(A::Move, {20, 30});
    REQUIRE(f.rec.overs.size() == 1);
    CHECK(f.rec.overs[0].pos.x == 20);
    CHECK(preview(f.win2) != nullptr);
    ptr2(A::Up, {20, 30});
    CHECK(f.rec.dropActions == Actions{DropAction::Move});
    CHECK(f.finished == Actions{DropAction::Move});
    CHECK_FALSE(f.ctx.dragActive());
    // Window 1's capture of the pointer is gone: a new press there works.
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    CHECK(f.ctx.dragActive());
    f.ptr(A::Up, {60, 30});
}

TEST_CASE("a cross-window drag coming back leaves the other window's target") {
    TwoWindows f;
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    f.ptr(A::Move, {520, 30});
    REQUIRE(preview(f.win2) != nullptr);
    f.ptr(A::Move, {250, 30});  // back over B in window 1
    CHECK(f.rec.leaves == 1);
    CHECK(f.overs.size() == 1);
    CHECK(preview(f.win2) == nullptr);
    CHECK(preview(f.win) != nullptr);
    f.ptr(A::Up, {250, 30});
    CHECK(f.drops == Actions{DropAction::Move});
    CHECK(f.rec.drops.empty());
}

TEST_CASE("a cross-window drag scales positions by the user scale") {
    TwoWindows f;
    f.ctx.setUserScale(2);
    f.ctx.update(0);
    // Queued positions are platform logical units: layout (50, 30) on panel A is (100, 60).
    f.ptr(A::Down, {100, 60});
    f.ptr(A::Move, {120, 60});
    f.ptr(A::Move, {520, 30});  // screen (520, 30): window 2's local (10, 15) in layout units
    REQUIRE_FALSE(f.rec.overs.empty());
    CHECK(f.rec.overs.back().pos.x == 10);
    CHECK(f.rec.overs.back().pos.y == 15);
    f.ptr(A::Up, {520, 30});
    CHECK(f.rec.drops.size() == 1);
}

TEST_CASE("without window positions a drag stays in its window") {
    TwoWindows f(false);
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    f.ptr(A::Move, {520, 30});
    CHECK(f.rec.overs.empty());
    CHECK(preview(f.win) != nullptr);
    CHECK(preview(f.win2) == nullptr);
    CHECK(f.plat.cursor == Cursor::NotAllowed);
    f.ptr(A::Up, {520, 30});
    CHECK(f.rec.drops.empty());
    CHECK(f.finished == Actions{DropAction::Ignore});
}

TEST_CASE("closing the window under a cross-window drag ends it safely") {
    TwoWindows f;
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    f.ptr(A::Move, {520, 30});
    REQUIRE(preview(f.win2) != nullptr);
    REQUIRE(f.rec.overs.size() == 1);
    SUBCASE("the window under the pointer: the drag goes on in its own window, with no target") {
        f.ctx.destroyWindow(f.win2);
        CHECK(f.ctx.dragActive());
        CHECK(f.rec.leaves == 0);  // destroyed with its window: forgotten, never told
        f.ctx.update(0);
        REQUIRE(preview(f.win) != nullptr);
        CHECK(preview(f.win)->tag() == "refused");
        CHECK(f.plat.cursor == Cursor::NotAllowed);
        f.ptr(A::Move, {525, 30});  // over where window 2 was: nothing
        f.ptr(A::Up, {525, 30});
        CHECK_FALSE(f.ctx.dragActive());
        CHECK(f.finished == Actions{DropAction::Ignore});
        CHECK(preview(f.win) == nullptr);
    }
    SUBCASE("the drag's own window: cancelled") {
        f.ctx.destroyWindow(f.win);
        CHECK_FALSE(f.ctx.dragActive());
        CHECK(f.finished == Actions{DropAction::Ignore});
        CHECK(f.rec.leaves == 1);
        CHECK(f.rec.drops.empty());
        f.ctx.update(0);
        CHECK(preview(f.win2) == nullptr);
    }
}

// ---- Drops from the OS (Task 7) ----

namespace {

// Fixture plus an OS-drop recorder on B (which keeps its Fixture handler otherwise unused here).
struct OsFixture : Fixture {
    Recorder rec;
    OsFixture() {
        rec.attach(b);
        ctx.update(0);
    }
    void os(wb::OsDropAction act, wb::Vec2 p = {}, std::string data = {}) {
        ctx.queueEvent(win.id(), wb::OsDropEvent{act, p, std::move(data)});
        ctx.update(0);
    }
};

using Files = std::vector<std::string>;
using OA = wb::OsDropAction;

}  // namespace

TEST_CASE("an OS file drop reaches the target under the pointer with the files") {
    OsFixture f;
    f.os(OA::Begin);
    CHECK(f.ctx.dragActive());
    f.os(OA::Move, {250, 30});
    REQUIRE(f.rec.overs.size() == 1);
    CHECK(f.rec.overs[0].fromOs);
    CHECK(f.rec.overs[0].files.empty());  // the files are named only at the drop
    CHECK(f.rec.overs[0].source == nullptr);
    CHECK(f.rec.overs[0].proposed == DropAction::Copy);
    CHECK(preview(f.win) == nullptr);  // the OS shows the drag
    f.os(OA::File, {250, 30}, "a.png");
    f.os(OA::File, {250, 30}, "b.png");
    CHECK(f.rec.drops.empty());
    f.os(OA::Complete, {250, 30});
    REQUIRE(f.rec.overs.size() >= 2);
    CHECK(f.rec.overs.back().files == Files{"a.png", "b.png"});  // asked again with the files (P24)
    REQUIRE(f.rec.drops.size() == 1);
    CHECK(f.rec.drops[0].files == Files{"a.png", "b.png"});
    CHECK(f.rec.drops[0].fromOs);
    CHECK(f.rec.drops[0].source == nullptr);
    CHECK(f.rec.drops[0].pos.x == 250);
    CHECK(f.rec.dropActions == Actions{DropAction::Copy});
    CHECK(f.rec.leaves == 0);
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("an OS drop's positions are scaled like a pointer's") {
    OsFixture f;
    f.ctx.setUserScale(2);
    f.ctx.update(0);
    f.os(OA::Begin);
    f.os(OA::Move, {500, 60});  // layout (250, 30): over B
    REQUIRE(f.rec.overs.size() == 1);
    CHECK(f.rec.overs[0].pos.x == 250);
    CHECK(f.rec.overs[0].pos.y == 30);
    f.os(OA::File, {500, 60}, "x");
    f.os(OA::Complete, {500, 60});
    CHECK(f.rec.drops.size() == 1);
}

TEST_CASE("an OS text drop sets text/plain") {
    OsFixture f;
    f.os(OA::Begin);
    f.os(OA::Move, {250, 30});
    f.os(OA::Text, {250, 30}, "some text");
    f.os(OA::Complete, {250, 30});
    REQUIRE(f.rec.drops.size() == 1);
    CHECK(f.rec.drops[0].text == std::optional<std::string>{"some text"});
    CHECK(f.rec.drops[0].files.empty());
    CHECK(f.rec.dropActions == Actions{DropAction::Copy});
}

TEST_CASE("a text-only target refuses an OS file drop at Complete") {
    OsFixture f;
    f.rec.answer = [](const wb::DragEvent& e) {
        if (e.data.has(wb::kTextFormat)) return DropAction::Copy;
        // Before the drop an OS drag carries nothing yet: accepted for now.
        return e.fromOs && e.data.formats().empty() ? DropAction::Copy : DropAction::Ignore;
    };
    f.os(OA::Begin);
    f.os(OA::Move, {250, 30});
    REQUIRE(f.rec.overs.size() == 1);
    f.os(OA::File, {250, 30}, "a.png");
    f.os(OA::Complete, {250, 30});
    CHECK(f.rec.overs.size() == 2);
    CHECK(f.rec.drops.empty());
    CHECK(f.rec.leaves == 1);
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("an OS drop over nothing is ignored") {
    OsFixture f;
    f.os(OA::Begin);
    f.os(OA::Move, {350, 200});
    f.os(OA::File, {350, 200}, "a.png");
    f.os(OA::Complete, {350, 200});
    CHECK(f.rec.overs.empty());
    CHECK(f.rec.drops.empty());
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.plat.cursor == Cursor::Arrow);  // the OS owns the cursor: never set
}

TEST_CASE("an OS drag that leaves without dropping ends with no drop") {
    OsFixture f;
    f.os(OA::Begin);
    f.os(OA::Move, {250, 30});
    REQUIRE(f.rec.overs.size() == 1);
    f.os(OA::Complete, {250, 30});  // nothing was dropped (the drag left the window)
    CHECK(f.rec.drops.empty());
    CHECK(f.rec.leaves == 1);
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("an OS drop during an in-app drag is ignored") {
    OsFixture f;
    f.dragToB();
    REQUIRE(f.ctx.dragActive());
    const std::size_t overs = f.rec.overs.size();
    f.os(OA::Begin);
    f.os(OA::Move, {250, 30});
    f.os(OA::File, {250, 30}, "a.png");
    f.os(OA::Complete, {250, 30});
    CHECK(f.ctx.dragActive());
    CHECK(f.rec.overs.size() == overs);
    CHECK(f.rec.drops.empty());
    for (const auto& s : f.rec.overs) CHECK_FALSE(s.fromOs);
    f.ptr(A::Up, {250, 30});
    REQUIRE(f.rec.drops.size() == 1);
    CHECK_FALSE(f.rec.drops[0].fromOs);
    CHECK(f.rec.drops[0].files.empty());
    CHECK(f.finished == Actions{DropAction::Move});
}

TEST_CASE("an OS drop ends safely when its window closes or cancelDrag runs") {
    SUBCASE("the window closes") {
        OsFixture f;
        f.ctx.createWindow({.size{100, 100}});
        f.os(OA::Begin);
        f.os(OA::Move, {250, 30});
        f.ctx.destroyWindow(f.win);
        CHECK_FALSE(f.ctx.dragActive());
        CHECK(f.rec.leaves == 1);
        f.ctx.update(0);
    }
    SUBCASE("cancelDrag, then the rest of the OS drag is ignored") {
        OsFixture f;
        f.os(OA::Begin);
        f.os(OA::Move, {250, 30});
        f.ctx.cancelDrag();
        CHECK_FALSE(f.ctx.dragActive());
        CHECK(f.rec.leaves == 1);
        f.os(OA::Move, {250, 30});
        f.os(OA::File, {250, 30}, "a.png");
        f.os(OA::Complete, {250, 30});
        CHECK(f.rec.overs.size() == 1);
        CHECK(f.rec.drops.empty());
        CHECK_FALSE(f.ctx.dragActive());
    }
    SUBCASE("Escape does not cancel it: the OS owns that drag") {
        OsFixture f;
        f.os(OA::Begin);
        f.os(OA::Move, {250, 30});
        f.key(wb::Key::Escape);
        CHECK(f.ctx.dragActive());
        f.os(OA::File, {250, 30}, "a.png");
        f.os(OA::Complete, {250, 30});
        CHECK(f.rec.drops.size() == 1);
    }
}

TEST_CASE("an OsDropEvent never reaches the focused widget") {
    struct Field : wb::TextField {
        int osDrops = 0;
        bool handleEvent(const wb::Event& e) override {
            if (std::holds_alternative<wb::OsDropEvent>(e)) ++osDrops;
            return wb::TextField::handleEvent(e);
        }
    };
    OsFixture f;
    auto& field = place(f.canvas.add<Field>(), 10, 200, 210, 230);
    field.setDropEnabled(false);  // its own text drop is test_text_drag_drop.cpp's
    f.ctx.update(0);
    field.focus();
    REQUIRE(field.hasFocus());
    f.os(OA::Begin);
    f.os(OA::Move, {50, 215});
    f.os(OA::Text, {50, 215}, "dropped");
    f.os(OA::Complete, {50, 215});
    f.os(OA::Begin);
    f.os(OA::Move, {250, 30});
    f.os(OA::File, {250, 30}, "a.png");
    f.os(OA::Complete, {250, 30});
    CHECK(field.osDrops == 0);
    CHECK(field.text().empty());
    CHECK(f.rec.drops.size() == 1);
}

TEST_CASE("an OS drag near a scroll area edge auto-scrolls it") {
    OsFixture f;
    auto& area = place(f.canvas.add<wb::ScrollArea>(), 10, 100, 390, 290);
    auto& content = area.add<wb::Panel>();
    content.layout().preferred = wb::Size{100, 2000};
    f.ctx.update(0);
    f.os(OA::Begin);
    f.os(OA::Move, {200, 200});  // the middle: no scroll
    for (int i = 0; i < 5; ++i) f.ctx.update(1.0 / 60);
    CHECK(area.scrollOffset().y == 0);
    f.os(OA::Move, {200, 285});  // 5 from the bottom edge
    for (int i = 0; i < 10; ++i) f.ctx.update(1.0 / 60);
    const float down = area.scrollOffset().y;
    CHECK(down > 50);
    f.os(OA::Complete, {200, 285});  // left without dropping: the steps stop
    CHECK_FALSE(f.ctx.dragActive());
    for (int i = 0; i < 5; ++i) f.ctx.update(1.0 / 60);
    CHECK(area.scrollOffset().y == down);
}

// ---- Final review (Layer 2b-2) ----

TEST_CASE("a cross-window drag maps through one desktop space with each window's own scale") {
    // Window 1 on a 100 % display at desktop (0, 0); window 2 on a 150 % display at desktop
    // (1920, 0), where the desktop space counts pixels (SDL on Windows): 1.5 desktop units per
    // logical unit of window 2.
    TwoWindows f;
    f.plat.origins = {{f.win.id(), {0, 0}}, {f.win2.id(), {1920, 0}}};
    f.plat.sizes = {{f.win.id(), {400, 300}}, {f.win2.id(), {600, 450}}};
    f.plat.scales = {{f.win.id(), 1.0f}, {f.win2.id(), 1.5f}};
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    REQUIRE(f.ctx.dragActive());
    // Window 1's local (1950, 30) is desktop (1950, 30): window 2's local (20, 20), on C.
    f.ptr(A::Move, {1950, 30});
    REQUIRE_FALSE(f.rec.overs.empty());
    CHECK(f.rec.overs.back().pos.x == doctest::Approx(20));
    CHECK(f.rec.overs.back().pos.y == doctest::Approx(20));
    REQUIRE(preview(f.win2) != nullptr);
    // Desktop (1920 + 150 * 1.5, 30) is window 2's local (150, 20): past C, nothing there.
    f.ptr(A::Move, {1920 + 225, 30});
    CHECK(f.rec.leaves == 1);
    f.ptr(A::Move, {1950, 30});
    f.ptr(A::Up, {1950, 30});
    REQUIRE(f.rec.drops.size() == 1);
    CHECK(f.rec.drops[0].pos.x == doctest::Approx(20));
    CHECK(f.rec.drops[0].pos.y == doctest::Approx(20));
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].action == DropAction::Move);
    CHECK(f.results[0].window == &f.win2);
    REQUIRE(f.results[0].desktopPos);
    CHECK(f.results[0].desktopPos->x == doctest::Approx(1950));
    CHECK(f.results[0].desktopPos->y == doctest::Approx(30));
}

TEST_CASE("a cross-window drag reported by a scaled window maps back to the origin's units") {
    // The pointer reported by window 2 (a platform that does not capture it), scaled 2 desktop
    // units per logical unit; window 1 at scale 1. Coming back over window 1 lands on B.
    TwoWindows f;
    f.plat.origins = {{f.win.id(), {0, 0}}, {f.win2.id(), {1000, 0}}};
    f.plat.sizes = {{f.win.id(), {400, 300}}, {f.win2.id(), {800, 600}}};
    f.plat.scales = {{f.win2.id(), 2.0f}};
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    auto ptr2 = [&](A act, wb::Vec2 p) {
        f.ctx.queueEvent(f.win2.id(), wb::PointerEvent{act, PointerType::Mouse, p, 0, 0, 0, {}});
        f.ctx.update(0);
    };
    ptr2(A::Move, {20, 20});
    REQUIRE(f.rec.overs.size() == 1);
    CHECK(f.rec.overs[0].pos.x == doctest::Approx(20));
    // Window 2's local (-375, 15) is desktop (250, 30): window 1's (250, 30), over B.
    ptr2(A::Move, {-375, 15});
    REQUIRE_FALSE(f.overs.empty());
    ptr2(A::Up, {-375, 15});
    CHECK(f.drops == Actions{DropAction::Move});
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].window == &f.win);
}

TEST_CASE("finished learns the window the drag ended over, or none outside every window") {
    Fixture f;
    SUBCASE("dropped on B: its window; no desktop point without window positions") {
        f.dragToB();
        f.ptr(A::Up, {250, 30});
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].action == DropAction::Move);
        CHECK(f.results[0].window == &f.win);
        CHECK_FALSE(f.results[0].desktopPos);
    }
    SUBCASE("released outside the window (a capturing platform reports it to the origin)") {
        f.dragToB();
        f.ptr(A::Move, {450, 30});
        f.ptr(A::Up, {450, 30});
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].action == DropAction::Ignore);
        CHECK(f.results[0].window == nullptr);
    }
    SUBCASE("cancelled with Escape over the window: that window") {
        f.dragToB();
        f.key(wb::Key::Escape);
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].action == DropAction::Ignore);
        CHECK(f.results[0].window == &f.win);
    }
}

TEST_CASE("with window positions a release outside every window has its desktop point") {
    TwoWindows f;
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    f.ptr(A::Move, {450, 30});  // between the windows
    f.ptr(A::Up, {450, 30});
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].action == DropAction::Ignore);
    CHECK(f.results[0].window == nullptr);
    REQUIRE(f.results[0].desktopPos);
    CHECK(f.results[0].desktopPos->x == doctest::Approx(450));
    // No window: pos is in the origin window's units.
    CHECK_FALSE(f.results[0].cancelled);
    CHECK(f.results[0].pos.x == doctest::Approx(450));
    CHECK(f.results[0].pos.y == doctest::Approx(30));
}

TEST_CASE("a release over nothing in another window reports that window's point") {
    TwoWindows f;
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    f.ptr(A::Move, {700, 200});  // window 2, (200, 200), over nothing
    f.ptr(A::Up, {700, 200});
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].window == &f.win2);
    CHECK(f.results[0].pos.x == doctest::Approx(200));
    CHECK(f.results[0].pos.y == doctest::Approx(200));
}

TEST_CASE("without window positions a release reported by another window ends the drag") {
    TwoWindows f(false);
    auto ptr2 = [&](A act, wb::Vec2 p) {
        f.ctx.queueEvent(f.win2.id(), wb::PointerEvent{act, PointerType::Mouse, p, 0, 0, 0, {}});
        f.ctx.update(0);
    };
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    REQUIRE(f.ctx.dragActive());
    SUBCASE("an Up") {
        ptr2(A::Move, {20, 30});  // not the session's without positions: an ordinary hover Move
        CHECK(f.ctx.dragActive());
        CHECK(f.rec.overs.empty());
        ptr2(A::Up, {20, 30});
        CHECK_FALSE(f.ctx.dragActive());
        CHECK(f.rec.drops.empty());
        CHECK(f.finished == Actions{DropAction::Ignore});
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].window == &f.win2);
    }
    SUBCASE("a Cancel") {
        ptr2(A::Cancel, {20, 30});
        CHECK_FALSE(f.ctx.dragActive());
        CHECK(f.finished == Actions{DropAction::Ignore});
    }
    CHECK(preview(f.win) == nullptr);
    // Window 1's dropped capture is gone: a new press there drags again.
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    CHECK(f.ctx.dragActive());
    f.ptr(A::Move, {250, 30});
    f.ptr(A::Up, {250, 30});
    CHECK(f.drops == Actions{DropAction::Move});
}

TEST_CASE("Android Back and gamepad B cancel a drag like Escape") {
    Fixture f;
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Item", [] {});
    f.dragToB();
    REQUIRE(f.ctx.dragActive());
    menu.openAt(f.canvas, {300, 200});
    f.ctx.update(0);
    REQUIRE(menu.isOpen());
    SUBCASE("Back") {
        f.key(wb::Key::Back);
    }
    SUBCASE("gamepad B") {
        f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::B, true});
        f.ctx.update(0);
    }
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.finished == Actions{DropAction::Ignore});
    CHECK(f.leaves == 1);
    CHECK(menu.isOpen());  // consumed by the drag: the popup stays
    f.key(wb::Key::Back);
    CHECK_FALSE(menu.isOpen());
}

TEST_CASE("a drag over a window with an open modal Dialog reaches only targets inside it") {
    TwoWindows f;
    auto& dialog = f.win2.overlay().add<wb::Dialog>("Drop");
    auto& inside = dialog.add<wb::Button>("inside");
    Recorder in;
    in.attach(inside);
    dialog.open();
    f.ctx.update(0);
    REQUIRE(f.win2.modal() == &dialog);
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, {520, 30});  // window 2's C, behind the dialog's scrim: refused
    CHECK(f.rec.overs.empty());
    CHECK(f.plat.cursor == Cursor::NotAllowed);
    const wb::Rect r = inside.bounds();
    const wb::Vec2 p{500 + r.x + r.w * 0.5f, r.y + r.h * 0.5f};
    f.ptr(A::Move, p);
    REQUIRE(in.overs.size() == 1);
    CHECK(f.plat.cursor == Cursor::Arrow);
    f.ptr(A::Up, p);
    CHECK(in.drops.size() == 1);
    CHECK(f.rec.drops.empty());
    CHECK(f.finished == Actions{DropAction::Move});
    CHECK(dialog.isOpen());
}

TEST_CASE("a drag goes on while a Menu is open, Escape cancels the drag first and the menu stays") {
    Fixture f;
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Item", [] {});
    f.dragToB();
    REQUIRE(f.ctx.dragActive());
    // A menu opened mid-drag (from code, or the context-menu key) takes no part in the drag.
    menu.openAt(f.canvas, {300, 200});
    f.ctx.update(0);
    REQUIRE(menu.isOpen());
    f.ptr(A::Move, {60, 30});
    f.ptr(A::Move, {260, 30});  // B is still the target
    CHECK(f.overs.size() >= 2);
    CHECK(f.plat.cursor == Cursor::Arrow);
    SUBCASE("the drop works") {
        f.ptr(A::Up, {260, 30});
        CHECK(f.drops == Actions{DropAction::Move});
        CHECK(menu.isOpen());
    }
    SUBCASE("Escape cancels the drag, not the menu; the next Escape closes the menu") {
        f.key(wb::Key::Escape);
        CHECK_FALSE(f.ctx.dragActive());
        CHECK(f.finished == Actions{DropAction::Ignore});
        CHECK(menu.isOpen());
        f.key(wb::Key::Escape);
        CHECK_FALSE(menu.isOpen());
    }
}

TEST_CASE("finished reports cancelled for Escape and the window point for a release over nothing") {
    Fixture f;
    SUBCASE("Escape: cancelled") {
        f.dragToB();
        f.key(wb::Key::Escape);
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].cancelled);
        CHECK(f.results[0].action == DropAction::Ignore);
        CHECK(f.results[0].pos == wb::Vec2{250, 30});
    }
    SUBCASE("released over nothing: not cancelled, the window point") {
        f.dragToB();
        f.ptr(A::Move, {300, 40});
        f.ptr(A::Up, {300, 40});
        REQUIRE(f.results.size() == 1);
        CHECK_FALSE(f.results[0].cancelled);
        CHECK(f.results[0].action == DropAction::Ignore);
        CHECK(f.results[0].pos == wb::Vec2{300, 40});
        CHECK(f.results[0].window == &f.win);
    }
    SUBCASE("released outside the window: no window, the point in the origin window's units") {
        f.dragToB();
        f.ptr(A::Move, {-50, 40});
        f.ptr(A::Up, {-50, 40});
        REQUIRE(f.results.size() == 1);
        CHECK_FALSE(f.results[0].cancelled);
        CHECK(f.results[0].window == nullptr);
        CHECK(f.results[0].pos == wb::Vec2{-50, 40});
    }
    SUBCASE("a drop: neither cancelled nor elsewhere") {
        f.dragToB();
        f.ptr(A::Up, {250, 30});
        REQUIRE(f.results.size() == 1);
        CHECK_FALSE(f.results[0].cancelled);
        CHECK(f.results[0].action == DropAction::Move);
        CHECK(f.results[0].pos == wb::Vec2{250, 30});
    }
    SUBCASE("a pointer Cancel and cancelDrag: cancelled") {
        f.dragToB();
        f.ptr(A::Cancel, {250, 30});
        f.dragToB();
        f.ctx.cancelDrag();
        REQUIRE(f.results.size() == 2);
        CHECK(f.results[0].cancelled);
        CHECK(f.results[1].cancelled);
    }
}

namespace {
// Answers windowAt with a forced id (a Preview window) wherever that window's rect holds the
// point, as a platform that does not skip Preview windows would.
struct PreviewUnderPointerPlatform : wb::test::FakePlatform {
    std::optional<wb::WindowId> forced;
    std::optional<wb::WindowId> windowAt(wb::Vec2 p) override {
        if (forced) {
            const auto o = origins.find(*forced);
            const auto s = sizes.find(*forced);
            if (o != origins.end() && s != sizes.end() &&
                wb::Rect{o->second.x, o->second.y, s->second.w, s->second.h}.contains(p))
                return forced;
        }
        return FakePlatform::windowAt(p);
    }
};
}  // namespace

TEST_CASE("a preview window is never a drop target even under the pointer") {
    PreviewUnderPointerPlatform plat;  // outlives the Context
    TwoWindows f;
    plat.origins = f.plat.origins;
    plat.sizes = f.plat.sizes;
    f.ctx.setPlatform(&plat);
    auto& ghost = f.ctx.createWindow({.size{900, 300}, .detached = true, .kind = wb::WindowKind::Preview});
    auto& ghostCanvas = ghost.root().add<wb::Canvas>();
    Recorder ghostRec;
    // A drop handler that would accept anything, covering the whole ghost.
    ghostRec.attach(place(ghostCanvas.add<wb::Panel>(), 0, 0, 900, 300));
    plat.origins[ghost.id()] = {0, 0};
    plat.sizes[ghost.id()] = {900, 300};
    plat.forced = ghost.id();
    f.ctx.update(0);
    SUBCASE("over another window: no target there, and none in the ghost") {
        f.ptr(A::Down, {50, 30});
        f.ptr(A::Move, {60, 30});
        REQUIRE(f.ctx.dragActive());
        f.ptr(A::Move, {520, 30});  // window 2's C, under the ghost
        CHECK(ghostRec.overs.empty());
        CHECK(preview(ghost) == nullptr);
        f.ptr(A::Up, {520, 30});
        CHECK(ghostRec.drops.empty());
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].window != &ghost);
    }
    SUBCASE("over the origin window: its own target below the ghost") {
        f.dragToB();
        CHECK(ghostRec.overs.empty());
        CHECK(preview(ghost) == nullptr);
        REQUIRE_FALSE(f.overs.empty());
        f.ptr(A::Up, {250, 30});
        CHECK(ghostRec.drops.empty());
        CHECK(f.drops.size() == 1);
        CHECK(f.finished == Actions{DropAction::Move});
    }
    f.ctx.setPlatform(nullptr);
}

// ---- Outside every window, pointer capture, sticky drags (Layer 2c-2) ----

namespace {

// The Context's Preview window (a drag's ghost), or null.
wb::Window* ghostWindow(wb::Context& ctx) {
    for (wb::Window* w : ctx.windows())
        if (w->kind() == wb::WindowKind::Preview) return w;
    return nullptr;
}

// The DragPreview filling a ghost window's root, or null.
wb::Widget* ghostPreview(wb::Window& w) {
    for (const auto& c : w.root().children())
        if (c->typeName() == "DragPreview") return c.get();
    return nullptr;
}

bool contains(const std::vector<wb::WindowId>& v, wb::WindowId id) {
    return std::find(v.begin(), v.end(), id) != v.end();
}

// TwoWindows whose platform can show and move preview windows.
struct GhostWindows : TwoWindows {
    GhostWindows() {
        plat.caps.previewWindows = true;
        plat.caps.moveWindows = true;
    }
    // Presses A and drags it out of window 1 to the desktop point `out`, between the windows.
    void dragOut(wb::Vec2 out = {450, 100}) {
        ptr(A::Down, {50, 30});
        ptr(A::Move, {60, 30});
        ptr(A::Move, out);
    }
};

// A Panel that records every pointer action its handleEvent is given (and consumes none).
struct EventLog : wb::Panel {
    std::vector<A> got;
    bool handleEvent(const wb::Event& e) override {
        if (auto* p = std::get_if<wb::PointerEvent>(&e)) got.push_back(p->action);
        return wb::Panel::handleEvent(e);
    }
};

// TwoWindows without window positions (the Wayland pick mode) and a recording target T at
// (150,100)-(250,150) in window 2, whose events are logged.
struct StickyWindows : TwoWindows {
    EventLog& t;
    Recorder trec;
    StickyWindows() : TwoWindows(false), t(place(canvas2.add<EventLog>(), 150, 100, 250, 150)) {
        trec.attach(t);
        ctx.update(0);
    }
    void ptr2(A act, wb::Vec2 p, int button = 0, PointerType type = PointerType::Mouse, std::uint64_t id = 0) {
        ctx.queueEvent(win2.id(), wb::PointerEvent{act, type, p, button, id, 0, {}});
        ctx.update(0);
    }
    void ptr1(A act, wb::Vec2 p, int button = 0, PointerType type = PointerType::Mouse, std::uint64_t id = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{act, type, p, button, id, 0, {}});
        ctx.update(0);
    }
    // Starts a sticky drag of A's data, as the pick mode would.
    bool startSticky() {
        wb::DragData d;
        d.setText(str(wb::kTextFormat), "picked");
        wb::DragOptions o;
        o.label = "picked";
        o.finished = [this](const wb::DragResult& r) {
            finished.push_back(r.action);
            results.push_back(r);
        };
        return ctx.startStickyDrag(a, std::move(d), std::move(o));
    }
};

}  // namespace

TEST_CASE("a drag outside every window shows its preview in a preview window that follows the pointer") {
    GhostWindows f;
    f.previewSize = wb::Size{120, 80};
    f.dragOut();
    REQUIRE(f.ctx.dragActive());
    REQUIRE(f.plat.previews.size() == 1);
    const wb::WindowId g1 = f.plat.previews[0];
    const wb::WindowDesc& d = f.plat.createdDescs.back();
    CHECK(d.kind == wb::WindowKind::Preview);
    CHECK(d.detached);
    REQUIRE(d.desktopPos);
    CHECK(d.desktopPos->x == doctest::Approx(462));  // the pointer plus 12 right, 16 down
    CHECK(d.desktopPos->y == doctest::Approx(116));
    CHECK(d.size.w == doctest::Approx(120));
    CHECK(d.size.h == doctest::Approx(80));
    wb::Window* ghost = ghostWindow(f.ctx);
    REQUIRE(ghost != nullptr);
    CHECK(ghost->id() == g1);
    REQUIRE(ghostPreview(*ghost) != nullptr);
    CHECK(preview(f.win) == nullptr);  // the overlay preview gives way to the window
    CHECK(preview(f.win2) == nullptr);
    f.ptr(A::Move, {455, 110});
    REQUIRE(f.plat.moves.size() == 1);
    CHECK(f.plat.moves[0].first == g1);
    CHECK(f.plat.moves[0].second.x == doctest::Approx(467));
    CHECK(f.plat.moves[0].second.y == doctest::Approx(126));
    CHECK(f.plat.previews.size() == 1);  // moved, not re-created
    f.ptr(A::Move, {250, 30});  // back inside window 1, over B
    CHECK(contains(f.plat.destroyed, g1));
    CHECK(ghostWindow(f.ctx) == nullptr);
    REQUIRE(preview(f.win) != nullptr);
    CHECK(preview(f.win)->tag() != "refused");
    f.ptr(A::Move, {450, 100});  // out again: a new preview window
    REQUIRE(f.plat.previews.size() == 2);
    const wb::WindowId g2 = f.plat.previews[1];
    f.key(wb::Key::Escape);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(contains(f.plat.destroyed, g2));
    CHECK(ghostWindow(f.ctx) == nullptr);
    CHECK(preview(f.win) == nullptr);
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].cancelled);
}

TEST_CASE("right to left the preview window is at the left of the pointer") {
    GhostWindows f;
    f.a.setLayoutDirection(wb::LayoutDirection::RightToLeft);  // the source's direction counts
    f.ctx.setUserScale(2);
    f.previewSize = wb::Size{60, 40};
    f.ctx.update(0);
    f.ptr(A::Down, {100, 60});
    f.ptr(A::Move, {120, 60});
    f.ptr(A::Move, {450, 100});
    REQUIRE(f.plat.previews.size() == 1);
    const wb::WindowDesc& d = f.plat.createdDescs.back();
    CHECK(d.size.w == doctest::Approx(120));
    REQUIRE(d.desktopPos);
    CHECK(d.desktopPos->x == doctest::Approx(450 - 24 - 120));
    REQUIRE(ghostWindow(f.ctx) != nullptr);
    REQUIRE(ghostPreview(*ghostWindow(f.ctx)) != nullptr);
    CHECK(ghostPreview(*ghostWindow(f.ctx))->layoutDirection() == wb::LayoutDirection::RightToLeft);
    CHECK(d.desktopPos->y == doctest::Approx(100 + 32));
    f.ptr(A::Move, {455, 110});
    REQUIRE(f.plat.moves.size() == 1);
    CHECK(f.plat.moves[0].second.x == doctest::Approx(455 - 24 - 120));
    CHECK(f.plat.moves[0].second.y == doctest::Approx(110 + 32));
}

TEST_CASE("the preview window defaults to the in-window preview's size and scales with the user scale") {
    GhostWindows f;
    f.dragOut({450, 100});
    REQUIRE(f.plat.previews.size() == 1);
    wb::Window* ghost = ghostWindow(f.ctx);
    REQUIRE(ghost != nullptr);
    const wb::WindowDesc& d = f.plat.createdDescs.back();
    CHECK(d.size.w > 0);
    CHECK(d.size.h > 0);
    f.ptr(A::Move, {250, 30});
    REQUIRE(preview(f.win) != nullptr);
    f.ctx.update(0);
    CHECK(d.size.w == doctest::Approx(preview(f.win)->bounds().w));
    CHECK(d.size.h == doctest::Approx(preview(f.win)->bounds().h));
    f.ptr(A::Up, {250, 30});
    // With a user scale the window's size is the layout size times it, and the offset is in
    // desktop units of the pointer's window.
    f.ctx.setUserScale(2);
    f.previewSize = wb::Size{100, 50};
    f.ctx.update(0);
    f.ptr(A::Down, {100, 60});
    f.ptr(A::Move, {120, 60});
    f.ptr(A::Move, {450, 100});
    REQUIRE(f.plat.previews.size() == 2);
    const wb::WindowDesc& d2 = f.plat.createdDescs.back();
    CHECK(d2.size.w == doctest::Approx(200));
    CHECK(d2.size.h == doctest::Approx(100));
    REQUIRE(d2.desktopPos);
    CHECK(d2.desktopPos->x == doctest::Approx(450 + 24));
    CHECK(d2.desktopPos->y == doctest::Approx(100 + 32));
    f.ptr(A::Up, {450, 100});
}

TEST_CASE("without preview windows a drag outside shows no OS preview") {
    TwoWindows f;
    SUBCASE("no preview windows") { f.plat.caps.moveWindows = true; }
    SUBCASE("no moves") { f.plat.caps.previewWindows = true; }
    SUBCASE("no multiple windows") {
        f.plat.caps.previewWindows = true;
        f.plat.caps.moveWindows = true;
        f.plat.multi = false;
    }
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    f.ptr(A::Move, {450, 100});
    f.ptr(A::Move, {455, 100});
    CHECK(f.plat.previews.empty());
    CHECK(ghostWindow(f.ctx) == nullptr);
    CHECK(f.plat.moves.empty());
    CHECK(preview(f.win) != nullptr);  // 2b-2: the overlay preview, outside the window's area
    f.ptr(A::Up, {455, 100});
    CHECK(f.finished == Actions{DropAction::Ignore});
}

TEST_CASE("a false moveWindow still keeps the preview window") {
    // SDL's offscreen driver answers false for a move it applies anyway: not "no OS preview".
    struct NoMoveAnswer : wb::test::FakePlatform {
        bool moveWindow(wb::WindowId id, wb::Vec2 p) override {
            FakePlatform::moveWindow(id, p);
            return false;
        }
    };
    NoMoveAnswer plat;  // outlives the Context
    GhostWindows f;
    plat.origins = f.plat.origins;
    plat.sizes = f.plat.sizes;
    plat.caps = f.plat.caps;
    f.ctx.setPlatform(&plat);
    f.dragOut();
    REQUIRE(plat.previews.size() == 1);
    f.ptr(A::Move, {455, 100});
    f.ptr(A::Move, {460, 100});
    CHECK(plat.moves.size() == 2);
    CHECK(plat.previews.size() == 1);
    CHECK(ghostWindow(f.ctx) != nullptr);
    f.ptr(A::Up, {460, 100});
    CHECK(ghostWindow(f.ctx) == nullptr);
    f.ctx.setPlatform(nullptr);
}

TEST_CASE("the session captures the pointer when the platform can and releases it at the end") {
    Fixture f;
    SUBCASE("with pointer capture") {
        f.plat.caps.pointerCapture = true;
        f.dragToB();
        CHECK(f.plat.captureCalls == std::vector<std::pair<wb::WindowId, bool>>{{f.win.id(), true}});
        f.ptr(A::Up, {250, 30});
        CHECK(f.plat.captureCalls ==
              std::vector<std::pair<wb::WindowId, bool>>{{f.win.id(), true}, {f.win.id(), false}});
        // Escape also releases it.
        f.dragToB();
        f.key(wb::Key::Escape);
        CHECK(f.plat.captureCalls.size() == 4);
        CHECK(f.plat.captureCalls.back() == std::pair<wb::WindowId, bool>{f.win.id(), false});
    }
    SUBCASE("without it: never asked") {
        f.dragToB();
        f.ptr(A::Up, {250, 30});
        CHECK(f.plat.captureCalls.empty());
    }
    SUBCASE("a refused capture is not released") {
        struct Refusing : wb::test::FakePlatform {
            bool setPointerCapture(wb::WindowId id, bool on) override {
                FakePlatform::setPointerCapture(id, on);
                if (on) throw std::runtime_error("no capture");
                return false;
            }
        };
        Refusing plat;
        plat.caps.pointerCapture = true;
        f.ctx.setPlatform(&plat);
        f.dragToB();
        CHECK(f.ctx.dragActive());
        f.ptr(A::Up, {250, 30});
        CHECK(plat.captureCalls == std::vector<std::pair<wb::WindowId, bool>>{{f.win.id(), true}});
        CHECK(f.finished == Actions{DropAction::Move});
        f.ctx.setPlatform(&f.plat);
    }
}

TEST_CASE("finished reports the desktop point for a release outside every window") {
    GhostWindows f;
    f.dragOut();
    REQUIRE(ghostWindow(f.ctx) != nullptr);
    f.ptr(A::Up, {450, 100});
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].window == nullptr);
    REQUIRE(f.results[0].desktopPos);
    CHECK(f.results[0].desktopPos->x == doctest::Approx(450));
    CHECK(f.results[0].desktopPos->y == doctest::Approx(100));
    CHECK_FALSE(f.results[0].cancelled);
    CHECK(f.results[0].action == DropAction::Ignore);
    CHECK(ghostWindow(f.ctx) == nullptr);
    CHECK(f.plat.destroyed.size() == 1);
}

TEST_CASE("a preview window keeps its window tag while nothing accepts") {
    GhostWindows f;
    f.dragOut();
    wb::Window* ghost = ghostWindow(f.ctx);
    REQUIRE(ghost != nullptr);
    REQUIRE(ghostPreview(*ghost) != nullptr);
    CHECK(ghostPreview(*ghost)->tag() == "window");
    f.ptr(A::Move, {460, 120});
    f.key(wb::Key::Unknown, true, {.ctrl = true});  // a modifier change asks again
    REQUIRE(ghostWindow(f.ctx) == ghost);
    CHECK(ghostPreview(*ghost)->tag() == "window");
    CHECK_FALSE(ghostPreview(*ghost)->hitTestVisible());
    CHECK(f.plat.cursor == Cursor::NotAllowed);
    f.ptr(A::Up, {460, 120});
}

TEST_CASE("a failed preview window leaves the drag running without an OS preview") {
    GhostWindows f;
    f.plat.throwOnCreate = true;
    f.dragOut();
    CHECK(f.ctx.dragActive());
    CHECK(f.plat.previews.empty());
    CHECK(ghostWindow(f.ctx) == nullptr);
    CHECK(preview(f.win) != nullptr);  // the overlay preview stays
    // No second attempt for the rest of this drag.
    f.plat.throwOnCreate = false;
    f.ptr(A::Move, {455, 100});
    f.ptr(A::Move, {250, 30});
    f.ptr(A::Move, {450, 100});
    CHECK(f.plat.previews.empty());
    f.ptr(A::Up, {450, 100});
    CHECK(f.finished == Actions{DropAction::Ignore});
    CHECK_FALSE(f.ctx.dragActive());
    // The next drag tries again.
    f.dragOut();
    CHECK(f.plat.previews.size() == 1);
    f.ptr(A::Up, {450, 100});
    CHECK(f.finished.size() == 2);
}

TEST_CASE("~Context with a preview window open makes no platform call") {
    wb::test::FakePlatform plat;  // outlives the Context
    plat.caps.previewWindows = true;
    plat.caps.moveWindows = true;
    plat.caps.pointerCapture = true;
    std::vector<DropAction> finished;
    {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{400, 300}});
        auto& canvas = win.root().add<wb::Canvas>();
        auto& src = place(canvas.add<wb::Panel>(), 10, 10, 110, 60);
        src.setDragSource([&](wb::DragData& d, wb::DragOptions& o) {
            d.setText(str(wb::kTextFormat), "x");
            o.label = "x";
            o.finished = [&](const wb::DragResult& r) { finished.push_back(r.action); };
            return true;
        });
        plat.origins = {{win.id(), {0, 0}}};
        plat.sizes = {{win.id(), {400, 300}}};
        ctx.setPlatform(&plat);
        ctx.update(0);
        auto ptr = [&](A act, wb::Vec2 p) {
            ctx.queueEvent(win.id(), wb::PointerEvent{act, PointerType::Mouse, p, 0, 0, 0, {}});
            ctx.update(0);
        };
        ptr(A::Down, {50, 30});
        ptr(A::Move, {60, 30});
        ptr(A::Move, {450, 100});
        REQUIRE(plat.previews.size() == 1);
        REQUIRE(ghostWindow(ctx) != nullptr);
        plat.destroyed.clear();
        plat.captureCalls.clear();
        plat.moves.clear();
    }
    CHECK(plat.destroyed.empty());
    CHECK(plat.captureCalls.empty());
    CHECK(plat.moves.empty());
    CHECK(finished.empty());
}

TEST_CASE("a preview window re-homed onto a platform without preview windows is destroyed") {
    wb::test::FakePlatform plain;  // outlives the Context: no capabilities
    GhostWindows f;
    plain.origins = f.plat.origins;
    plain.sizes = f.plat.sizes;
    f.dragOut();
    REQUIRE(ghostWindow(f.ctx) != nullptr);
    f.ctx.setPlatform(&plain);
    f.ctx.update(0);
    CHECK(ghostWindow(f.ctx) == nullptr);
    CHECK(f.ctx.dragActive());
    f.ptr(A::Move, {455, 100});
    CHECK(ghostWindow(f.ctx) == nullptr);
    CHECK(preview(f.win) != nullptr);
    f.ptr(A::Up, {455, 100});
    CHECK(f.finished == Actions{DropAction::Ignore});
    f.ctx.setPlatform(&f.plat);
}

TEST_CASE("a sticky drag follows hover moves in any window and drops on the next press") {
    StickyWindows f;
    wb::Panel loose;  // in no window
    CHECK_FALSE(f.ctx.startStickyDrag(loose, {}, {}));
    CHECK_FALSE(f.ctx.dragSticky());
    f.ptr2(A::Move, {200, 120});  // hovering T before the pick starts
    REQUIRE(f.t.state().has(wb::WidgetState::Hovered));
    f.t.got.clear();
    REQUIRE(f.startSticky());
    CHECK(!f.t.state().has(wb::WidgetState::Hovered));  // hover is cleared and suppressed
    CHECK(f.ctx.dragActive());
    CHECK(f.ctx.dragSticky());
    CHECK_FALSE(f.startSticky());  // one drag at a time
    CHECK(f.plat.captureCalls.empty());  // no pointer held: nothing captured
    f.ptr1(A::Move, {250, 30});  // over B in window 1
    REQUIRE_FALSE(f.overs.empty());
    CHECK(preview(f.win) != nullptr);
    f.ptr2(A::Move, {200, 120});  // over T in window 2, in its local units
    CHECK(f.leaves == 1);
    REQUIRE(f.trec.overs.size() == 1);
    CHECK(f.trec.overs[0].pos == wb::Vec2{200, 120});
    CHECK(f.trec.overs[0].text == std::optional<std::string>("picked"));
    CHECK(preview(f.win) == nullptr);
    REQUIRE(preview(f.win2) != nullptr);
    CHECK(f.plat.cursor == Cursor::Arrow);
    CHECK(!f.t.state().has(wb::WidgetState::Hovered));
    f.ptr2(A::Down, {200, 120});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK_FALSE(f.ctx.dragSticky());
    CHECK(f.trec.dropActions == Actions{DropAction::Move});
    CHECK(f.finished == Actions{DropAction::Move});
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].window == &f.win2);
    CHECK(f.results[0].pos == wb::Vec2{200, 120});
    CHECK_FALSE(f.results[0].cancelled);
    f.ptr2(A::Up, {200, 120});
    CHECK(f.t.got.empty());  // neither the Down nor its Up reached it
    CHECK(preview(f.win2) == nullptr);
    // Afterwards the pointer is the widgets' again.
    f.ptr2(A::Move, {201, 120});
    CHECK(f.t.got == std::vector<A>{A::Move});
    f.ptr2(A::Down, {201, 120});
    f.ptr2(A::Up, {201, 120});
    CHECK(f.t.got == std::vector<A>{A::Move, A::Down, A::Up});
    CHECK(f.trec.dropActions.size() == 1);
}

TEST_CASE("a sticky drag dropped over nothing finishes with Ignore and a Leave clears its target") {
    StickyWindows f;
    REQUIRE(f.startSticky());
    f.ptr2(A::Move, {200, 120});
    REQUIRE(f.trec.overs.size() == 1);
    REQUIRE(preview(f.win2) != nullptr);
    f.ptr2(A::Leave, {});
    CHECK(f.trec.leaves == 1);
    CHECK(preview(f.win2) == nullptr);
    CHECK(f.ctx.dragActive());
    f.ptr2(A::Move, {300, 250});  // over nothing in window 2
    CHECK(preview(f.win2) != nullptr);
    CHECK(preview(f.win2)->tag() == "refused");
    f.ptr2(A::Down, {300, 250});
    f.ptr2(A::Up, {300, 250});
    CHECK(f.finished == Actions{DropAction::Ignore});
    REQUIRE(f.results.size() == 1);
    CHECK_FALSE(f.results[0].cancelled);
    CHECK(f.results[0].window == &f.win2);
    CHECK(f.trec.drops.empty());
}

TEST_CASE("Escape and a secondary press cancel a sticky drag") {
    StickyWindows f;
    REQUIRE(f.startSticky());
    f.ptr2(A::Move, {200, 120});
    REQUIRE(f.trec.overs.size() == 1);
    SUBCASE("Escape") { f.key(wb::Key::Escape); }
    SUBCASE("Back") { f.key(wb::Key::Back); }
    SUBCASE("gamepad B") {
        f.ctx.queueEvent(f.win2.id(), wb::GamepadEvent{wb::GamepadButton::B, true});
        f.ctx.update(0);
    }
    SUBCASE("a secondary press, swallowed with its release") {
        f.ptr2(A::Down, {200, 120}, 2);
        f.ptr2(A::Up, {200, 120}, 2);
        CHECK(f.t.got.empty());
    }
    CHECK_FALSE(f.ctx.dragActive());
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].cancelled);
    CHECK(f.results[0].action == DropAction::Ignore);
    CHECK(f.trec.leaves == 1);
    CHECK(f.trec.drops.empty());
    CHECK(preview(f.win2) == nullptr);
}

TEST_CASE("a touch tap drops a sticky drag") {
    StickyWindows f;
    REQUIRE(f.startSticky());
    f.ptr1(A::Down, {250, 30}, 0, PointerType::Touch, 7);  // on B, with no hover Move before
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.drops == Actions{DropAction::Move});
    CHECK(f.finished == Actions{DropAction::Move});
    REQUIRE(f.results.size() == 1);
    CHECK(f.results[0].window == &f.win);
    f.ptr1(A::Up, {250, 30}, 0, PointerType::Touch, 7);
    CHECK(f.drops.size() == 1);
    // The next tap is the widgets' again (B is not a drag source: no drag starts).
    f.ptr1(A::Down, {250, 30}, 0, PointerType::Touch, 8);
    f.ptr1(A::Up, {250, 30}, 0, PointerType::Touch, 8);
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("a sticky drag leaves a press already held to its widget") {
    // Started from a press handler: the press's own Moves and release finish as usual.
    StickyWindows f;
    RecButton& btn = place(f.canvas.add<RecButton>(), 10, 200, 110, 250);
    f.ctx.update(0);
    f.ptr1(A::Down, {50, 220});
    REQUIRE(f.startSticky());
    f.ptr1(A::Up, {50, 220});
    CHECK(btn.got == std::vector<A>{A::Down, A::Up});
    CHECK(f.ctx.dragActive());
    f.ptr2(A::Move, {200, 120});
    CHECK(f.trec.overs.size() == 1);
    f.ptr2(A::Down, {200, 120});
    f.ptr2(A::Up, {200, 120});
    CHECK(f.finished == Actions{DropAction::Move});
}

TEST_CASE("a sticky drag ends when its window closes") {
    StickyWindows f;
    REQUIRE(f.startSticky());
    f.ptr2(A::Move, {200, 120});
    REQUIRE(f.trec.overs.size() == 1);
    SUBCASE("the source's window: cancelled") {
        f.ctx.destroyWindow(f.win);
        CHECK_FALSE(f.ctx.dragActive());
        REQUIRE(f.results.size() == 1);
        CHECK(f.results[0].cancelled);
        CHECK(f.trec.leaves == 1);
        f.ctx.update(0);
        CHECK(preview(f.win2) == nullptr);
        f.ptr2(A::Down, {200, 120});
        f.ptr2(A::Up, {200, 120});
        CHECK(f.t.got == std::vector<A>{A::Down, A::Up});
    }
    SUBCASE("the window under the pointer: the drag goes on with no target") {
        f.ctx.destroyWindow(f.win2);
        CHECK(f.ctx.dragActive());
        CHECK(f.results.empty());
        f.ptr1(A::Move, {250, 30});
        CHECK_FALSE(f.overs.empty());
        f.ptr1(A::Down, {250, 30});
        f.ptr1(A::Up, {250, 30});
        CHECK(f.drops == Actions{DropAction::Move});
        CHECK(f.finished == Actions{DropAction::Move});
    }
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("destroying the source of a sticky drag ends it safely") {
    StickyWindows f;
    REQUIRE(f.startSticky());
    f.ptr2(A::Move, {200, 120});
    REQUIRE(f.trec.overs.size() == 1);
    SUBCASE("removed") { f.a.remove(); }
    SUBCASE("removed from a hook, inside dispatch") {
        f.trec.answer = [&](const wb::DragEvent& e) {
            f.a.remove();
            return e.proposed;
        };
        f.ptr2(A::Move, {205, 120});
    }
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.finished.empty());  // finished runs only while the source lives
    CHECK(f.trec.leaves == 1);
    CHECK(f.trec.drops.empty());
    CHECK(preview(f.win2) == nullptr);
    f.ptr2(A::Down, {200, 120});
    f.ptr2(A::Up, {200, 120});
    CHECK(f.trec.drops.empty());
    CHECK(f.t.got == std::vector<A>{A::Down, A::Up});
}

TEST_CASE("a sticky drag that leaves its window stops auto-scrolling") {
    StickyWindows f;
    auto& area = place(f.canvas2.add<wb::ScrollArea>(), 10, 160, 390, 300);  // to the window's bottom edge
    auto& content = area.add<wb::Panel>();
    content.layout().preferred = wb::Size{100, 2000};
    Recorder crec;
    crec.attach(content);
    f.ctx.update(0);
    REQUIRE(f.startSticky());
    f.ptr2(A::Move, {200, 296});  // 4 from the bottom edge
    for (int i = 0; i < 5; ++i) f.ctx.update(1.0 / 60);
    REQUIRE(area.scrollOffset().y > 0);
    REQUIRE_FALSE(crec.overs.empty());
    SUBCASE("a Leave") {
        f.ptr2(A::Leave, {});
        CHECK(crec.leaves == 1);
    }
    SUBCASE("the window under it closes") {
        f.ctx.destroyWindow(f.win2);
        CHECK(f.ctx.dragActive());
        CHECK_FALSE(f.ctx.timeUntilNextTimer().has_value());
        return;  // the area went with its window
    }
    const float held = area.scrollOffset().y;
    const std::size_t asked = crec.overs.size();
    for (int i = 0; i < 10; ++i) f.ctx.update(1.0 / 60);
    CHECK(area.scrollOffset().y == held);
    CHECK(crec.overs.size() == asked);  // the target does not come back
    CHECK(preview(f.win2) == nullptr);
    CHECK(f.ctx.dragActive());
    f.ptr2(A::Move, {200, 200});  // back in, away from the edge: placed again
    CHECK(preview(f.win2) != nullptr);
    f.key(wb::Key::Escape);
}

TEST_CASE("a sticky drag dropped by a touch tap gives the mouse cursor back") {
    StickyWindows f;
    REQUIRE(f.startSticky());
    REQUIRE(f.plat.cursor == Cursor::NotAllowed);
    f.ptr1(A::Down, {250, 30}, 0, PointerType::Touch, 7);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.plat.cursor == Cursor::Arrow);  // no mouse hover: the default
    f.ptr1(A::Up, {250, 30}, 0, PointerType::Touch, 7);
}

TEST_CASE("only the dropping button's release is swallowed after a sticky drop") {
    StickyWindows f;
    REQUIRE(f.startSticky());
    f.ptr2(A::Move, {200, 120});
    f.ptr2(A::Down, {200, 120}, 0);  // drops
    REQUIRE(f.trec.dropActions.size() == 1);
    f.ptr2(A::Down, {200, 120}, 1);  // a chorded press of another button: the widgets'
    f.ptr2(A::Up, {200, 120}, 1);
    f.ptr2(A::Up, {200, 120}, 0);  // the dropping press's release: swallowed
    CHECK(f.t.got == std::vector<A>{A::Down, A::Up});
}

TEST_CASE("a sticky press after its source was destroyed cancels instead of dropping") {
    StickyWindows f;
    REQUIRE(f.startSticky());
    f.ptr2(A::Move, {200, 120});
    REQUIRE(f.trec.overs.size() == 1);
    f.trec.answer = [&](const wb::DragEvent& e) {
        f.a.remove();  // deferred: destroyed when this event's dispatch ends
        return e.proposed;
    };
    // The Move that removes the source and the Down in one batch, before the cancel's timer.
    f.ctx.queueEvent(f.win2.id(), wb::PointerEvent{A::Move, PointerType::Mouse, {205, 120}, 0, 0, 0, {}});
    f.ctx.queueEvent(f.win2.id(), wb::PointerEvent{A::Down, PointerType::Mouse, {205, 120}, 0, 0, 0, {}});
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(f.trec.drops.empty());
    CHECK(f.trec.leaves == 1);
    f.ptr2(A::Up, {205, 120});
    CHECK(f.t.got.empty());  // the press and its release were the session's
}

// Tooltips while something is carried.

namespace {

// Fixture with a tooltip on B, on a Button "slot" (200,100)-(300,140), and on a disabled one "off"
// (200,160)-(300,200). A Button "next" has none.
struct TipFixture : Fixture {
    wb::Button& slot;
    wb::Button& off;
    wb::Button& next;
    TipFixture()
        : slot(place(canvas.add<wb::Button>("slot"), 200, 100, 300, 140)),
          off(place(canvas.add<wb::Button>("off"), 200, 160, 300, 200)),
          next(place(canvas.add<wb::Button>("next"), 10, 100, 110, 140)) {
        b.setTooltip("B");
        slot.setTooltip("slot");
        off.setTooltip("off");
        off.setEnabled(false);
        win.setTooltipOnFocus(true);
        ctx.update(0);
    }
    bool sticky() {
        wb::DragData d;
        d.setText(str(wb::kTextFormat), "carried");
        return ctx.startStickyDrag(a, std::move(d), {});
    }
    void os(wb::OsDropAction act, wb::Vec2 p = {}, std::string data = {}) {
        ctx.queueEvent(win.id(), wb::OsDropEvent{act, p, std::move(data)});
        ctx.update(0);
    }
    wb::Widget* tip() const { return win.tooltipAnchor(); }
    // Moves the focus to `slot` with the keyboard.
    void focusSlot() {
        for (int i = 0; i < 8 && !slot.hasFocus(); ++i) key(wb::Key::Tab);
        REQUIRE(slot.hasFocus());
        REQUIRE(win.focusVisible());
    }
};

}  // namespace

TEST_CASE("a drag hides a hover tooltip, shown or waiting, and none opens until it ends") {
    TipFixture f;
    SUBCASE("sticky, from an enabled widget") { f.ptr(A::Move, {250, 120}); }
    SUBCASE("sticky, from a disabled widget") { f.ptr(A::Move, {250, 180}); }
    double waited = 0.6;
    SUBCASE("sticky, waiting") {
        f.ptr(A::Move, {250, 180});
        waited = 0.2;
    }
    f.ctx.update(waited);
    REQUIRE(f.sticky());
    CHECK(f.tip() == nullptr);
    f.ctx.update(1);
    CHECK(f.tip() == nullptr);
    for (const wb::Vec2 p : {wb::Vec2{250, 120}, wb::Vec2{250, 180}, wb::Vec2{250, 30}}) {
        f.ptr(A::Move, p);
        f.canvas.invalidateLayout();  // the hover refresh after a layout
        f.ctx.update(1);
        CHECK(f.tip() == nullptr);
    }
    // Ends over B: its tooltip shows after the usual delay.
    f.ptr(A::Down, {250, 30});
    f.ptr(A::Up, {250, 30});
    REQUIRE_FALSE(f.ctx.dragActive());
    REQUIRE(f.drops.size() == 1);
    CHECK(f.tip() == nullptr);
    f.ctx.update(0.6);
    CHECK(f.tip() == &f.b);
}

TEST_CASE("a press-drag shows no tooltip, and the one it ends over shows after the delay") {
    TipFixture f;
    wb::Vec2 end{250, 30};
    const wb::Widget* over = &f.b;
    SUBCASE("over an enabled widget") {}
    SUBCASE("over a disabled widget") {
        end = {250, 180};
        over = &f.off;
    }
    f.dragToB();
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, end);
    f.ctx.update(1);
    CHECK(f.tip() == nullptr);
    f.ptr(A::Up, end);
    REQUIRE_FALSE(f.ctx.dragActive());
    f.ctx.update(0.4);
    CHECK(f.tip() == nullptr);
    f.ctx.update(0.2);
    CHECK(f.tip() == over);
}

TEST_CASE("a drag that ends where it began, over a disabled widget, shows its tooltip again") {
    TipFixture f;
    f.ptr(A::Move, {250, 180});
    f.ctx.update(0.6);
    REQUIRE(f.tip() == &f.off);
    REQUIRE(f.sticky());
    f.ptr(A::Move, {251, 180});
    f.key(wb::Key::Escape);
    REQUIRE_FALSE(f.ctx.dragActive());
    CHECK(f.tip() == nullptr);
    f.ctx.update(0.6);
    CHECK(f.tip() == &f.off);
}

TEST_CASE("another pointer hovers a widget during a drag: no tooltip") {
    TipFixture f;
    f.dragToB();
    REQUIRE(f.ctx.dragActive());
    f.ptr(A::Move, {250, 120}, {}, PointerType::Pen, 9);
    CHECK(f.slot.state().has(wb::WidgetState::Hovered));  // the hover itself is as before
    f.ctx.update(1);
    CHECK(f.tip() == nullptr);
}

TEST_CASE("a press held from before a sticky drag shows no tooltip when it ends") {
    TipFixture f;
    f.ptr(A::Down, {250, 120});
    REQUIRE(f.sticky());
    f.ptr(A::Up, {250, 120});
    REQUIRE(f.ctx.dragActive());
    f.ctx.update(1);
    CHECK(f.tip() == nullptr);
}

TEST_CASE("carrying with the keyboard or a gamepad shows no focus tooltip") {
    TipFixture f;
    f.focusSlot();
    SUBCASE("one that shows hides") {
        f.ctx.update(0.6);
        REQUIRE(f.tip() == &f.slot);
        REQUIRE(f.sticky());
        CHECK(f.tip() == nullptr);
    }
    SUBCASE("one that waits is cancelled") {
        f.ctx.update(0.2);
        REQUIRE(f.sticky());
    }
    SUBCASE("a focus move while carrying starts none") {
        f.win.setTooltipOnFocus(false);
        f.win.setTooltipOnFocus(true);
        REQUIRE(f.sticky());
        f.key(wb::Key::Tab);
        REQUIRE(f.next.hasFocus());
        f.focusSlot();
    }
    f.ctx.update(1);
    CHECK(f.tip() == nullptr);
    // At its end the focused widget's comes back, after the delay.
    f.ctx.cancelDrag();
    f.ctx.update(0);
    f.ctx.update(0.49);
    CHECK(f.tip() == nullptr);
    f.ctx.update(0.02);
    CHECK(f.tip() == &f.slot);
}

TEST_CASE("a drag from the OS hides the hover and focus tooltips and starts none") {
    TipFixture f;
    SUBCASE("hover") {
        f.ptr(A::Move, {250, 180});
        f.ctx.update(0.6);
        REQUIRE(f.tip() == &f.off);
    }
    SUBCASE("focus") {
        f.focusSlot();
        f.ctx.update(0.6);
        REQUIRE(f.tip() == &f.slot);
    }
    f.os(wb::OsDropAction::Begin);
    REQUIRE(f.ctx.dragActive());
    CHECK(f.tip() == nullptr);
    f.os(wb::OsDropAction::Move, {250, 180});
    f.ctx.update(1);
    CHECK(f.tip() == nullptr);
    const bool mouse = !f.slot.hasFocus();
    f.os(wb::OsDropAction::Text, {250, 180}, "text");
    f.os(wb::OsDropAction::Complete, {250, 180});
    REQUIRE_FALSE(f.ctx.dragActive());
    f.ctx.update(0.4);
    CHECK(f.tip() == nullptr);
    f.ctx.update(0.2);  // with no Move in between
    CHECK(f.tip() == (mouse ? &f.off : &f.slot));
}

TEST_CASE("Window::showTooltip works during a drag, and its tooltip stays when one starts or ends") {
    TipFixture f;
    f.win.showTooltip(f.slot);
    REQUIRE(f.tip() == &f.slot);
    REQUIRE(f.sticky());
    CHECK(f.tip() == &f.slot);
    f.ptr(A::Move, {250, 30});
    f.win.showTooltip(f.off, "Full");
    f.ctx.update(1);
    CHECK(f.tip() == &f.off);
    f.ctx.cancelDrag();
    CHECK(f.tip() == &f.off);
}

TEST_CASE("a drag in one window hides and holds back the tooltips of the others") {
    StickyWindows f;
    f.t.setTooltip("T");
    f.ptr2(A::Move, {200, 120});
    f.ctx.update(0.6);
    REQUIRE(f.win2.tooltipAnchor() == &f.t);
    REQUIRE(f.startSticky());
    CHECK(f.win2.tooltipAnchor() == nullptr);
    f.ptr2(A::Move, {201, 120});
    f.ctx.update(1);
    CHECK(f.win2.tooltipAnchor() == nullptr);
    f.ctx.cancelDrag();
    f.ctx.update(0.6);
    CHECK(f.win2.tooltipAnchor() == &f.t);
}

namespace {

// TipFixture whose slot has the focus and its tooltip, and carries A's data, the mouse over nothing.
struct CarryFixture : TipFixture {
    CarryFixture() {
        next.setTooltip("next");
        focusSlot();
        ctx.update(0.6);
        REQUIRE(tip() == &slot);
    }
    // Moves over B and drops there with the mouse.
    void dropOnB() {
        const auto id = win.id();  // the drop may destroy the window
        for (A act : {A::Move, A::Down, A::Up}) {
            ctx.queueEvent(id, wb::PointerEvent{act, PointerType::Mouse, {250, 30}, 0, 0, 0, {}});
            ctx.update(0);
        }
    }
};

}  // namespace

TEST_CASE("a drop that moves the focus starts the new widget's focus tooltip, once") {
    CarryFixture f;
    f.b.setTooltip("");
    int made = 0;
    f.next.setTooltipContent([&] {
        ++made;
        return std::make_unique<wb::Label>("card");
    });
    bool inFinished = false;
    SUBCASE("in the drop") { f.onDrop = [&] { f.next.focus(); }; }
    SUBCASE("in finished") { inFinished = true; }
    wb::DragData d;
    d.setText(str(wb::kTextFormat), "carried");
    wb::DragOptions o;
    o.finished = [&](const wb::DragResult&) {
        if (inFinished) f.next.focus();
    };
    REQUIRE(f.ctx.startStickyDrag(f.a, std::move(d), std::move(o)));
    f.dropOnB();
    REQUIRE(f.drops.size() == 1);
    REQUIRE(f.next.hasFocus());
    f.ctx.update(0.49);
    CHECK(f.tip() == nullptr);
    f.ctx.update(0.02);
    CHECK(f.tip() == &f.next);
    f.ctx.update(2);
    CHECK(f.tip() == &f.next);
    CHECK(made == 1);
}

TEST_CASE("after a drag that the mouse ends its tooltip wins over the focused widget's") {
    CarryFixture f;
    SUBCASE("under the drop") {
        REQUIRE(f.sticky());
        f.dropOnB();
        f.ctx.update(0.6);
        CHECK(f.tip() == &f.b);
    }
    SUBCASE("a press-drag, the focus elsewhere") {
        f.dragToB();
        REQUIRE(f.ctx.dragActive());
        f.ptr(A::Up, {250, 30});
        f.ctx.update(0.6);
        CHECK(f.tip() == &f.b);
    }
    f.ctx.update(2);
    CHECK(f.tip() == &f.b);
}

TEST_CASE("after a drag no focus tooltip comes where a focus move would start none") {
    TipFixture f;
    SUBCASE("tooltips on focus are off") {
        f.win.setTooltipOnFocus(false);
        f.focusSlot();
    }
    SUBCASE("the focus ring is hidden") {
        f.slot.focus();
        REQUIRE_FALSE(f.win.focusVisible());
    }
    SUBCASE("the focused widget has none") {
        f.slot.setTooltip("");
        f.focusSlot();
    }
    REQUIRE(f.sticky());
    f.ctx.update(1);
    f.ctx.cancelDrag();
    f.ctx.update(0);
    f.ctx.update(1);
    CHECK(f.tip() == nullptr);
}

TEST_CASE("the focused widget or the source gone by the drop: no stale focus tooltip") {
    CarryFixture f;
    f.b.setTooltip("");
    const wb::Widget* expected = nullptr;
    SUBCASE("the focused widget removed") { f.onDrop = [&] { f.slot.remove(); }; }
    SUBCASE("the focused widget disabled") { f.onDrop = [&] { f.slot.setEnabled(false); }; }
    SUBCASE("the source removed") {
        f.onDrop = [&] { f.a.remove(); };
        expected = &f.slot;
    }
    REQUIRE(f.sticky());
    f.dropOnB();
    REQUIRE(f.drops.size() == 1);
    f.ctx.update(1);
    CHECK(f.tip() == expected);
}

TEST_CASE("the window destroyed by a drop, or while the focus tooltip waits after one, is safe") {
    CarryFixture f;
    auto& other = f.ctx.createWindow({.size{100, 100}});
    SUBCASE("by the drop") { f.onDrop = [&] { f.ctx.destroyWindow(f.win); }; }
    SUBCASE("after it") {}
    REQUIRE(f.sticky());
    f.dropOnB();
    if (!f.onDrop) f.ctx.destroyWindow(f.win);
    f.ctx.update(1);
    CHECK(other.tooltipAnchor() == nullptr);
}

TEST_CASE("a mouse's press-drag or a drag from the OS brings up no focus tooltip of its own") {
    CarryFixture f;
    f.b.setTooltip("");
    SUBCASE("a press-drag: its press hid the focus ring") {
        f.dragToB();
        REQUIRE(f.ctx.dragActive());
        f.ptr(A::Up, {250, 30});
    }
    SUBCASE("from the OS, the tooltip hidden before it") {
        f.win.hideTooltip();
        f.os(wb::OsDropAction::Begin);
        f.os(wb::OsDropAction::Move, {350, 250});
        f.os(wb::OsDropAction::Complete, {350, 250});
    }
    REQUIRE_FALSE(f.ctx.dragActive());
    f.ctx.update(1);
    CHECK(f.tip() == nullptr);
}

TEST_CASE("a drag started as another ends keeps the focus tooltip away until it ends too") {
    CarryFixture f;
    f.b.setTooltip("");
    wb::DragData d;
    d.setText(str(wb::kTextFormat), "carried");
    wb::DragOptions o;
    bool again = false;
    o.finished = [&](const wb::DragResult&) { again = f.sticky(); };
    REQUIRE(f.ctx.startStickyDrag(f.a, std::move(d), std::move(o)));
    f.dropOnB();
    REQUIRE(again);
    REQUIRE(f.ctx.dragActive());
    f.ctx.update(1);
    CHECK(f.tip() == nullptr);
    f.ctx.cancelDrag();
    f.ctx.update(0);
    f.ctx.update(0.6);
    CHECK(f.tip() == &f.slot);
}

TEST_CASE("hiding the tooltip or showing another as a drag ends keeps the focus tooltip away") {
    CarryFixture f;
    bool show = false;
    SUBCASE("hideTooltip") {}
    SUBCASE("showTooltip") { show = true; }
    wb::DragOptions o;
    o.finished = [&](const wb::DragResult&) {
        if (show) f.win.showTooltip(f.off, "Full");
        else f.win.hideTooltip();
    };
    REQUIRE(f.ctx.startStickyDrag(f.a, {}, std::move(o)));
    f.ctx.cancelDrag();
    f.ctx.update(0);
    f.ctx.update(1);
    CHECK(f.tip() == (show ? &f.off : nullptr));
}

TEST_CASE("after a sticky drag cancelled before any Move, a resting mouse hovers again") {
    TipFixture f;
    f.ptr(A::Move, {250, 180});
    f.ctx.update(0.6);
    REQUIRE(f.tip() == &f.off);
    REQUIRE(f.sticky());
    f.ctx.update(0.1);
    bool left = false;
    SUBCASE("it rests") {}
    SUBCASE("it has left the window") {
        f.ptr(A::Leave, {250, 180});
        left = true;
    }
    f.ctx.cancelDrag();
    f.ctx.update(0);
    f.ctx.update(0.6);
    CHECK(f.tip() == (left ? nullptr : &f.off));
}

TEST_CASE("after a drag from the OS a mouse that had left the window gets no tooltip") {
    TipFixture f;
    f.ptr(A::Move, {250, 180});
    f.ptr(A::Leave, {250, 180});
    f.os(wb::OsDropAction::Begin);
    f.os(wb::OsDropAction::Move, {250, 180});
    f.os(wb::OsDropAction::Complete, {250, 180});
    REQUIRE_FALSE(f.ctx.dragActive());
    f.ctx.update(1);
    CHECK(f.tip() == nullptr);
}

TEST_CASE("a drag ended with a gamepad or the keyboard: the focused widget's tooltip, not the resting mouse's") {
    CarryFixture f;
    f.ptr(A::Move, {250, 30});
    bool focusMoves = false;
    bool pad = false;
    // A drop with the pad or the keyboard: the slot's activation takes the item and ends the drag.
    f.slot.onClick([&] { f.ctx.cancelDrag(); });
    SUBCASE("the pad drops") { pad = true; }
    SUBCASE("the keyboard drops") {}
    SUBCASE("the focus moves as the drag ends") { focusMoves = true; }
    wb::DragOptions o;
    o.finished = [&](const wb::DragResult&) {
        if (focusMoves) f.next.focus();
    };
    REQUIRE(f.ctx.startStickyDrag(f.a, {}, std::move(o)));
    f.ctx.update(1);
    if (pad) {
        f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::A, true});
        f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::A, false});
        f.ctx.update(0);
    } else {
        f.key(wb::Key::Enter);
        f.key(wb::Key::Enter, false);
    }
    REQUIRE_FALSE(f.ctx.dragActive());
    const wb::Widget* const focused = focusMoves ? &f.next : &f.slot;
    CHECK(f.b.state().has(wb::WidgetState::Hovered));  // the hover itself is back
    f.ctx.update(0.6);
    CHECK(f.tip() == focused);
    // Neither time, a layout nor an event at the same place brings up the mouse's.
    f.canvas.invalidateLayout();
    f.ctx.update(1);
    f.ptr(A::Move, {250, 30});
    f.ctx.update(1);
    CHECK(f.tip() == focused);
    // The mouse moves, over the same widget: its tooltip takes over after the delay.
    f.ptr(A::Move, {252, 30});
    CHECK(f.tip() == nullptr);
    f.ctx.update(0.6);
    CHECK(f.tip() == &f.b);
}

TEST_CASE("after a drag ended with the keyboard, a layout that moves a widget under the mouse starts no tooltip") {
    CarryFixture f;
    f.ptr(A::Move, {350, 250});
    REQUIRE(f.sticky());
    f.key(wb::Key::Escape);
    REQUIRE_FALSE(f.ctx.dragActive());
    f.ctx.update(0.6);
    REQUIRE(f.tip() == &f.slot);
    place(f.b, 300, 200, 400, 300);
    f.canvas.invalidateLayout();
    f.ctx.update(0);
    f.ctx.update(1);
    CHECK(f.b.state().has(wb::WidgetState::Hovered));
    CHECK(f.tip() == &f.slot);
}

TEST_CASE("a click after a drag ended with the keyboard leaves no tooltip waiting") {
    CarryFixture f;
    f.ptr(A::Move, {250, 30});
    REQUIRE(f.sticky());
    f.key(wb::Key::Escape);
    f.ptr(A::Down, {250, 30});
    f.ptr(A::Up, {250, 30});
    f.ctx.update(1);
    CHECK(f.tip() == nullptr);
}

TEST_CASE("after a drag ended with the keyboard the mouse's tooltip shows when the focused widget has none to show") {
    CarryFixture f;
    f.ptr(A::Move, {250, 30});
    SUBCASE("no tooltip") { f.slot.setTooltip(""); }
    SUBCASE("none on focus") { f.win.setTooltipOnFocus(false); }
    SUBCASE("no focus") { f.slot.setEnabled(false); }
    REQUIRE(f.sticky());
    f.key(wb::Key::Escape);
    REQUIRE_FALSE(f.ctx.dragActive());
    f.ctx.update(0.6);
    CHECK(f.tip() == &f.b);
}

// Where the pointer is after a drag.

namespace {

// TwoWindows with window 2 on top of window 1, (100, 0) from it, and a Button "under" in each where
// the other window's target is: a point p of window 2 is p + (100, 0) in window 1.
struct OverlappingWindows : TwoWindows {
    wb::Button& under1;  // below window 2's C
    OverlappingWindows() : under1(place(canvas.add<wb::Button>("under"), 105, 70, 215, 120)) {
        place(c, 10, 70, 110, 120);
        plat.origins[win2.id()] = {100, 0};
        plat.zOrder = {win2.id(), win.id()};
        under1.setTooltip("under");
        c.setTooltip("C");
        ctx.update(0);
    }
    void ptr2(A act, wb::Vec2 p) {
        ctx.queueEvent(win2.id(), wb::PointerEvent{act, PointerType::Mouse, p, 0, 0, 0, {}});
        ctx.update(0);
    }
    bool hovered(const wb::Widget& w) const { return w.state().has(wb::WidgetState::Hovered); }
    bool nothingHovered1() const { return !canvas.hasHoverWithin(); }
};

constexpr wb::Vec2 kOverC{160, 90};  // in window 1; (60, 90) in window 2

}  // namespace

TEST_CASE("after a drop in a window on top, only that window hovers") {
    OverlappingWindows f;
    int hovers = 0;
    f.under1.hoverChanged.connect([&](bool) { ++hovers; });
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    f.ptr(A::Move, kOverC);
    f.ptr(A::Up, kOverC);
    REQUIRE(f.rec.drops.size() == 1);
    f.canvas.invalidateLayout();
    f.ctx.update(0);
    CHECK(f.hovered(f.c));
    CHECK(f.nothingHovered1());
    CHECK(hovers == 0);
    f.ctx.update(0.6);
    CHECK(f.win2.tooltipAnchor() == &f.c);
    CHECK(f.win.tooltipAnchor() == nullptr);
    // The hover there follows a layout without a Move.
    place(f.c, 10, 200, 110, 250);
    f.canvas2.invalidateLayout();
    f.ctx.update(0);
    CHECK_FALSE(f.hovered(f.c));
}

TEST_CASE("after a drop back in the window below, only that window hovers") {
    OverlappingWindows f;
    f.c.setDragSource([](wb::DragData& d, wb::DragOptions&) {
        d.setText(str(wb::kTextFormat), "c");
        return true;
    });
    auto& low = place(f.canvas.add<wb::Button>("low"), 0, 130, 90, 180);
    auto& edge = place(f.canvas2.add<wb::Button>("edge"), -100, 130, 0, 180);  // off window 2, where low is
    f.ctx.update(0);
    f.ptr2(A::Move, {60, 90});
    f.ptr2(A::Down, {60, 90});
    f.ptr2(A::Move, {70, 90});
    REQUIRE(f.ctx.dragActive());
    f.ptr2(A::Move, {-50, 150});  // window 1's (50, 150)
    f.ptr2(A::Up, {-50, 150});
    REQUIRE_FALSE(f.ctx.dragActive());
    f.ctx.update(0.6);
    CHECK(f.hovered(low));
    CHECK_FALSE(f.hovered(edge));
    CHECK_FALSE(f.canvas2.hasHoverWithin());
}

TEST_CASE("Escape during a press-drag over a window on top: only that window hovers, also after the release") {
    OverlappingWindows f;
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    f.ptr(A::Move, kOverC);
    f.key(wb::Key::Escape);
    REQUIRE_FALSE(f.ctx.dragActive());
    f.ctx.update(0);
    CHECK(f.hovered(f.c));
    CHECK(f.nothingHovered1());
    SUBCASE("released there") {
        f.ptr(A::Up, kOverC);
        f.canvas.invalidateLayout();
        f.ctx.update(0);
        CHECK(f.hovered(f.c));
        CHECK(f.nothingHovered1());
    }
    SUBCASE("released back in the window below") {
        f.ptr(A::Move, {50, 30});
        f.ptr(A::Up, {50, 30});
        f.ctx.update(0);
        CHECK_FALSE(f.hovered(f.c));
        CHECK(f.hovered(f.a));
    }
}

TEST_CASE("a sticky drag cancelled before any Move: only the window the mouse was last seen in hovers") {
    OverlappingWindows f;
    f.ptr(A::Move, kOverC);
    REQUIRE(f.hovered(f.under1));
    f.ptr2(A::Move, {60, 90});  // onto window 2, with no Leave of window 1
    SUBCASE("it rests there") {}
    SUBCASE("it has left that one too") { f.ptr2(A::Leave, {60, 90}); }
    const bool rests = f.hovered(f.c);
    REQUIRE(f.ctx.startStickyDrag(f.a, {}, {}));
    f.ctx.update(0.1);
    f.ctx.cancelDrag();
    f.canvas.invalidateLayout();
    f.ctx.update(0);
    CHECK(f.hovered(f.c) == rests);
    CHECK(f.nothingHovered1());
}

TEST_CASE("a sticky drag brings up no focus tooltip in a window that had no part in it") {
    StickyWindows f;
    auto& one = place(f.canvas.add<wb::Button>("one"), 10, 100, 110, 140);
    auto& two = place(f.canvas2.add<wb::Button>("two"), 10, 100, 110, 140);
    one.setTooltip("one");
    two.setTooltip("two");
    f.win.setTooltipOnFocus(true);
    f.win2.setTooltipOnFocus(true);
    f.ctx.update(0);
    bool hidden = true;
    for (wb::Window* w : {&f.win, &f.win2}) {
        f.ctx.queueEvent(w->id(), wb::KeyEvent{wb::Key::Tab, true});
        f.ctx.queueEvent(w->id(), wb::KeyEvent{wb::Key::Tab, false});
        f.ctx.update(0);
    }
    f.ctx.update(0.6);
    REQUIRE(f.win.tooltipAnchor() == &one);
    REQUIRE(f.win2.tooltipAnchor() == &two);
    SUBCASE("its own was hidden before the drag") { f.win2.hideTooltip(); }
    SUBCASE("its own showed when the drag began: it comes back") { hidden = false; }
    REQUIRE(f.startSticky());
    f.ctx.cancelDrag();
    f.ctx.update(0);
    f.ctx.update(0.6);
    CHECK(f.win.tooltipAnchor() == &one);
    CHECK(f.win2.tooltipAnchor() == (hidden ? nullptr : &two));
}

TEST_CASE("a mouse that leaves and comes back to the same place shows its tooltip after a drag with the keyboard") {
    CarryFixture f;
    f.ptr(A::Move, {250, 30});
    REQUIRE(f.sticky());
    f.key(wb::Key::Escape);
    SUBCASE("while the focused widget's tooltip shows") {
        f.ctx.update(0.6);
        REQUIRE(f.tip() == &f.slot);
    }
    SUBCASE("while it waits") {}
    f.ptr(A::Leave, {250, 30});
    f.ptr(A::Move, {250, 30});
    f.ctx.update(0.6);
    CHECK(f.tip() == &f.b);
}

TEST_CASE("a mouse that moves before the update after a drag's end is not held back") {
    CarryFixture f;
    f.ptr(A::Move, {250, 30});
    bool focusMoves = false;
    SUBCASE("the focus stays") {}
    SUBCASE("the focus moves as the drag ends") { focusMoves = true; }
    wb::DragOptions o;
    o.finished = [&](const wb::DragResult&) {
        if (focusMoves) f.next.focus();
    };
    REQUIRE(f.ctx.startStickyDrag(f.a, {}, std::move(o)));
    f.ptr(A::Move, {251, 30});
    f.ctx.cancelDrag();
    f.ptr(A::Move, {252, 30});
    f.ctx.update(0.6);
    CHECK(f.tip() == &f.b);
}

TEST_CASE("a drag from the OS that leaves the window leaves no hover behind") {
    TipFixture f;
    f.ptr(A::Move, {250, 120});
    REQUIRE(f.slot.state().has(wb::WidgetState::Hovered));
    f.os(wb::OsDropAction::Begin);
    f.os(wb::OsDropAction::Move, {250, 180});
    f.os(wb::OsDropAction::Move, {250, 30});
    bool inside = false;
    SUBCASE("it left") { f.os(wb::OsDropAction::Complete, {250, 30}); }
    SUBCASE("the app cancelled it: the mouse is still there") {
        f.ctx.cancelDrag();
        inside = true;
    }
    REQUIRE_FALSE(f.ctx.dragActive());
    f.canvas.invalidateLayout();
    f.ctx.update(0);
    CHECK_FALSE(f.slot.state().has(wb::WidgetState::Hovered));
    CHECK(f.b.state().has(wb::WidgetState::Hovered) == inside);
    f.ctx.update(0.6);
    CHECK(f.tip() == (inside ? &f.b : nullptr));
}

TEST_CASE("a window destroyed during its own drag is not remembered as the one the mouse is in") {
    TwoWindows f;
    auto& other = f.ctx.createWindow({.size{400, 300}});
    auto& canvas = other.root().add<wb::Canvas>();
    auto& b = place(canvas.add<wb::Button>("b"), 10, 10, 110, 60);
    f.ctx.update(0);
    f.ptr(A::Down, {50, 30});
    f.ptr(A::Move, {60, 30});
    REQUIRE(f.ctx.dragActive());
    f.ctx.destroyWindow(f.win);
    f.ctx.update(0);
    REQUIRE_FALSE(f.ctx.dragActive());
    REQUIRE(f.ctx.startStickyDrag(b, {}, {}));
    f.ctx.cancelDrag();  // asks where the mouse was last seen
    f.ctx.update(0);
    CHECK_FALSE(b.state().has(wb::WidgetState::Hovered));
}
