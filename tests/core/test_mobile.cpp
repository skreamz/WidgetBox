#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::Key;

void checkRect(wb::Rect r, wb::Rect want) {
    CHECK(r.x == doctest::Approx(want.x));
    CHECK(r.y == doctest::Approx(want.y));
    CHECK(r.w == doctest::Approx(want.w));
    CHECK(r.h == doctest::Approx(want.h));
}

void key(wb::Context& c, wb::Window& w, Key k, bool down = true, bool repeat = false) {
    c.queueEvent(w.id(), wb::KeyEvent{k, down, repeat});
    c.update(0);
}

// A focusable widget that takes text input.
struct TextProbe : wb::Widget {
    bool focusable() const override { return true; }
    bool acceptsTextInput() const override { return true; }
};

// A focusable widget that consumes Back.
struct BackEater : wb::Widget {
    int backs = 0;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        auto* k = std::get_if<wb::KeyEvent>(&e);
        if (!k || k->key != Key::Back) return false;
        ++backs;
        return true;
    }
};

using Calls = std::vector<std::pair<wb::WindowId, bool>>;

}  // namespace

TEST_CASE("the root is laid out inside the safe insets") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {400, 800}});
    w.setSafeInsets({0, 48, 0, 34});
    ctx.update(0);
    checkRect(w.root().bounds(), {0, 48, 400, 718});
    checkRect(w.contentRect(), {0, 48, 400, 718});
    ctx.setUserScale(2);
    ctx.update(0);
    checkRect(w.root().bounds(), {0, 24, 200, 359});
}

TEST_CASE("children of the root are laid out inside the safe insets and hit there") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {400, 800}});
    w.setSafeInsets({10, 48, 20, 34});
    auto& col = w.root().add<wb::Column>();
    auto& a = col.add<wb::Button>("a");
    a.layout().stretch = 1;
    auto& b = col.add<wb::Button>("b");
    b.layout().stretch = 1;
    ctx.update(0);
    checkRect(col.bounds(), {10, 48, 370, 718});
    const wb::Rect ra = a.bounds(), rb = b.bounds();
    CHECK(ra.x >= 10);
    CHECK(ra.y >= 48);
    CHECK(rb.x + rb.w <= 380);
    CHECK(rb.y + rb.h <= 766);
    CHECK(ra.y < rb.y);
    // The pointer is in window coordinates: a tap at the top of the content lands on a.
    int clicks = 0;
    a.onClick([&] { ++clicks; });
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {ra.x + 1, ra.y + 1}});
    ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, {ra.x + 1, ra.y + 1}});
    ctx.update(0);
    CHECK(clicks == 1);
}

TEST_CASE("setSafeInsets cleans NaN and negatives and is a no-op when unchanged") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {400, 800}});
    ctx.update(0);
    wb::test::clearRedraw(ctx);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    w.setSafeInsets({nan, -5, 12, std::numeric_limits<float>::infinity()});
    const wb::Insets s = w.safeInsets();
    CHECK(s.left == 0);
    CHECK(s.top == 0);
    CHECK(s.right == 12);
    CHECK(s.bottom == 0);
    CHECK(ctx.needsRedraw());
    ctx.update(0);
    checkRect(w.root().bounds(), {0, 0, 388, 800});

    wb::test::clearRedraw(ctx);
    w.setSafeInsets({-1, nan, 12, -3});  // cleans to the same insets
    CHECK_FALSE(ctx.needsRedraw());
}

TEST_CASE("respectSafeArea false lays the root out over the whole window") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {400, 800}});
    CHECK(w.respectSafeArea());
    w.setSafeInsets({10, 20, 30, 40});
    w.setRespectSafeArea(false);
    CHECK_FALSE(w.respectSafeArea());
    ctx.update(0);
    checkRect(w.root().bounds(), {0, 0, 400, 800});
    w.setRespectSafeArea(true);
    ctx.update(0);
    checkRect(w.root().bounds(), {10, 20, 360, 740});
}

TEST_CASE("the background clear still covers the whole window") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {400, 800}});
    w.setClearBackground(true);
    w.setSafeInsets({10, 10, 10, 10});
    ctx.update(0);
    const auto& dl = ctx.paintWindow(w);
    REQUIRE_FALSE(dl.vertices.empty());
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const auto& v : dl.vertices) {
        x0 = std::min(x0, v.pos.x); y0 = std::min(y0, v.pos.y);
        x1 = std::max(x1, v.pos.x); y1 = std::max(y1, v.pos.y);
    }
    CHECK(x0 == doctest::Approx(0));
    CHECK(y0 == doctest::Approx(0));
    CHECK(x1 == doctest::Approx(400));
    CHECK(y1 == doctest::Approx(800));
}

TEST_CASE("an unhandled Back key emits backRequested once per press") {
    wb::Context ctx;
    auto& w = ctx.createWindow({});
    int count = 0;
    w.backRequested.connect([&] {
        CHECK(ctx.dispatching());
        ++count;
    });
    key(ctx, w, Key::Back);
    key(ctx, w, Key::Back, true, true);
    key(ctx, w, Key::Back, false);
    CHECK(count == 1);

    SUBCASE("also with a focused widget that ignores it") {
        auto& b = w.root().add<wb::Button>("b");
        b.focus();
        key(ctx, w, Key::Back);
        CHECK(count == 2);
    }
}

TEST_CASE("a focused widget that handles Back suppresses backRequested") {
    wb::Context ctx;
    auto& w = ctx.createWindow({});
    auto& eater = w.root().add<BackEater>();
    eater.focus();
    int count = 0;
    w.backRequested.connect([&] { ++count; });
    key(ctx, w, Key::Back);
    CHECK(eater.backs == 1);
    CHECK(count == 0);
}

TEST_CASE("focusing a text-input widget starts text input and blurring stops it") {
    wb::test::FakePlatform p;
    wb::Context ctx;
    ctx.setPlatform(&p);
    auto& w = ctx.createWindow({});
    auto& probe = w.root().add<TextProbe>();
    auto& button = w.root().add<wb::Button>("b");
    CHECK_FALSE(button.acceptsTextInput());
    probe.focus();
    CHECK(p.textInput == Calls{{w.id(), true}});
    button.focus();
    CHECK(p.textInput == Calls{{w.id(), true}, {w.id(), false}});
    button.focus();  // unchanged focus: no call
    CHECK(p.textInput.size() == 2);
}

TEST_CASE("moving focus between two text-input widgets makes no platform call") {
    wb::test::FakePlatform p;
    wb::Context ctx;
    ctx.setPlatform(&p);
    auto& w = ctx.createWindow({});
    auto& a = w.root().add<TextProbe>();
    auto& b = w.root().add<TextProbe>();
    a.focus();
    b.focus();
    CHECK(p.textInput == Calls{{w.id(), true}});
}

TEST_CASE("tapping a different text-input widget re-asserts text input after the IME was hidden") {
    wb::test::FakePlatform p;
    wb::Context ctx;
    ctx.setPlatform(&p);
    auto& w = ctx.createWindow({.size = {200, 100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<TextProbe>();
    auto& b = row.add<TextProbe>();
    a.layout().stretch = 1;
    b.layout().stretch = 1;
    ctx.update(0);
    auto tap = [&](wb::Widget& t) {
        decltype(wb::PointerEvent{}.pos) pt{t.bounds().x + 5, t.bounds().y + 5};
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Touch, pt});
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Touch, pt});
        ctx.update(0);
    };
    tap(a);
    tap(b);
    CHECK(b.hasFocus());
    CHECK(p.textInput == Calls{{w.id(), true}, {w.id(), true}});
}

TEST_CASE("destroying or hiding the focused text-input widget stops text input") {
    wb::test::FakePlatform p;
    wb::Context ctx;
    ctx.setPlatform(&p);
    auto& w = ctx.createWindow({});
    auto& probe = w.root().add<TextProbe>();
    probe.focus();
    REQUIRE(p.textInput == Calls{{w.id(), true}});

    SUBCASE("destroy") {
        probe.remove();
        ctx.update(0);
        CHECK(p.textInput == Calls{{w.id(), true}, {w.id(), false}});
    }
    SUBCASE("hide") {
        probe.setVisible(false);
        CHECK(p.textInput == Calls{{w.id(), true}, {w.id(), false}});
    }
}

TEST_CASE("a throwing setTextInput on the destruction path is swallowed") {
    struct ThrowingPlatform : wb::test::FakePlatform {
        bool throwOnTextInput = false;
        void setTextInput(wb::WindowId id, const std::optional<wb::TextInputOptions>& options) override {
            FakePlatform::setTextInput(id, options);
            if (throwOnTextInput) throw std::runtime_error("setTextInput failed");
        }
    } p;
    wb::Context ctx;
    ctx.setPlatform(&p);
    auto& w = ctx.createWindow({});
    auto& probe = w.root().add<TextProbe>();
    probe.focus();
    p.throwOnTextInput = true;
    CHECK_NOTHROW(probe.remove());
    CHECK(p.textInput == Calls{{w.id(), true}, {w.id(), false}});
}

TEST_CASE("a tap on the focused text-input widget asks for text input again") {
    // The user may hide the on-screen keyboard while the field keeps focus (Android Back): a
    // re-tap must bring it back, so it re-asserts text input even though focus is unchanged.
    wb::test::FakePlatform p;
    wb::Context ctx;
    ctx.setPlatform(&p);
    auto& w = ctx.createWindow({.size{100, 100}});
    auto& probe = w.root().add<TextProbe>();
    ctx.update(0);
    const auto tap = [&] {
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {5, 5}});
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, {5, 5}});
        ctx.update(0);
    };
    tap();
    REQUIRE(probe.hasFocus());
    CHECK(p.textInput == Calls{{w.id(), true}});
    tap();
    CHECK(p.textInput == Calls{{w.id(), true}, {w.id(), true}});
    probe.focus();  // a programmatic focus of the focused widget still makes no call
    CHECK(p.textInput.size() == 2);
}

TEST_CASE("a tap on a focused widget that takes no text input makes no text-input call") {
    wb::test::FakePlatform p;
    wb::Context ctx;
    ctx.setPlatform(&p);
    auto& w = ctx.createWindow({.size{100, 100}});
    auto& button = w.root().add<wb::Button>("b");
    ctx.update(0);
    for (int i = 0; i < 2; ++i) {
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {5, 5}});
        ctx.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, {5, 5}});
        ctx.update(0);
    }
    REQUIRE(button.hasFocus());
    CHECK(p.textInput.empty());
}

TEST_CASE("a throwing focused or blurred handler still syncs text input") {
    wb::test::FakePlatform p;
    wb::Context ctx;
    ctx.setPlatform(&p);
    auto& w = ctx.createWindow({});
    auto& probe = w.root().add<TextProbe>();
    auto& button = w.root().add<wb::Button>("b");
    SUBCASE("focused") {
        probe.focused.connect([] { throw std::runtime_error("focused failed"); });
        CHECK_THROWS_WITH_AS(probe.focus(), "focused failed", std::runtime_error);
        CHECK(probe.hasFocus());
        CHECK(p.textInput == Calls{{w.id(), true}});
    }
    SUBCASE("blurred") {
        probe.focus();
        probe.blurred.connect([] { throw std::runtime_error("blurred failed"); });
        CHECK_THROWS_WITH_AS(button.focus(), "blurred failed", std::runtime_error);
        CHECK(button.hasFocus());
        CHECK(p.textInput == Calls{{w.id(), true}, {w.id(), false}});
    }
}

TEST_CASE("setPlatform moves active text input to the new platform") {
    wb::test::FakePlatform p1, p2;
    wb::Context ctx;
    ctx.setPlatform(&p1);
    auto& w = ctx.createWindow({});
    auto& probe = w.root().add<TextProbe>();
    probe.focus();
    REQUIRE(p1.textInput == Calls{{w.id(), true}});
    ctx.setPlatform(&p2);
    CHECK(p1.textInput == Calls{{w.id(), true}, {w.id(), false}});
    CHECK(p2.textInput == Calls{{w.id(), true}});
    ctx.setPlatform(nullptr);
    CHECK(p2.textInput == Calls{{w.id(), true}, {w.id(), false}});
    // Without active text input, a platform change makes no call.
    probe.remove();
    ctx.update(0);
    ctx.setPlatform(&p1);
    CHECK(p1.textInput.size() == 2);
}

TEST_CASE("destroying a window whose text-input widget has focus stops text input") {
    wb::test::FakePlatform p;
    wb::Context ctx;
    ctx.setPlatform(&p);
    auto& w = ctx.createWindow({.detached = true});
    const wb::WindowId id = w.id();
    auto& probe = w.root().add<TextProbe>();
    probe.focus();
    REQUIRE(p.textInput == Calls{{id, true}});
    CHECK_NOTHROW(ctx.destroyWindow(w));
    // The platform window is destroyed first, so the stop names an id the platform no longer
    // knows (PlatformBackend::setTextInput ignores those).
    CHECK(p.destroyed == std::vector<wb::WindowId>{id});
    CHECK(p.textInput == Calls{{id, true}, {id, false}});
}

TEST_CASE("without a platform, text-input focus changes are silent") {
    wb::Context ctx;
    auto& w = ctx.createWindow({});
    auto& probe = w.root().add<TextProbe>();
    auto& button = w.root().add<wb::Button>("b");
    CHECK_NOTHROW(probe.focus());
    CHECK(probe.hasFocus());
    CHECK_NOTHROW(button.focus());
    CHECK_NOTHROW(probe.focus());
    CHECK_NOTHROW(probe.remove());
}

TEST_CASE("Context::suspended follows suspend and resume") {
    wb::Context ctx;
    CHECK_FALSE(ctx.suspended());
    ctx.suspend();
    CHECK(ctx.suspended());
    ctx.resume();
    CHECK_FALSE(ctx.suspended());
}
