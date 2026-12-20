#include <doctest/doctest.h>

#include <optional>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using Cursor = wb::PlatformBackend::Cursor;
using wb::Key;

void move(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, p});
    c.update(0);
}

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p});
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p});
    c.update(0);
}

void tab(wb::Context& c, wb::Window& w) {
    c.queueEvent(w.id(), wb::KeyEvent{Key::Tab, true, false, {}});
    c.update(0);
}

wb::Vec2 centre(const wb::Widget& w) {
    const wb::Rect r = w.bounds();
    return {r.x + r.w / 2.f, r.y + r.h / 2.f};
}

// A 400 x 200 window: a Label at (10,10)-(110,60), a TextField at (200,10)-(300,60).
struct CursorFixture {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    wb::Label& label;
    wb::TextField& field;
    CursorFixture()
        : win(ctx.createWindow({.size{400, 200}})), canvas(win.root().add<wb::Canvas>()),
          label(canvas.add<wb::Label>("label")), field(canvas.add<wb::TextField>()) {
        label.layout().offsets = {10, 10, 110, 60};
        field.layout().offsets = {200, 10, 300, 60};
        ctx.setPlatform(&plat);
        ctx.update(0);
    }
    ~CursorFixture() { ctx.setPlatform(nullptr); }
};

}  // namespace

TEST_CASE("setCursor wins over cursor() and nullopt restores it") {
    CursorFixture f;
    f.label.setCursor(Cursor::Hand);
    f.field.setCursor(Cursor::Crosshair);
    CHECK(f.label.effectiveCursor() == Cursor::Hand);
    CHECK(f.field.effectiveCursor() == Cursor::Crosshair);
    move(f.ctx, f.win, {50, 30});
    CHECK(f.plat.cursor == Cursor::Hand);
    move(f.ctx, f.win, {250, 30});
    CHECK(f.plat.cursor == Cursor::Crosshair);  // wins over the TextField's IBeam
    f.label.setCursor(std::nullopt);
    f.field.setCursor(std::nullopt);
    CHECK(f.field.effectiveCursor() == Cursor::IBeam);
    move(f.ctx, f.win, {50, 30});
    CHECK(f.plat.cursor == Cursor::Arrow);
    move(f.ctx, f.win, {250, 30});
    CHECK(f.plat.cursor == Cursor::IBeam);
}

TEST_CASE("setCursor on the hovered widget updates the cursor at once") {
    CursorFixture f;
    move(f.ctx, f.win, {50, 30});
    CHECK(f.plat.cursor == Cursor::Arrow);
    f.label.setCursor(Cursor::Wait);
    CHECK(f.plat.cursor == Cursor::Wait);
    f.label.setCursor(Cursor::Grabbing);
    CHECK(f.plat.cursor == Cursor::Grabbing);
    f.label.setCursor(std::nullopt);
    CHECK(f.plat.cursor == Cursor::Arrow);
    // A widget not under the pointer leaves the cursor alone.
    f.field.setCursor(Cursor::Progress);
    CHECK(f.plat.cursor == Cursor::Arrow);
}

TEST_CASE("setFocusable(true) makes a Label a Tab stop") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a");
    auto& l = row.add<wb::Label>("l");
    auto& b = row.add<wb::Button>("b");
    ctx.update(0);
    CHECK_FALSE(l.isFocusable());
    l.setFocusable(true);
    CHECK(l.isFocusable());
    tab(ctx, w);
    CHECK(a.hasFocus());
    tab(ctx, w);
    CHECK(l.hasFocus());
    tab(ctx, w);
    CHECK(b.hasFocus());
    l.focus();
    CHECK(l.hasFocus());
}

TEST_CASE("setFocusable(false) blurs and skips") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a");
    auto& b = row.add<wb::Button>("b");
    auto& c = row.add<wb::Button>("c");
    ctx.update(0);
    b.focus();
    REQUIRE(b.hasFocus());
    int blurred = 0;
    b.blurred.connect([&] { ++blurred; });
    b.setFocusable(false);
    CHECK_FALSE(b.hasFocus());
    CHECK(w.focusedWidget() == nullptr);
    CHECK(blurred == 1);
    a.focus();
    tab(ctx, w);
    CHECK(c.hasFocus());
    click(ctx, w, centre(b));
    CHECK_FALSE(b.hasFocus());
    b.focus();
    CHECK_FALSE(b.hasFocus());
}

TEST_CASE("a subclass focusable() override still applies with no setter") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Button>("a");
    auto& l = row.add<wb::Label>("l");
    ctx.update(0);
    CHECK(a.isFocusable());
    CHECK_FALSE(l.isFocusable());
    a.setFocusable(false);
    CHECK_FALSE(a.isFocusable());
    a.setFocusable(std::nullopt);
    CHECK(a.isFocusable());
    tab(ctx, w);
    CHECK(a.hasFocus());
}

TEST_CASE("setFocusable relayouts for the preset's minimum target size") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{400, 300}});
    auto& col = w.root().add<wb::Column>();
    auto& l = col.add<wb::Label>("i");
    l.layout().crossAlign = wb::Align::Start;
    wb::ScalePreset p = wb::presets::desktop();
    p.name = "targets";
    p.minTargetSize = 44;
    ctx.setScalePreset(p);
    ctx.update(0);
    const wb::Rect before = l.bounds();
    REQUIRE(before.w < 44.f);
    REQUIRE(before.h < 44.f);
    l.setFocusable(true);
    ctx.update(0);
    CHECK(l.bounds().w >= 44.f);
    CHECK(l.bounds().h >= 44.f);
    l.setFocusable(false);
    ctx.update(0);
    CHECK(l.bounds().w == doctest::Approx(before.w));
    CHECK(l.bounds().h == doctest::Approx(before.h));
}
