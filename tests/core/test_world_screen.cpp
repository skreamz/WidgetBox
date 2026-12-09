#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_screen.hpp"

namespace {

using wb::GamepadButton;

template <class T>
T& place(T& w, float x0, float y0, float x1, float y1) {
    w.layout().offsets = {x0, y0, x1, y1};
    return w;
}

// A focusable widget that records the key, text and gamepad events it is offered.
struct Recorder : wb::Widget {
    int keys = 0, texts = 0;
    std::vector<wb::GamepadEvent> pads;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* g = std::get_if<wb::GamepadEvent>(&e)) pads.push_back(*g);
        if (std::holds_alternative<wb::KeyEvent>(e)) ++keys;
        if (std::holds_alternative<wb::TextInputEvent>(e)) ++texts;
        return false;
    }
    int count(GamepadButton b, bool down, bool repeat) const {
        int n = 0;
        for (const auto& g : pads)
            if (g.button == b && g.down == down && g.repeat == repeat) ++n;
        return n;
    }
};

// A Button that records the pointer actions it receives.
struct PointerButton : wb::Button {
    std::vector<wb::PointerAction> actions;
    PointerButton() : wb::Button("OK") {}
    bool handleEvent(const wb::Event& e) override {
        if (auto* p = std::get_if<wb::PointerEvent>(&e)) actions.push_back(p->action);
        return wb::Button::handleEvent(e);
    }
};

bool hovered(const wb::Widget& w) { return (w.state() & wb::WidgetState::Hovered) != 0; }

// A main window (400x300) whose Recorder holds focus, and a 200x100 world screen with "OK" at
// (20, 20, 80, 30) and a TextField below it.
struct Fixture {
    wb::Context ctx;
    wb::Window& main;
    Recorder& mainFocus;
    std::unique_ptr<wb::WorldScreen> screen;
    PointerButton* ok = nullptr;
    wb::TextField* field = nullptr;
    int clicks = 0;
    Fixture()
        : main(ctx.createWindow({.size{400, 300}})),
          mainFocus(place(main.root().add<wb::Canvas>().add<Recorder>(), 10, 10, 50, 50)) {
        screen = std::make_unique<wb::WorldScreen>(ctx, wb::WorldScreenDesc{.size{200, 100}});
        ok = &place(screen->content().add<PointerButton>(), 20, 20, 100, 50);
        field = &place(screen->content().add<wb::TextField>(), 20, 60, 180, 90);
        ok->clicked.connect([this] { ++clicks; });
        ctx.update(0);
        mainFocus.focus();
        REQUIRE(mainFocus.hasFocus());
    }
    void pad(GamepadButton b, bool down) {
        ctx.queueEvent(main.id(), wb::GamepadEvent{b, down});
        ctx.update(0);
    }
    void press(GamepadButton b) {
        pad(b, true);
        pad(b, false);
    }
};

}  // namespace

TEST_CASE("a world screen is a window of its size and pixel density") {
    wb::Context ctx;
    wb::WorldScreen s(ctx, {.size{200, 100}, .pixelsPerUnit = 2.5f, .title = "panel"});
    CHECK(s.window().size().w == 200);
    CHECK(s.window().size().h == 100);
    CHECK(s.window().dpiScale() == 2.5f);
    CHECK(s.window().clearBackground());
    CHECK(s.window().title() == "panel");
    CHECK(s.pixelSize().w == 500);
    CHECK(s.pixelSize().h == 250);
    CHECK(&s.content().window()->root() == &s.window().root());
    CHECK_FALSE(s.hasFocus());
}

TEST_CASE("contentHash changes only when the drawing does") {
    Fixture f;
    wb::Window& w = f.screen->window();
    CHECK(w.contentHash() == 0);
    (void)f.ctx.paintWindow(w);
    const std::uint64_t h1 = w.contentHash();
    CHECK(h1 != 0);
    CHECK(w.contentHash() == h1);  // cached
    (void)f.ctx.paintWindow(w);
    CHECK(w.contentHash() == h1);
    f.screen->pointerMove(wb::Vec2{0.3f, 0.35f});
    f.ctx.update(1);
    REQUIRE(hovered(*f.ok));
    (void)f.ctx.paintWindow(w);
    CHECK(w.contentHash() != h1);
}

TEST_CASE("needsRender until markRendered") {
    Fixture f;
    (void)f.ctx.paintWindow(f.screen->window());
    CHECK(f.screen->needsRender());
    f.screen->markRendered();
    CHECK_FALSE(f.screen->needsRender());
    f.ctx.update(0);
    (void)f.ctx.paintWindow(f.screen->window());
    CHECK_FALSE(f.screen->needsRender());
    f.screen->pointerMove(wb::Vec2{0.3f, 0.35f});
    f.ctx.update(1);
    (void)f.ctx.paintWindow(f.screen->window());
    CHECK(f.screen->needsRender());
    f.screen->markRendered();
    CHECK_FALSE(f.screen->needsRender());
}

TEST_CASE("ray input clicks at uv") {
    Fixture f;
    f.screen->pointerMove(wb::Vec2{0.3f, 0.35f});  // (60, 35)
    f.screen->pointerButton(true);
    f.screen->pointerButton(false);
    f.ctx.update(0);
    CHECK(f.clicks == 1);
    CHECK(hovered(*f.ok));
    // The main window saw none of it.
    CHECK(f.mainFocus.hasFocus());
}

TEST_CASE("a button down with no known position is ignored") {
    Fixture f;
    f.screen->pointerButton(true);
    f.screen->pointerMove(wb::Vec2{0.3f, 0.35f});
    f.screen->pointerButton(false);  // its down was never sent
    f.ctx.update(0);
    CHECK(f.clicks == 0);
    CHECK(f.ok->actions == std::vector{wb::PointerAction::Move});
    // A uv outside the screen with nothing held is a miss.
    f.screen->pointerMove(wb::Vec2{1.5f, 0.35f});
    f.ctx.update(0);
    CHECK_FALSE(hovered(*f.ok));
    f.screen->pointerButton(true);
    f.ctx.update(0);
    CHECK(f.ok->actions.size() == 1);
}

TEST_CASE("a press keeps its release when the ray leaves") {
    Fixture f;
    f.screen->pointerMove(wb::Vec2{0.3f, 0.35f});
    f.screen->pointerButton(true);
    f.ctx.update(0);
    REQUIRE(hovered(*f.ok));
    f.screen->pointerMove(std::nullopt);  // the ray misses mid-press: nothing is sent
    f.ctx.update(0);
    CHECK(hovered(*f.ok));
    f.screen->pointerButton(false);  // at the last position
    f.ctx.update(0);
    CHECK(f.clicks == 1);
    CHECK(f.ok->actions == std::vector{wb::PointerAction::Move, wb::PointerAction::Down, wb::PointerAction::Up});
    CHECK(hovered(*f.ok));  // no Leave came in between
    const wb::WindowId sid = f.screen->window().id();
    f.screen->pointerMove(std::nullopt);  // one Leave now
    f.screen->pointerMove(std::nullopt);  // and nothing more
    CHECK(wb::test::queuedPointers(f.ctx, sid, wb::PointerAction::Leave) == 1);
    f.ctx.update(0);
    CHECK_FALSE(hovered(*f.ok));
    f.screen->pointerButton(true);  // the position is forgotten
    CHECK(wb::test::queuedPointers(f.ctx, sid, wb::PointerAction::Down) == 0);
    f.ctx.update(0);
    CHECK(f.ok->actions.size() == 3);
}

TEST_CASE("a drag passes uv outside the screen while held") {
    wb::Context ctx;
    wb::WorldScreen s(ctx, {.size{200, 100}});
    struct Drag : wb::Widget {
        std::vector<wb::Vec2> moves;
        bool handleEvent(const wb::Event& e) override {
            if (auto* p = std::get_if<wb::PointerEvent>(&e); p && p->action == wb::PointerAction::Move)
                moves.push_back(p->pos);
            return true;
        }
    };
    auto& d = place(s.content().add<Drag>(), 0, 0, 100, 100);
    ctx.update(0);
    s.pointerMove(wb::Vec2{0.25f, 0.5f});
    s.pointerButton(true);
    s.pointerMove(wb::Vec2{1.5f, -0.25f});  // off the screen while held
    s.pointerMove(std::nullopt);
    s.pointerButton(false);
    ctx.update(0);
    REQUIRE(d.moves.size() == 2);
    CHECK(d.moves[0].x == doctest::Approx(50));
    CHECK(d.moves[0].y == doctest::Approx(50));
    CHECK(d.moves[1].x == doctest::Approx(300));
    CHECK(d.moves[1].y == doctest::Approx(-25));
}

TEST_CASE("up to 4 pointers are tracked, a fifth is ignored") {
    wb::Context ctx;
    wb::WorldScreen s(ctx, {.size{200, 100}});
    struct Count : wb::Widget {
        std::vector<std::uint64_t> downs;
        bool handleEvent(const wb::Event& e) override {
            if (auto* p = std::get_if<wb::PointerEvent>(&e); p && p->action == wb::PointerAction::Down)
                downs.push_back(p->pointerId);
            return true;
        }
    };
    auto& c = place(s.content().add<Count>(), 0, 0, 200, 100);
    ctx.update(0);
    for (std::uint64_t id = 1; id <= 5; ++id) {
        s.pointerMove(wb::Vec2{0.1f * static_cast<float>(id), 0.5f}, id, wb::PointerType::Touch);
        s.pointerButton(true, 0, id, wb::PointerType::Touch);
    }
    ctx.update(0);
    CHECK(c.downs == std::vector<std::uint64_t>{1, 2, 3, 4});
    // Releasing and forgetting one frees a slot for the fifth.
    s.pointerButton(false, 0, 2, wb::PointerType::Touch);
    s.pointerMove(std::nullopt, 2, wb::PointerType::Touch);
    s.pointerMove(wb::Vec2{0.5f, 0.5f}, 5, wb::PointerType::Touch);
    s.pointerButton(true, 0, 5, wb::PointerType::Touch);
    ctx.update(0);
    CHECK(c.downs == std::vector<std::uint64_t>{1, 2, 3, 4, 5});
}

TEST_CASE("cancelPointers cancels held buttons and leaves hovers") {
    Fixture f;
    f.screen->pointerMove(wb::Vec2{0.3f, 0.35f});
    f.screen->pointerButton(true);
    f.ctx.update(0);
    f.screen->cancelPointers();
    f.ctx.update(0);
    CHECK(f.clicks == 0);
    CHECK(f.ok->actions ==
          std::vector{wb::PointerAction::Move, wb::PointerAction::Down, wb::PointerAction::Cancel});
    CHECK_FALSE(hovered(*f.ok));
    CHECK_FALSE((f.ok->state() & wb::WidgetState::Pressed) != 0);
    f.screen->pointerButton(false);  // nothing is held any more
    f.ctx.update(0);
    CHECK(f.ok->actions.size() == 3);
}

TEST_CASE("scroll goes at the mouse's position, or nowhere") {
    wb::Context ctx;
    wb::WorldScreen s(ctx, {.size{200, 100}});
    struct Wheel : wb::Widget {
        std::vector<wb::Vec2> at;
        bool handleEvent(const wb::Event& e) override {
            if (auto* w = std::get_if<wb::ScrollEvent>(&e)) at.push_back(w->pos);
            return true;
        }
    };
    auto& w = place(s.content().add<Wheel>(), 0, 0, 200, 100);
    ctx.update(0);
    s.scroll({0, 1});
    ctx.update(0);
    CHECK(w.at.empty());
    s.pointerMove(wb::Vec2{0.5f, 0.5f});
    s.scroll({0, 1});
    ctx.update(0);
    REQUIRE(w.at.size() == 1);
    CHECK(w.at[0].x == doctest::Approx(100));
}

TEST_CASE("enterFocus redirects keys and gamepad") {
    Fixture f;
    f.screen->enterFocus();
    CHECK(f.screen->hasFocus());
    CHECK(f.ctx.inputRedirect() == &f.screen->window());
    CHECK(f.ok->hasFocus());
    CHECK(f.screen->window().focusVisible());
    f.press(GamepadButton::A);
    CHECK(f.clicks == 1);
    f.field->focus();
    f.ctx.queueEvent(f.main.id(), wb::TextInputEvent{"hi"});
    f.ctx.queueEvent(f.main.id(), wb::KeyEvent{wb::Key::Left, true});
    f.ctx.update(0);
    CHECK(f.field->text() == "hi");
    // The main window's focused widget got nothing, and keeps its focus.
    CHECK(f.mainFocus.pads.empty());
    CHECK(f.mainFocus.keys == 0);
    CHECK(f.mainFocus.texts == 0);
    CHECK(f.mainFocus.hasFocus());
    // Pointer input addressed to the main window still goes there.
    auto& b = place(f.main.root().add<wb::Canvas>().add<wb::Button>("m"), 100, 100, 200, 150);
    int mainClicks = 0;
    b.clicked.connect([&] { ++mainClicks; });
    f.ctx.update(0);
    f.ctx.queueEvent(f.main.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {150, 120}});
    f.ctx.queueEvent(f.main.id(), wb::PointerEvent{wb::PointerAction::Up, {}, {150, 120}});
    f.ctx.update(0);
    CHECK(mainClicks == 1);
}

TEST_CASE("without a redirect input goes where it is addressed") {
    Fixture f;
    f.press(GamepadButton::A);
    CHECK(f.mainFocus.count(GamepadButton::A, true, false) == 1);
    CHECK(f.clicks == 0);
    f.screen->enterFocus();
    f.screen->leaveFocus();
    CHECK(f.ctx.inputRedirect() == nullptr);
    f.press(GamepadButton::A);
    CHECK(f.mainFocus.count(GamepadButton::A, true, false) == 2);
    CHECK(f.clicks == 0);
}

TEST_CASE("gamepad repeats follow the redirect") {
    wb::Context ctx;
    wb::Window& main = ctx.createWindow({.size{400, 300}});
    auto& mainRec = place(main.root().add<wb::Canvas>().add<Recorder>(), 10, 10, 50, 50);
    wb::WorldScreen s(ctx, {.size{200, 100}});
    auto& rec = place(s.content().add<Recorder>(), 10, 10, 50, 50);
    ctx.update(0);
    mainRec.focus();
    ctx.queueEvent(main.id(), wb::GamepadEvent{GamepadButton::DPadDown, true});
    ctx.update(0);
    CHECK(mainRec.count(GamepadButton::DPadDown, true, false) == 1);
    // Entering the screen mid-hold: the held direction's repeats go to it.
    s.enterFocus();
    REQUIRE(rec.hasFocus());
    ctx.update(0.5);
    ctx.update(0.1);
    CHECK(rec.count(GamepadButton::DPadDown, true, true) == 2);
    CHECK(mainRec.count(GamepadButton::DPadDown, true, true) == 0);
    ctx.queueEvent(main.id(), wb::GamepadEvent{GamepadButton::DPadDown, false});
    ctx.update(0);
    CHECK(rec.count(GamepadButton::DPadDown, false, false) == 1);
    // A hold that starts under the redirect repeats into the screen too, and so do the stick's.
    ctx.queueEvent(main.id(), wb::GamepadAxisEvent{wb::GamepadAxis::LeftY, 1.0f});
    ctx.update(0);
    ctx.update(0.5);
    CHECK(rec.count(GamepadButton::DPadDown, true, false) == 1);  // the stick's press
    CHECK(rec.count(GamepadButton::DPadDown, true, true) == 3);
    CHECK(mainRec.pads.size() == 1);
}

TEST_CASE("back leaves focus") {
    Fixture f;
    int backs = 0, leaves = 0;
    f.screen->backRequested.connect([&] { ++backs; });
    f.screen->left.connect([&] { ++leaves; });
    f.screen->enterFocus();
    f.press(GamepadButton::B);
    CHECK(backs == 1);
    CHECK(leaves == 1);
    CHECK_FALSE(f.screen->hasFocus());
    CHECK(f.ctx.inputRedirect() == nullptr);
    CHECK(f.screen->window().focusedWidget() == nullptr);
    // B's release follows the redirect it found: the main window.
    CHECK(f.mainFocus.count(GamepadButton::B, true, false) == 0);
    // A second B goes to the main window.
    f.press(GamepadButton::B);
    CHECK(backs == 1);
    CHECK(f.mainFocus.count(GamepadButton::B, true, false) == 1);

    // Escape and Back leave too; a modified or repeated Escape does not.
    f.screen->enterFocus();
    CHECK(f.ok->hasFocus());  // the content is entered again
    f.ctx.queueEvent(f.main.id(), wb::KeyEvent{wb::Key::Escape, true, false, {.shift = true}});
    f.ctx.queueEvent(f.main.id(), wb::KeyEvent{wb::Key::Escape, true, true});
    f.ctx.update(0);
    CHECK(f.screen->hasFocus());
    f.ctx.queueEvent(f.main.id(), wb::KeyEvent{wb::Key::Escape, true});
    f.ctx.update(0);
    CHECK_FALSE(f.screen->hasFocus());
    f.screen->enterFocus();
    f.ctx.queueEvent(f.main.id(), wb::KeyEvent{wb::Key::Back, true});
    f.ctx.update(0);
    CHECK_FALSE(f.screen->hasFocus());
    CHECK(backs == 3);
    CHECK(leaves == 3);

    // Without backLeaves only backRequested fires.
    f.screen->setBackLeaves(false);
    f.screen->enterFocus();
    f.press(GamepadButton::B);
    CHECK(backs == 4);
    CHECK(leaves == 3);
    CHECK(f.screen->hasFocus());
    f.screen->leaveFocus();
    CHECK(leaves == 4);
    f.screen->leaveFocus();  // already left: silent
    CHECK(leaves == 4);
}

TEST_CASE("back without focus is not taken") {
    Fixture f;
    int backs = 0;
    f.screen->backRequested.connect([&] { ++backs; });
    f.ok->focus();
    f.ctx.queueEvent(f.screen->window().id(), wb::GamepadEvent{GamepadButton::B, true});
    f.ctx.update(0);
    CHECK(backs == 0);
}

TEST_CASE("back closes an open popup before leaving") {
    Fixture f;
    int backs = 0;
    f.screen->backRequested.connect([&] { ++backs; });
    auto& popup = f.screen->window().overlay().add<wb::Popup>();
    auto& inner = popup.add<wb::Button>("in");
    f.screen->enterFocus();
    popup.open(*f.ok);
    f.ctx.update(0);
    inner.focus();
    REQUIRE(inner.hasFocus());
    f.press(GamepadButton::B);
    CHECK_FALSE(popup.isOpen());
    CHECK(f.screen->hasFocus());
    CHECK(backs == 0);
    CHECK(f.ok->hasFocus());
    f.press(GamepadButton::B);
    CHECK_FALSE(f.screen->hasFocus());
    CHECK(backs == 1);
}

TEST_CASE("the last enterFocus wins") {
    Fixture f;
    wb::WorldScreen second(f.ctx, {.size{100, 100}});
    auto& rec = place(second.content().add<Recorder>(), 0, 0, 50, 50);
    f.ctx.update(0);
    int firstLeft = 0, secondLeft = 0;
    f.screen->left.connect([&] { ++firstLeft; });
    second.left.connect([&] { ++secondLeft; });
    f.screen->enterFocus();
    second.enterFocus();
    CHECK(firstLeft == 1);
    CHECK(secondLeft == 0);
    CHECK_FALSE(f.screen->hasFocus());
    CHECK(second.hasFocus());
    CHECK(f.screen->window().focusedWidget() == nullptr);
    f.press(GamepadButton::A);
    CHECK(f.clicks == 0);
    CHECK(rec.count(GamepadButton::A, true, false) == 1);
    // The first leaving later does not take the redirect from the second.
    f.screen->leaveFocus();
    CHECK(second.hasFocus());
    CHECK(firstLeft == 1);
    // A host redirect takes it too.
    f.ctx.redirectInput(&f.main);
    CHECK(secondLeft == 1);
    CHECK_FALSE(second.hasFocus());
    f.ctx.redirectInput(nullptr);
}

TEST_CASE("destroying a focused screen returns input to its source") {
    SUBCASE("directly") {
        Fixture f;
        f.screen->enterFocus();
        std::optional<wb::Window*> seen;
        f.ok->destroyed.connect([&] { seen = f.ctx.inputRedirect(); });
        f.screen.reset();
        REQUIRE(seen.has_value());
        CHECK(*seen == nullptr);
        CHECK(f.ctx.inputRedirect() == nullptr);
        CHECK(f.ctx.windows().size() == 1);
        f.press(GamepadButton::A);
        CHECK(f.mainFocus.count(GamepadButton::A, true, false) == 1);
    }
    SUBCASE("from a handler inside it") {
        Fixture f;
        f.screen->enterFocus();
        std::optional<wb::Window*> seen;
        f.ok->destroyed.connect([&] { seen = f.ctx.inputRedirect(); });
        f.ok->clicked.connect([&] { f.screen.reset(); });
        f.ctx.queueEvent(f.main.id(), wb::GamepadEvent{GamepadButton::A, true});
        f.ctx.queueEvent(f.main.id(), wb::GamepadEvent{GamepadButton::A, false});
        f.ctx.queueEvent(f.main.id(), wb::GamepadEvent{GamepadButton::X, true});
        f.ctx.update(0);
        REQUIRE(seen.has_value());
        CHECK(*seen == nullptr);
        CHECK(f.ctx.windows().size() == 1);
        CHECK(f.mainFocus.count(GamepadButton::X, true, false) == 1);
        f.press(GamepadButton::A);
        CHECK(f.mainFocus.count(GamepadButton::A, true, false) == 1);
    }
    SUBCASE("its window destroyed first") {
        Fixture f;
        int leaves = 0;
        f.screen->left.connect([&] { ++leaves; });
        f.screen->enterFocus();
        f.ctx.destroyWindow(f.screen->window());
        CHECK(leaves == 1);
        CHECK(f.ctx.inputRedirect() == nullptr);
        CHECK_FALSE(f.screen->hasFocus());
        f.screen->pointerMove(wb::Vec2{0.5f, 0.5f});  // a no-op now
        f.screen->enterFocus();
        CHECK(f.ctx.inputRedirect() == nullptr);
        f.screen.reset();
        CHECK(f.ctx.windows().size() == 1);
    }
}

TEST_CASE("redirectInput ignores a window of another context") {
    wb::Context a, b;
    wb::Window& wa = a.createWindow({.size{10, 10}});
    b.redirectInput(&wa);
    CHECK(b.inputRedirect() == nullptr);
}

TEST_CASE("a held direction stays with the main window once the screen leaves") {
    for (const bool stick : {false, true}) {
        CAPTURE(stick);
        wb::Context ctx;
        wb::Window& main = ctx.createWindow({.size{400, 300}});
        auto& mainRec = place(main.root().add<wb::Canvas>().add<Recorder>(), 10, 10, 50, 50);
        wb::WorldScreen s(ctx, {.size{200, 100}});
        auto& a = place(s.content().add<Recorder>(), 10, 10, 50, 50);
        auto& b = place(s.content().add<Recorder>(), 10, 60, 50, 90);
        ctx.update(0);
        mainRec.focus();
        s.enterFocus();
        REQUIRE(a.hasFocus());
        if (stick) ctx.queueEvent(main.id(), wb::GamepadAxisEvent{wb::GamepadAxis::LeftY, 1.0f});
        else ctx.queueEvent(main.id(), wb::GamepadEvent{GamepadButton::DPadDown, true});
        ctx.update(0);
        CHECK(a.count(GamepadButton::DPadDown, true, false) == 1);
        CHECK(b.hasFocus());  // the press moved focus inside the screen
        ctx.queueEvent(main.id(), wb::GamepadEvent{GamepadButton::B, true});
        ctx.update(0);
        REQUIRE_FALSE(s.hasFocus());
        REQUIRE(s.window().focusedWidget() == nullptr);
        const std::size_t screenPads = a.pads.size() + b.pads.size();
        ctx.update(0.5);
        ctx.update(0.1);
        // The repeats reach the main window; the screen gets nothing and no focus.
        CHECK(mainRec.count(GamepadButton::DPadDown, true, true) == 2);
        CHECK(a.pads.size() + b.pads.size() == screenPads);
        CHECK(s.window().focusedWidget() == nullptr);
        // The release reaches the main window too.
        if (stick) ctx.queueEvent(main.id(), wb::GamepadAxisEvent{wb::GamepadAxis::LeftY, 0.0f});
        else ctx.queueEvent(main.id(), wb::GamepadEvent{GamepadButton::DPadDown, false});
        ctx.update(0);
        CHECK(mainRec.count(GamepadButton::DPadDown, false, false) == 1);
        CHECK(s.window().focusedWidget() == nullptr);
    }
}

TEST_CASE("a focused screen with nothing focusable still takes back") {
    wb::Context ctx;
    wb::Window& main = ctx.createWindow({.size{400, 300}});
    auto& mainRec = place(main.root().add<wb::Canvas>().add<Recorder>(), 10, 10, 50, 50);
    wb::WorldScreen s(ctx, {.size{200, 100}});
    auto& label = place(s.content().add<wb::Label>("info"), 10, 10, 100, 30);
    ctx.update(0);
    mainRec.focus();
    int backs = 0, leaves = 0;
    s.backRequested.connect([&] { ++backs; });
    s.left.connect([&] { ++leaves; });
    auto back = [&](const wb::Event& e) {
        ctx.queueEvent(main.id(), e);
        ctx.update(0);
    };

    const wb::Event downs[] = {wb::GamepadEvent{GamepadButton::B, true}, wb::KeyEvent{wb::Key::Escape, true},
                               wb::KeyEvent{wb::Key::Back, true}};
    int n = 0;
    for (const wb::Event& down : downs) {
        CAPTURE(down.index());
        s.enterFocus();
        REQUIRE(s.hasFocus());
        REQUIRE(s.window().focusedWidget() == nullptr);
        // An open popup closes first.
        auto& popup = s.window().overlay().add<wb::Popup>();
        popup.add<wb::Label>("tip");
        popup.open(label);
        ctx.update(0);
        back(down);
        CHECK_FALSE(popup.isOpen());
        CHECK(s.hasFocus());
        CHECK(backs == n);
        back(down);
        ++n;
        CHECK(backs == n);
        CHECK(leaves == n);
        CHECK_FALSE(s.hasFocus());
        popup.remove();
        ctx.update(0);
    }
    CHECK(mainRec.pads.empty());
    CHECK(mainRec.keys == 0);

    // With backLeaves off only backRequested fires, and other keys are not taken.
    s.setBackLeaves(false);
    s.enterFocus();
    back(wb::GamepadEvent{GamepadButton::B, true});
    CHECK(backs == 4);
    CHECK(s.hasFocus());
    CHECK(leaves == 3);
    back(wb::GamepadEvent{GamepadButton::DPadDown, true});
    back(wb::GamepadEvent{GamepadButton::DPadDown, false});
    back(wb::KeyEvent{wb::Key::Tab, true});
    CHECK(backs == 4);
    CHECK(s.hasFocus());
    CHECK(s.window().focusedWidget() == nullptr);
    CHECK(mainRec.pads.empty());
    CHECK(mainRec.keys == 0);
    CHECK(mainRec.hasFocus());
}

TEST_CASE("a leave handler that destroys the entering screen is safe") {
    wb::Context ctx;
    wb::WorldScreen first(ctx, {.size{100, 100}});
    auto second = std::make_unique<wb::WorldScreen>(ctx, wb::WorldScreenDesc{.size{100, 100}});
    place(second->content().add<Recorder>(), 0, 0, 50, 50);
    ctx.update(0);
    first.enterFocus();
    first.left.connect([&] { second.reset(); });
    second->enterFocus();  // first leaves, and its handler destroys second mid-call
    CHECK_FALSE(second);
    CHECK(ctx.inputRedirect() == nullptr);
    CHECK_FALSE(first.hasFocus());
    CHECK(ctx.windows().size() == 1);
}

TEST_CASE("an error while a screen is destroyed reaches the next update") {
    // The screen's teardown destroys an OS window whose platform destroy throws: the error is
    // stored by the flush and must reach the host, not vanish in ~WorldScreen.
    wb::Context ctx;
    wb::test::FakePlatform p;
    ctx.setPlatform(&p);
    wb::Window& os = ctx.createWindow({.detached = true});
    auto s = std::make_unique<wb::WorldScreen>(ctx, wb::WorldScreenDesc{.size{100, 100}});
    s->content().destroyed.connect([&] { ctx.destroyWindow(os); });
    ctx.update(0);
    p.throwOnDestroy = true;
    s.reset();
    CHECK(ctx.windows().empty());
    CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
    CHECK_NOTHROW(ctx.update(0));
    ctx.setPlatform(nullptr);
}

TEST_CASE("a world screen ignores the preset's safe area, overscan and margin") {
    for (const bool tv : {false, true}) {
        CAPTURE(tv);
        wb::Context ctx;
        ctx.setScalePreset(tv ? wb::presets::tv() : wb::presets::phone());
        wb::Window& main = ctx.createWindow({.size{320, 200}});
        main.setSafeInsets({4, 4, 4, 4});
        wb::WorldScreen s(ctx, {.size{320, 200}});
        s.window().setSafeInsets({4, 4, 4, 4});
        ctx.update(0);
        const float us = ctx.userScale();
        const wb::Rect full{0, 0, 320 / us, 200 / us};
        // userScale keeps applying: the layout is size / userScale.
        CHECK(s.window().layoutSize() == wb::Size{320 / us, 200 / us});
        CHECK(s.window().contentRect() == full);
        CHECK(s.window().safeRect() == full);
        CHECK(s.content().bounds() == full);
        CHECK_FALSE(s.window().respectSafeArea());
        // An ordinary window under the same preset is unchanged.
        CHECK(main.contentRect() == main.safeRect());
        CHECK(main.contentRect() != full);
        CHECK(main.root().bounds() == main.contentRect());
        // The pixels follow size * pixelsPerUnit, not userScale.
        CHECK(s.pixelSize() == wb::Size{640, 400});
    }
}

TEST_CASE("pixelSize follows a resize and a dpi change") {
    wb::Context ctx;
    wb::WorldScreen s(ctx, {.size{200, 100}, .pixelsPerUnit = 2});
    CHECK(s.pixelSize() == wb::Size{400, 200});
    s.window().resize({300, 150});
    CHECK(s.pixelSize() == wb::Size{600, 300});
    s.window().setDpiScale(1.5f);
    CHECK(s.pixelSize() == wb::Size{450, 225});
}

TEST_CASE("invalidateRender forces needsRender until markRendered") {
    Fixture f;
    (void)f.ctx.paintWindow(f.screen->window());
    f.screen->markRendered();
    REQUIRE_FALSE(f.screen->needsRender());
    f.screen->invalidateRender();  // e.g. a texture it draws was updated in place
    CHECK(f.screen->needsRender());
    (void)f.ctx.paintWindow(f.screen->window());
    CHECK(f.screen->needsRender());
    f.screen->markRendered();
    CHECK_FALSE(f.screen->needsRender());
}

TEST_CASE("a throwing redirect slot while a screen is destroyed reaches the next update") {
    wb::Context ctx;
    auto s = std::make_unique<wb::WorldScreen>(ctx, wb::WorldScreenDesc{.size{100, 100}});
    ctx.update(0);
    s->enterFocus();
    REQUIRE(s->hasFocus());
    ctx.inputRedirectChanged.connect([](wb::Window* w) {
        if (!w) throw std::runtime_error("slot");
    });
    s.reset();  // must not terminate
    CHECK(ctx.inputRedirect() == nullptr);
    CHECK(ctx.windows().empty());
    CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
    CHECK_NOTHROW(ctx.update(0));
}

TEST_CASE("a throwing redirect slot in enterFocus leaves the screen focused") {
    wb::Context ctx;
    wb::WorldScreen a(ctx, {.size{100, 100}});
    wb::WorldScreen b(ctx, {.size{100, 100}});
    ctx.update(0);
    int leaves = 0;
    a.left.connect([&] { ++leaves; });
    {
        wb::ScopedConnection c = ctx.inputRedirectChanged.connect([](wb::Window* w) {
            if (w) throw std::runtime_error("slot");
        });
        CHECK_THROWS_AS(a.enterFocus(), std::runtime_error);
    }
    // The redirect is set and the screen knows it holds it: its leave is heard.
    CHECK(a.hasFocus());
    b.enterFocus();
    CHECK(leaves == 1);
    CHECK_FALSE(a.hasFocus());
    CHECK(b.hasFocus());
    b.leaveFocus();
}

TEST_CASE("a throwing redirect slot during enterFocus still focuses the content") {
    Fixture f;
    wb::ScopedConnection c = f.ctx.inputRedirectChanged.connect([](wb::Window* w) {
        if (w) throw std::runtime_error("slot");
    });
    CHECK_THROWS(f.screen->enterFocus());
    CHECK(f.screen->hasFocus());
    CHECK(f.ctx.inputRedirect() == &f.screen->window());
    CHECK(f.screen->window().focusedWidget() == f.ok);
    CHECK(f.screen->window().focusVisible());
    c.disconnect();
    f.screen->leaveFocus();
}

TEST_CASE("a throwing redirect slot during leaveFocus still leaves") {
    Fixture f;
    int lefts = 0;
    f.screen->left.connect([&] { ++lefts; });
    f.screen->enterFocus();
    REQUIRE(f.screen->hasFocus());
    wb::ScopedConnection c = f.ctx.inputRedirectChanged.connect([](wb::Window*) { throw std::runtime_error("slot"); });
    CHECK_THROWS(f.screen->leaveFocus());
    CHECK_FALSE(f.screen->hasFocus());
    CHECK(f.ctx.inputRedirect() == nullptr);
    CHECK(lefts == 1);
    CHECK(f.screen->window().focusedWidget() == nullptr);
}
