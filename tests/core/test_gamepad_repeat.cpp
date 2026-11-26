#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::GamepadAxis;
using wb::GamepadButton;

struct Recorder : wb::Widget {
    std::vector<wb::GamepadEvent> events;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* g = std::get_if<wb::GamepadEvent>(&e)) events.push_back(*g);
        return false;
    }
    int count(GamepadButton b, bool down, bool repeat) const {
        int n = 0;
        for (const auto& e : events)
            if (e.button == b && e.down == down && e.repeat == repeat) ++n;
        return n;
    }
};

struct Fixture {
    wb::Context ctx;
    wb::Window* win;
    Fixture() {
        win = &ctx.createWindow({.size{300, 300}});
        ctx.update(0);
    }
    void axis(GamepadAxis a, float v, int id = 0) {
        ctx.queueEvent(win->id(), wb::GamepadAxisEvent{a, v, id});
        ctx.update(0);
    }
    void button(GamepadButton b, bool down, int id = 0) {
        ctx.queueEvent(win->id(), wb::GamepadEvent{b, down, id});
        ctx.update(0);
    }
};

// A 3x3 grid of buttons; focus starts at the centre.
struct GridFixture : Fixture {
    wb::Button* cell[3][3];
    GridFixture() {
        auto& g = win->root().add<wb::Grid>();
        g.setColumns({1, 1, 1});
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) {
                cell[r][c] = &g.add<wb::Button>("x");
                cell[r][c]->layout().gridColumn = c;
                cell[r][c]->layout().gridRow = r;
            }
        ctx.update(0);
        cell[1][1]->focus();
    }
    // Row and column of the focused cell, or -1.
    int at() const {
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                if (cell[r][c]->hasFocus()) return r * 3 + c;
        return -1;
    }
};

}  // namespace

TEST_CASE("the left stick moves focus once per crossing with hysteresis") {
    GridFixture f;
    REQUIRE(f.at() == 4);
    f.axis(GamepadAxis::LeftX, 0.6f);
    CHECK(f.at() == 5);
    f.axis(GamepadAxis::LeftX, 0.4f);  // held above the release level: nothing more
    CHECK(f.at() == 5);
    f.axis(GamepadAxis::LeftX, 0.3f);
    f.axis(GamepadAxis::LeftX, 0.6f);
    CHECK(f.at() == 5);  // already at the right edge: nothing to the right
    f.axis(GamepadAxis::LeftX, 0.0f);
    f.axis(GamepadAxis::LeftX, -0.6f);
    CHECK(f.at() == 4);
    f.axis(GamepadAxis::LeftX, -0.3f);
    f.axis(GamepadAxis::LeftX, -0.6f);
    CHECK(f.at() == 3);
}

TEST_CASE("the dominant axis wins on a diagonal") {
    GridFixture f;
    f.axis(GamepadAxis::LeftX, 0.6f);
    CHECK(f.at() == 5);
    f.axis(GamepadAxis::LeftX, 0.0f);
    f.cell[1][1]->focus();
    f.ctx.queueEvent(f.win->id(), wb::GamepadAxisEvent{GamepadAxis::LeftX, 0.6f, 0});
    f.ctx.queueEvent(f.win->id(), wb::GamepadAxisEvent{GamepadAxis::LeftY, 0.7f, 0});
    f.ctx.update(0);
    CHECK(f.at() == 7);  // down, not right
}

TEST_CASE("a dominant-axis change releases the old direction and presses the new one") {
    Fixture f;
    auto& r = f.win->root().add<Recorder>();
    f.ctx.update(0);
    r.focus();
    f.axis(GamepadAxis::LeftX, 0.6f);
    f.axis(GamepadAxis::LeftY, 0.9f);
    CHECK(r.count(GamepadButton::DPadRight, true, false) == 1);
    CHECK(r.count(GamepadButton::DPadRight, false, false) == 1);
    CHECK(r.count(GamepadButton::DPadDown, true, false) == 1);
}

TEST_CASE("triggers press at 0.5 and release below 0.35") {
    Fixture f;
    auto& r = f.win->root().add<Recorder>();
    f.ctx.update(0);
    r.focus();
    f.axis(GamepadAxis::LeftTrigger, 0.4f);
    CHECK(r.events.empty());
    f.axis(GamepadAxis::LeftTrigger, 0.5f);
    CHECK(r.count(GamepadButton::LeftTrigger, true, false) == 1);
    f.axis(GamepadAxis::LeftTrigger, 0.4f);
    CHECK(r.count(GamepadButton::LeftTrigger, false, false) == 0);
    f.axis(GamepadAxis::LeftTrigger, 0.3f);
    CHECK(r.count(GamepadButton::LeftTrigger, false, false) == 1);
    f.axis(GamepadAxis::RightTrigger, 1.0f);
    CHECK(r.count(GamepadButton::RightTrigger, true, false) == 1);
    CHECK(r.events.size() == 3);
}

TEST_CASE("the right stick never navigates") {
    GridFixture f;
    f.axis(GamepadAxis::RightX, 1.0f);
    f.axis(GamepadAxis::RightY, 1.0f);
    f.ctx.update(2.0);
    CHECK(f.at() == 4);
}

TEST_CASE("a consumed axis does not reach the synthesis") {
    Fixture f;
    struct Eater : Recorder {
        bool handleEvent(const wb::Event& e) override {
            Recorder::handleEvent(e);
            return std::holds_alternative<wb::GamepadAxisEvent>(e);
        }
    };
    auto& r = f.win->root().add<Eater>();
    f.ctx.update(0);
    r.focus();
    f.axis(GamepadAxis::LeftX, 1.0f);
    CHECK(r.events.empty());
}

TEST_CASE("a held D-pad repeats after 0.4 s and then every 0.1 s") {
    Fixture f;
    auto& r = f.win->root().add<Recorder>();
    f.ctx.update(0);
    r.focus();
    f.button(GamepadButton::DPadRight, true);
    auto reps = [&] { return r.count(GamepadButton::DPadRight, true, true); };
    for (int i = 0; i < 7; ++i) f.ctx.update(0.05);
    f.ctx.update(0.04);  // 0.39
    CHECK(reps() == 0);
    f.ctx.update(0.02);  // 0.41
    CHECK(reps() == 1);
    for (int i = 0; i < 6; ++i) f.ctx.update(0.05);  // 0.71
    CHECK(reps() == 4);
    f.button(GamepadButton::DPadRight, false);
    f.ctx.update(1.0);
    CHECK(reps() == 4);
}

TEST_CASE("a stick held past the threshold repeats like the D-pad") {
    GridFixture f;
    f.axis(GamepadAxis::LeftY, -0.8f);
    CHECK(f.at() == 1);
    f.ctx.update(0.45);  // repeat: moves up again... the top edge holds
    f.axis(GamepadAxis::LeftY, 0.0f);
    f.cell[1][1]->focus();
    f.axis(GamepadAxis::LeftX, 0.8f);
    CHECK(f.at() == 5);
    f.cell[1][0]->focus();
    f.ctx.update(0.45);
    CHECK(f.at() == 4);  // the repeat moved right
    f.ctx.update(0.1);
    CHECK(f.at() == 5);
}

TEST_CASE("a large dt yields one repeat per update") {
    Fixture f;
    auto& r = f.win->root().add<Recorder>();
    f.ctx.update(0);
    r.focus();
    f.button(GamepadButton::DPadDown, true);
    f.ctx.update(10.0);
    CHECK(r.count(GamepadButton::DPadDown, true, true) == 1);
    f.ctx.update(0.05);
    CHECK(r.count(GamepadButton::DPadDown, true, true) == 1);
}

TEST_CASE("unplugging a pad releases its held directions and stops the repeat") {
    Fixture f;
    auto& r = f.win->root().add<Recorder>();
    f.ctx.update(0);
    r.focus();
    f.ctx.queueGamepadDevice({3, true, wb::GamepadType::Xbox, "p"});
    f.ctx.update(0);
    std::vector<std::string> order;
    auto c = f.ctx.gamepadDisconnected.connect([&](int) { order.push_back("disconnected"); });
    f.axis(GamepadAxis::LeftX, 0.9f, 3);
    f.button(GamepadButton::DPadUp, true, 3);
    f.axis(GamepadAxis::RightTrigger, 1.0f, 3);
    const std::size_t before = r.events.size();
    f.ctx.queueGamepadDevice({3, false, wb::GamepadType::Generic, {}});
    f.ctx.update(0);
    CHECK(r.count(GamepadButton::DPadRight, false, false) == 1);
    CHECK(r.count(GamepadButton::DPadUp, false, false) == 1);
    CHECK(r.count(GamepadButton::RightTrigger, false, false) == 1);
    CHECK(r.events.size() == before + 3);
    CHECK(order == std::vector<std::string>{"disconnected"});
    f.ctx.update(5.0);
    CHECK(r.events.size() == before + 3);  // no repeats after unplugging
}

TEST_CASE("a real and a synthesised press of one direction are one hold") {
    Fixture f;
    auto& r = f.win->root().add<Recorder>();
    f.ctx.update(0);
    r.focus();
    f.button(GamepadButton::DPadRight, true);
    f.axis(GamepadAxis::LeftX, 0.9f);
    CHECK(r.count(GamepadButton::DPadRight, true, false) == 1);  // the real one only
    f.axis(GamepadAxis::LeftX, 0.0f);
    CHECK(r.count(GamepadButton::DPadRight, false, false) == 0);  // the real hold continues
    f.ctx.update(0.45);
    CHECK(r.count(GamepadButton::DPadRight, true, true) == 1);
}

TEST_CASE("removing the focused widget during a repeat stops nothing else and crashes nothing") {
    Fixture f;
    int quits = 0;
    struct Quitter : Recorder {
        int* counter = nullptr;
        bool handleEvent(const wb::Event& e) override {
            if (auto* g = std::get_if<wb::GamepadEvent>(&e); g && g->repeat) {
                ++*counter;
                remove(wb::Transition::Immediate);
            }
            return Recorder::handleEvent(e);
        }
    };
    auto& col = f.win->root().add<wb::Column>();
    auto& q = col.add<Quitter>();
    q.counter = &quits;
    auto& other = col.add<Recorder>();
    f.ctx.update(0);
    q.focus();
    f.button(GamepadButton::DPadRight, true);
    f.ctx.update(0.45);  // the repeat removes q
    f.ctx.update(0.1);
    f.ctx.update(0.1);
    CHECK(quits == 1);  // removed on its first repeat, which never came again
    other.focus();
    const int before = other.count(GamepadButton::DPadRight, true, true);
    f.ctx.update(0.1);
    CHECK(other.count(GamepadButton::DPadRight, true, true) == before + 1);  // the hold goes on
}

TEST_CASE("a real pad's hold stops when its window is destroyed") {
    Fixture f;
    auto& keep = f.win->root().add<Recorder>();
    auto& gone = f.ctx.createWindow({.size{200, 200}});
    gone.root().add<Recorder>();
    f.ctx.update(0);
    keep.focus();
    // A held D-pad direction, the stick pushed down and a trigger pulled, all to `gone`.
    f.ctx.queueEvent(gone.id(), wb::GamepadEvent{GamepadButton::DPadRight, true, 0});
    f.ctx.queueEvent(gone.id(), wb::GamepadAxisEvent{GamepadAxis::LeftY, 1.f, 0});
    f.ctx.queueEvent(gone.id(), wb::GamepadAxisEvent{GamepadAxis::LeftTrigger, 1.f, 0});
    f.ctx.update(0);
    f.ctx.update(0.45);  // repeating in `gone`
    f.ctx.destroyWindow(gone);
    for (int i = 0; i < 10; ++i) f.ctx.update(0.1);
    // Nothing of the hold reached the remaining window: no repeat, and no release either.
    CHECK(keep.events.empty());
    // The pad's next event starts afresh in the window it is queued to.
    f.button(GamepadButton::DPadRight, false);  // the stale release: there is no hold to end
    f.button(GamepadButton::DPadLeft, true);
    f.ctx.update(0.45);
    CHECK(keep.count(GamepadButton::DPadLeft, true, false) == 1);
    CHECK(keep.count(GamepadButton::DPadLeft, true, true) == 1);
    CHECK(keep.count(GamepadButton::DPadDown, true, true) == 0);
}

TEST_CASE("setNavRepeat with a zero delay disables repeat") {
    Fixture f;
    auto& r = f.win->root().add<Recorder>();
    f.ctx.update(0);
    r.focus();
    f.ctx.setNavRepeat(0, 0.1);
    f.button(GamepadButton::DPadLeft, true);
    f.ctx.update(5.0);
    CHECK(r.count(GamepadButton::DPadLeft, true, true) == 0);
    f.button(GamepadButton::DPadLeft, false);
    f.ctx.setNavRepeat(std::numeric_limits<double>::quiet_NaN(), 0.1);
    f.button(GamepadButton::DPadLeft, true);
    f.ctx.update(5.0);
    CHECK(r.count(GamepadButton::DPadLeft, true, true) == 0);
}

TEST_CASE("setNavRepeat changes the timing and clamps the interval") {
    Fixture f;
    auto& r = f.win->root().add<Recorder>();
    f.ctx.update(0);
    r.focus();
    f.ctx.setNavRepeat(0.2, 0.0);  // the interval is clamped to 1/240 s
    f.button(GamepadButton::DPadLeft, true);
    f.ctx.update(0.19);
    CHECK(r.count(GamepadButton::DPadLeft, true, true) == 0);
    f.ctx.update(0.02);
    CHECK(r.count(GamepadButton::DPadLeft, true, true) == 1);
    f.ctx.update(0.001);  // under 1/240: not yet
    CHECK(r.count(GamepadButton::DPadLeft, true, true) == 1);
    f.ctx.update(0.01);
    CHECK(r.count(GamepadButton::DPadLeft, true, true) == 2);
}

TEST_CASE("setNavRepeat counts a non-finite interval as the 1/240 s minimum") {
    for (const double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        CAPTURE(bad);
        Fixture f;
        auto& r = f.win->root().add<Recorder>();
        f.ctx.update(0);
        r.focus();
        f.ctx.setNavRepeat(0.2, bad);
        f.button(GamepadButton::DPadLeft, true);
        f.ctx.update(0.21);
        CHECK(r.count(GamepadButton::DPadLeft, true, true) == 1);
        f.ctx.update(0.001);  // under 1/240: not yet
        CHECK(r.count(GamepadButton::DPadLeft, true, true) == 1);
        f.ctx.update(0.01);
        CHECK(r.count(GamepadButton::DPadLeft, true, true) == 2);
        f.ctx.update(0.01);
        CHECK(r.count(GamepadButton::DPadLeft, true, true) == 3);
    }
}

TEST_CASE("A and B repeats never activate, reject or dismiss") {
    {
        Fixture f;
        auto& btn = f.win->root().add<wb::Button>("b");
        int clicks = 0;
        btn.onClick([&] { ++clicks; });
        f.ctx.update(0);
        btn.focus();
        f.ctx.queueEvent(f.win->id(), wb::GamepadEvent{GamepadButton::A, true, 0, true});
        f.ctx.update(0);
        CHECK(clicks == 0);
        f.button(GamepadButton::A, true);
        CHECK(clicks == 1);
    }
    {
        Fixture f;
        auto& d = f.win->overlay().add<wb::Dialog>("T");
        d.addButton("OK", wb::Dialog::Accepted, true);
        std::vector<int> results;
        d.onFinished([&](int r) { results.push_back(r); });
        d.open();
        f.ctx.queueEvent(f.win->id(), wb::GamepadEvent{GamepadButton::B, true, 0, true});
        f.ctx.update(0);
        CHECK(results.empty());
        f.button(GamepadButton::B, true);
        CHECK(results == std::vector<int>{wb::Dialog::Rejected});
    }
}

TEST_CASE("an event queued while routing is routed in the same update") {
    Fixture f;
    struct Chain : Recorder {
        wb::Context* ctx = nullptr;
        wb::WindowId win{};
        int left = 3;
        bool handleEvent(const wb::Event& e) override {
            Recorder::handleEvent(e);
            if (std::holds_alternative<wb::GamepadEvent>(e) && left > 0) {
                --left;
                ctx->queueEvent(win, wb::GamepadEvent{GamepadButton::X, true, 0});
            }
            return false;
        }
    };
    auto& r = f.win->root().add<Chain>();
    r.ctx = &f.ctx;
    r.win = f.win->id();
    f.ctx.update(0);
    r.focus();
    f.button(GamepadButton::A, true);
    CHECK(r.events.size() == 4);  // the A and its three chained Xs, in one update
}

TEST_CASE("draining stops after 8 passes and the rest waits for the next update") {
    Fixture f;
    struct Forever : Recorder {
        wb::Context* ctx = nullptr;
        wb::WindowId win{};
        bool handleEvent(const wb::Event& e) override {
            Recorder::handleEvent(e);
            if (std::holds_alternative<wb::GamepadEvent>(e))
                ctx->queueEvent(win, wb::GamepadEvent{GamepadButton::X, true, 0});
            return false;
        }
    };
    auto& r = f.win->root().add<Forever>();
    r.ctx = &f.ctx;
    r.win = f.win->id();
    f.ctx.update(0);
    r.focus();
    f.button(GamepadButton::A, true);
    // Two drains per update (before and after the poll), 8 passes each, at most.
    CHECK(r.events.size() <= 16);
    CHECK(r.events.size() >= 8);
    const std::size_t n = r.events.size();
    f.ctx.update(0);
    CHECK(r.events.size() > n);
}

TEST_CASE("a stick press then a D-pad press of one direction is one down and one up") {
    Fixture f;
    auto& r = f.win->root().add<Recorder>();
    f.ctx.update(0);
    r.focus();
    f.axis(GamepadAxis::LeftX, 0.9f);
    f.button(GamepadButton::DPadRight, true);
    f.button(GamepadButton::DPadRight, false);  // the stick still holds it
    CHECK(r.count(GamepadButton::DPadRight, true, false) == 1);
    CHECK(r.count(GamepadButton::DPadRight, false, false) == 0);
    f.axis(GamepadAxis::LeftX, 0.0f);
    CHECK(r.count(GamepadButton::DPadRight, true, false) == 1);
    CHECK(r.count(GamepadButton::DPadRight, false, false) == 1);
}

TEST_CASE("a D-pad press then a stick press, the D-pad released first, is one down and one up") {
    Fixture f;
    auto& r = f.win->root().add<Recorder>();
    f.ctx.update(0);
    r.focus();
    f.button(GamepadButton::DPadRight, true);
    f.axis(GamepadAxis::LeftX, 0.9f);
    f.button(GamepadButton::DPadRight, false);  // the stick still holds it
    CHECK(r.count(GamepadButton::DPadRight, false, false) == 0);
    f.ctx.update(0.45);
    CHECK(r.count(GamepadButton::DPadRight, true, true) == 1);  // the hold goes on
    f.axis(GamepadAxis::LeftX, 0.0f);
    CHECK(r.count(GamepadButton::DPadRight, true, false) == 1);
    CHECK(r.count(GamepadButton::DPadRight, false, false) == 1);
    const std::size_t n = r.events.size();
    f.ctx.update(2.0);
    CHECK(r.events.size() == n);
}

TEST_CASE("a widget that starts consuming the stick lets a held direction release") {
    Fixture f;
    struct Eater : Recorder {
        bool eat = false;
        bool handleEvent(const wb::Event& e) override {
            Recorder::handleEvent(e);
            return eat && std::holds_alternative<wb::GamepadAxisEvent>(e);
        }
    };
    auto& r = f.win->root().add<Eater>();
    f.ctx.update(0);
    r.focus();
    f.axis(GamepadAxis::LeftX, 0.9f);
    CHECK(r.count(GamepadButton::DPadRight, true, false) == 1);
    r.eat = true;
    f.axis(GamepadAxis::LeftX, 0.0f);  // consumed, but it counts as centred
    CHECK(r.count(GamepadButton::DPadRight, false, false) == 1);
    const std::size_t n = r.events.size();
    f.ctx.update(2.0);
    CHECK(r.events.size() == n);
    f.axis(GamepadAxis::LeftX, 0.9f);  // a consumed axis never presses
    CHECK(r.count(GamepadButton::DPadRight, true, false) == 1);
}
