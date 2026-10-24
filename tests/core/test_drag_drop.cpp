#include <doctest/doctest.h>

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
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
    bool acceptDrop = true;
    std::function<void()> onDrop;
    std::vector<DropAction> finished;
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
            o.finished = [this](DropAction r) { finished.push_back(r); };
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
    CHECK((btn.state() & wb::Pressed) != 0);
    f.ptr(A::Move, {60, 120});
    REQUIRE(f.ctx.dragActive());
    CHECK(btn.got == std::vector<A>{A::Down, A::Cancel});
    CHECK((btn.state() & wb::Pressed) == 0);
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
    CHECK((field.state() & wb::Hovered) != 0);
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
        o.finished = [&](DropAction r) { fin.push_back(r); };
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
