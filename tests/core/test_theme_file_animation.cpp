#include <doctest/doctest.h>

#include <map>
#include <memory>
#include <optional>
#include <string>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widgets.hpp"

// Layer 3a: hot reload of a theme file's animations replaces the running ones by name.

using doctest::Approx;

namespace {

// A looping pulse, opacity 1 to 0.5, linear, `seconds` per iteration, played on hover.
std::string pulseTheme(const char* seconds) {
    return std::string("@base dark;\n@animation pulse {\n    duration: ") + seconds +
           ";\n    repeat: infinite;\n    ease: linear;\n    from { opacity: 1 }\n    to { opacity: 0.5 }\n}\n"
           "Button:hover { on-enter: pulse }\n";
}

// A theme file served from memory (watch off), a window and a hovered Button whose pulse has
// run 0.3 s.
struct Scene {
    std::shared_ptr<std::map<std::string, std::string>> files = std::make_shared<std::map<std::string, std::string>>();
    wb::Context ctx;
    std::optional<wb::ThemeFile> file;
    wb::Button* button = nullptr;

    Scene() {
        (*files)["anim.wbtheme"] = pulseTheme("1");
        file.emplace(ctx, "anim.wbtheme",
                     wb::ThemeFileOptions{.watch = false,
                                          .read = [map = files](const std::string& p) -> std::optional<std::string> {
                                              auto it = map->find(p);
                                              if (it == map->end()) return std::nullopt;
                                              return it->second;
                                          }});
        REQUIRE(file->ok());
        ctx.setTheme(file->theme());
        auto& win = ctx.createWindow({.size{400, 300}});
        auto& canvas = win.root().add<wb::Canvas>();
        button = &canvas.add<wb::Button>("go");
        button->layout().offsets = {0, 0, 100, 20};
        ctx.update(0);
        wb::test::setState(*button, wb::WidgetState::Hovered);
        ctx.update(0);
        ctx.update(0.3);
        REQUIRE(ctx.animator().running() == 1);
        REQUIRE(button->opacity() == Approx(0.85));
    }
    ~Scene() { file.reset(); }  // before the Context
};

}  // namespace

TEST_CASE("a hot reload retimes a running looping animation") {
    Scene s;
    (*s.files)["anim.wbtheme"] = pulseTheme("2");
    CHECK(s.file->reload());
    CHECK(s.file->ok());
    s.ctx.update(0.1);
    // The new definition at the same elapsed time, 0.4 s: 1 - 0.5 * 0.2 (the old one gives 0.8).
    CHECK(s.button->opacity() == Approx(0.9));
    CHECK(s.ctx.animator().running() == 1);
    s.ctx.update(1.6);  // 2.0 s: the second iteration starts at 1 again
    CHECK(s.button->opacity() == Approx(1));
    s.ctx.update(0.4);
    CHECK(s.button->opacity() == Approx(0.9));
}

TEST_CASE("a reload that removes an animation stops its instances with revert") {
    Scene s;
    (*s.files)["anim.wbtheme"] = "@base dark;\nButton:hover { radius: 3 }\n";
    CHECK(s.file->reload());
    s.ctx.update(0.1);
    CHECK(s.ctx.animator().running() == 0);
    CHECK(s.button->opacity() == Approx(1));  // reverted to its value before the start
    CHECK(s.file->theme()->animationNames().empty());
}

TEST_CASE("a failed reload keeps the running animations") {
    Scene s;
    (*s.files)["anim.wbtheme"] = pulseTheme("2") + "Button { radius: }\n";
    CHECK_FALSE(s.file->reload());
    CHECK_FALSE(s.file->ok());
    s.ctx.update(0.1);
    CHECK(s.ctx.animator().running() == 1);
    CHECK(s.button->opacity() == Approx(0.8));  // the old definition at 0.4 s
    CHECK(s.file->theme()->animation("pulse"));
}

// ---- Final review fixes: displaced animations, looping triggers and idle ----

namespace {

std::shared_ptr<wb::Theme> parsed(const char* src) {
    auto r = wb::parseTheme(src);
    for (const auto& d : r.diagnostics) MESSAGE(d.message);
    REQUIRE(r.ok());
    return r.theme;
}

constexpr const char* kPopIn = R"(@base dark;
@animation pop-in { duration: 0.3; from { opacity: 0; scale: 0.8 } }
)";

// How many of `frames` updates of 1/60 s request a redraw (each one painted, as an app would).
int redrawsOver(wb::Context& ctx, wb::Window& win, int frames) {
    int redraws = 0;
    for (int i = 0; i < frames; ++i) {
        wb::test::clearRedraw(ctx);
        ctx.update(1.0 / 60);
        if (ctx.needsRedraw()) {
            ++redraws;
            ctx.paintWindow(win);
        }
    }
    return redraws;
}

}  // namespace

TEST_CASE("a Popup's pop-in closed and reopened quickly ends at its resting values") {
    wb::Context ctx;
    ctx.setTheme(parsed((std::string(kPopIn) + "Popup { on-appear: pop-in }\n").c_str()));
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& anchor = win.root().add<wb::Button>("Open");
    auto& pop = win.overlay().add<wb::Popup>();
    pop.add<wb::Label>("hello");
    ctx.update(0);
    pop.open(anchor);
    for (int i = 0; i < 6; ++i) ctx.update(1.0 / 60);  // 0.1 s into the pop-in
    REQUIRE(pop.opacity() < 0.5f);
    pop.close();
    ctx.update(1.0 / 60);
    pop.open(anchor);
    ctx.update(0);
    // The reopened pop-in starts from its 0% key and returns to the values from before the
    // first one (its implicit 100% key), not to the half-finished ones it displaced.
    for (int i = 0; i < 30; ++i) ctx.update(1.0 / 60);
    CHECK(ctx.animator().running() == 0);
    CHECK(pop.opacity() == Approx(1));
    CHECK(pop.renderTransform().scale.x == Approx(1));
    CHECK(pop.renderTransform().scale.y == Approx(1));
}

TEST_CASE("a panel hidden and re-shown during its pop-in ends at its resting values") {
    wb::Context ctx;
    ctx.setTheme(parsed((std::string(kPopIn) + "Panel.p { on-appear: pop-in }\n").c_str()));
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& p = win.root().add<wb::Panel>();
    p.setTag("p");
    p.setVisible(false, wb::Transition::Immediate);
    ctx.update(0);
    for (int round = 0; round < 3; ++round) {  // toggled quickly, three times
        p.setVisible(true);
        for (int i = 0; i < 6; ++i) ctx.update(1.0 / 60);
        p.setVisible(false, wb::Transition::Immediate);
        ctx.update(1.0 / 60);
    }
    p.setVisible(true);
    for (int i = 0; i < 30; ++i) ctx.update(1.0 / 60);
    CHECK(ctx.animator().running() == 0);
    CHECK(p.opacity() == Approx(1));
    CHECK(p.renderTransform().scale.x == Approx(1));
}

TEST_CASE("an exit that interrupts a pop-in restores the values from before the pop-in") {
    wb::Context ctx;
    ctx.setTheme(parsed(R"(@base dark;
@animation pop-in { duration: 0.3; from { opacity: 0; scale: 0.8 } to { opacity: 1; scale: 1 } }
@animation fade-out { duration: 0.2; to { opacity: 0 } }
Panel.p { on-appear: pop-in; on-disappear: fade-out })"));
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& p = win.root().add<wb::Panel>();
    p.setTag("p");
    p.setVisible(false, wb::Transition::Immediate);
    ctx.update(0);
    p.setVisible(true);
    for (int i = 0; i < 6; ++i) ctx.update(1.0 / 60);
    const float mid = p.opacity();
    REQUIRE(mid < 0.5f);
    p.setVisible(false);  // the exit starts from the half-finished opacity (no jump)
    CHECK(p.exiting());
    CHECK(p.opacity() == Approx(mid));
    for (int i = 0; i < 60; ++i) ctx.update(1.0 / 60);
    CHECK_FALSE(p.exiting());
    CHECK(p.opacity() == Approx(1));  // the hidden panel is restored: the next show starts clean
    p.setVisible(true, wb::Transition::Immediate);  // shown without an appear
    for (int i = 0; i < 30; ++i) ctx.update(1.0 / 60);
    CHECK(p.opacity() == Approx(1));
    CHECK(p.renderTransform().scale.x == Approx(1));
}

TEST_CASE("a Revert fill after a displacement restores the style from before the first animation") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& b = win.root().add<wb::Button>("go");
    ctx.update(0);
    const wb::Color theme = b.style().background;
    const wb::Color red{255, 0, 0, 255}, blue{0, 0, 255, 255};
    wb::animate(b).duration(1).color(wb::AnimProperty::Background, red, blue);
    ctx.update(0.5);
    REQUIRE(b.style().background != theme);
    auto h = wb::animate(b).duration(1).fill(wb::AnimFill::Revert).colorTo(wb::AnimProperty::Background, red).start();
    ctx.update(0.5);
    h.stop();
    CHECK(b.style().background == theme);
    ctx.update(0);
    CHECK(b.style().background == theme);
}

TEST_CASE("a looping on-enter stops with revert when its state is left") {
    wb::Context ctx;
    ctx.setTheme(parsed(R"(@base dark;
@animation pulse { duration: 0.4; repeat: infinite; yoyo: true; from { scale: 1 } to { scale: 1.1 } }
Button:hover { on-enter: pulse })"));
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& b = win.root().add<wb::Button>("OK");
    ctx.update(0);
    wb::test::setState(b, wb::WidgetState::Hovered);
    for (int i = 0; i < 10; ++i) ctx.update(1.0 / 60);
    REQUIRE(ctx.animator().running() == 1);
    REQUIRE(b.renderTransform().scale.x > 1.01f);
    wb::test::setState(b, wb::WidgetState::Hovered | wb::WidgetState::Pressed);  // the same enter: it runs on
    ctx.update(1.0 / 60);
    CHECK(ctx.animator().running() == 1);
    wb::test::setState(b, wb::WidgetState::Normal);
    ctx.update(0);
    CHECK(ctx.animator().running() == 0);
    CHECK(b.renderTransform().scale.x == 1);
    ctx.update(1);  // the hover's style transition ends
    CHECK(redrawsOver(ctx, win, 60) == 0);  // idle
}

TEST_CASE("a leave animation takes the property from a looping on-enter") {
    wb::Context ctx;
    ctx.setTheme(parsed(R"(@base dark;
@animation pulse { duration: 0.4; repeat: infinite; yoyo: true; ease: linear; from { scale: 1; opacity: 0.5 } to { scale: 1.2; opacity: 0.5 } }
@animation settle { duration: 0.2; ease: linear; to { scale: 1 } }
Button:hover { on-enter: pulse; on-leave: settle })"));
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& b = win.root().add<wb::Button>("OK");
    ctx.update(0);
    wb::test::setState(b, wb::WidgetState::Hovered);
    ctx.update(0);
    ctx.update(0.2);
    const float mid = b.renderTransform().scale.x;
    REQUIRE(mid == Approx(1.1));
    wb::test::setState(b, wb::WidgetState::Normal);
    ctx.update(0);
    // settle took the scale and starts where the pulse was; the pulse's other values revert.
    CHECK(b.renderTransform().scale.x == Approx(mid));
    CHECK(b.opacity() == Approx(1));
    CHECK(ctx.animator().running() == 1);
    ctx.update(0.1);
    CHECK(b.renderTransform().scale.x == Approx(1.05));
    ctx.update(0.2);
    CHECK(ctx.animator().running() == 0);
    CHECK(b.renderTransform().scale.x == Approx(1));
}

TEST_CASE("looping trigger animations on hidden widgets request no redraws and let the app sleep") {
    wb::Context ctx;
    ctx.setTheme(parsed(R"(@base dark;
@animation spin { duration: 1; ease: linear; repeat: infinite; from { rotate: 0 } to { rotate: 360 } }
@animation pulse { duration: 0.4; repeat: infinite; yoyo: true; from { scale: 1 } to { scale: 1.1 } }
Panel.spinner { on-appear: spin }
Button:hover { on-enter: pulse })"));
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& loading = win.root().add<wb::Column>();
    auto& spinner = loading.add<wb::Panel>();
    spinner.setTag("spinner");
    auto& b = win.root().add<wb::Button>("OK");
    ctx.update(0);
    CHECK(redrawsOver(ctx, win, 10) == 10);  // the spinner is seen spinning
    loading.setVisible(false);  // the loading screen is done
    wb::test::setState(b, wb::WidgetState::Hovered);
    ctx.update(1.0 / 60);
    wb::test::setState(b, wb::WidgetState::Normal);  // hover left
    ctx.update(1.0 / 60);
    ctx.update(1);  // the hover's style transition ends
    CHECK(redrawsOver(ctx, win, 120) == 0);
    CHECK_FALSE(ctx.timeUntilNextTimer());  // nothing to wake for
    CHECK(b.renderTransform().scale.x == 1);
    // Shown again, the spinner animates (and redraws) again.
    loading.setVisible(true);
    CHECK(redrawsOver(ctx, win, 10) == 10);
}

TEST_CASE("a finite animation on a hidden widget wakes the app at its end") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& p = win.root().add<wb::Panel>();
    ctx.update(0);
    p.setVisible(false, wb::Transition::Immediate);
    bool done = false;
    wb::animate(p).duration(2).fade(0, 1).onFinish([&](wb::AnimationEnd) { done = true; });
    ctx.update(0.5);
    const auto wait = ctx.timeUntilNextTimer();
    REQUIRE(wait);
    CHECK(*wait == Approx(1.5));
    CHECK(redrawsOver(ctx, win, 6) == 0);
    ctx.update(1.5);
    ctx.update(0);
    CHECK(done);
}

TEST_CASE("an animation whose target is scaled to nothing requests no redraws") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& parent = win.root().add<wb::Panel>();
    auto& child = parent.add<wb::Panel>();
    ctx.update(0);
    wb::RenderTransform zero;
    zero.scale = {0, 0};
    parent.setRenderTransform(zero);
    ctx.update(0);
    wb::animate(child).duration(1).ease(wb::Ease::Linear).rotate(0, 360).repeat(-1);
    CHECK(redrawsOver(ctx, win, 30) == 0);
    parent.setRenderTransform({});
    CHECK(redrawsOver(ctx, win, 5) == 5);
}

TEST_CASE("an animation that grows its own target from scale 0 redraws every frame") {
    wb::Context ctx;
    ctx.setTheme(parsed(R"(@base dark;
@animation pop { duration: 0.5; ease: linear; from { scale: 0 } }
@animation hold { duration: 1; ease: linear; 0% { scale: 0 } 50% { scale: 0 } 100% { scale: 1 } }
Panel.p { on-appear: pop }
Panel.h { on-appear: hold })"));
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& p = win.root().add<wb::Panel>();
    p.setTag("p");
    p.setVisible(false, wb::Transition::Immediate);
    ctx.update(0);
    ctx.paintWindow(win);
    // A theme on-appear starting at scale 0.
    p.setVisible(true);
    ctx.update(0);
    REQUIRE(p.renderTransform().scale.x == 0);
    ctx.paintWindow(win);
    wb::test::clearRedraw(ctx);
    auto wait = ctx.timeUntilNextTimer();
    CHECK((wait && *wait == 0));
    CHECK(redrawsOver(ctx, win, 10) == 10);
    ctx.update(1);
    CHECK(redrawsOver(ctx, win, 10) == 0);
    // Code: scale(0, 1).
    wb::animate(p).duration(0.5).ease(wb::Ease::Linear).scale(0, 1);
    ctx.paintWindow(win);
    wb::test::clearRedraw(ctx);
    wait = ctx.timeUntilNextTimer();
    CHECK((wait && *wait == 0));
    CHECK(redrawsOver(ctx, win, 10) == 10);
    ctx.update(1);
    // A keyframe hold at scale 0, then a grow.
    auto& h = win.root().add<wb::Panel>();
    h.setTag("h");
    ctx.update(0);
    ctx.paintWindow(win);
    CHECK(redrawsOver(ctx, win, 40) == 40);
    wait = ctx.timeUntilNextTimer();
    CHECK((wait && *wait == 0));
}

TEST_CASE("a finite repeating on-enter stops with revert when its state is left") {
    wb::Context ctx;
    ctx.setTheme(parsed(R"(@base dark;
@animation pulse { duration: 0.4; repeat: 1000000; yoyo: true; from { scale: 1 } to { scale: 1.1 } }
@animation wiggle { duration: 2; from { rotate: 0 } to { rotate: 10 } }
Button:hover { on-enter: pulse }
Button:pressed { on-enter: wiggle })"));
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& b = win.root().add<wb::Button>("OK");
    ctx.update(0);
    wb::test::setState(b, wb::WidgetState::Hovered);
    for (int i = 0; i < 10; ++i) ctx.update(1.0 / 60);
    REQUIRE(b.renderTransform().scale.x > 1.01f);
    wb::test::setState(b, wb::WidgetState::Normal);
    ctx.update(0);
    CHECK(ctx.animator().running() == 0);
    CHECK(b.renderTransform().scale.x == 1);
    // A non-repeating enter still plays to its end.
    wb::test::setState(b, wb::WidgetState::Pressed);
    ctx.update(0.5);
    wb::test::setState(b, wb::WidgetState::Normal);
    ctx.update(0);
    CHECK(ctx.animator().running() == 1);
}
