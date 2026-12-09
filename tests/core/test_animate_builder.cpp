#include <doctest/doctest.h>

#include <array>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

using doctest::Approx;
using wb::AnimationEnd;
using wb::AnimProperty;

namespace {

struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 300}});
    wb::Row& row = win.root().add<wb::Row>();
    wb::Panel& panel = row.add<wb::Panel>();
    wb::Animator& anim = ctx.animator();
    Fixture() {
        panel.layout().preferred = wb::Size{120, 50};
        ctx.update(0);
    }
};

const wb::AnimationTrack* findTrack(const wb::Animation& a, AnimProperty p, std::uint16_t target = 0) {
    for (const auto& t : a.tracks)
        if (t.property == p && t.target == target) return &t;
    return nullptr;
}

constexpr wb::Color kRed{255, 0, 0, 255};
constexpr wb::Color kBlue{0, 0, 255, 255};

}  // namespace

TEST_CASE("then builds sequential steps") {
    Fixture f;
    const wb::Animation a = wb::animate(f.panel).duration(0.2f).fade(0, 1).then().duration(0.3f).scale(1, 2).build();
    REQUIRE(a.tracks.size() == 3);
    const auto* op = findTrack(a, AnimProperty::Opacity);
    const auto* sx = findTrack(a, AnimProperty::ScaleX);
    const auto* sy = findTrack(a, AnimProperty::ScaleY);
    REQUIRE(op);
    REQUIRE(sx);
    REQUIRE(sy);
    CHECK(op->start == Approx(0));
    CHECK(op->duration == Approx(0.2));
    CHECK(sx->start == Approx(0.2));
    CHECK(sx->duration == Approx(0.3));
    CHECK(sy->start == Approx(0.2));
    CHECK(sy->duration == Approx(0.3));
    CHECK(a.iterationSeconds() == Approx(0.5));
    CHECK(f.anim.running() == 0);
}

TEST_CASE("then continues a property from where the previous step ended") {
    Fixture f;
    wb::animate(f.panel).duration(1).ease(wb::Ease::Linear).scaleTo(1.1f).then().scaleTo(1);
    CHECK(f.panel.renderTransform().scale.x == Approx(1));
    f.ctx.update(0.5);
    CHECK(f.panel.renderTransform().scale.x == Approx(1.05));
    f.ctx.update(0.5);
    CHECK(f.panel.renderTransform().scale.x == Approx(1.1));
    f.ctx.update(0.5);
    CHECK(f.panel.renderTransform().scale.x == Approx(1.05));
    CHECK(f.panel.renderTransform().scale.y == Approx(1.05));
    f.ctx.update(0.5);
    CHECK(f.panel.renderTransform().scale.x == Approx(1));
    CHECK(f.anim.running() == 0);
    // Only the first step of a property starts from the current value.
    const wb::Animation a = wb::animate(f.panel).scaleTo(2).then().scaleTo(3).build();
    const auto* first = findTrack(a, AnimProperty::ScaleX);
    REQUIRE(first);
    CHECK(first->keys.front().fromCurrent);
    const wb::AnimationTrack* second = nullptr;
    for (const auto& t : a.tracks)
        if (t.property == AnimProperty::ScaleX && &t != first) second = &t;
    REQUIRE(second);
    CHECK_FALSE(second->keys.front().fromCurrent);
    CHECK(second->keys.front().value == 2);
}

TEST_CASE("slideFrom(Edge::Left) starts one own width to the left") {
    Fixture f;
    REQUIRE(f.panel.bounds().w == 120);
    wb::animate(f.panel).slideFrom(wb::Edge::Left);
    CHECK(f.panel.renderTransform().translate.x == Approx(-120));
    f.ctx.update(1);
    CHECK(f.panel.renderTransform().translate.x == 0);
    wb::animate(f.panel).slideFrom(wb::Edge::Top, 40);
    CHECK(f.panel.renderTransform().translate.y == Approx(-40));
    f.ctx.update(1);
    CHECK(f.panel.renderTransform().translate.y == 0);
    wb::animate(f.panel).slideFrom(wb::Edge::Bottom);
    CHECK(f.panel.renderTransform().translate.y == Approx(f.panel.bounds().h));
    f.ctx.update(1);
    wb::animate(f.panel).ease(wb::Ease::Linear).duration(1).slideTo(wb::Edge::Right);
    f.ctx.update(0.5);
    CHECK(f.panel.renderTransform().translate.x == Approx(60));
    f.ctx.update(0.5);
    CHECK(f.panel.renderTransform().translate.x == Approx(120));
}

TEST_CASE("the To forms start from the current value") {
    Fixture f;
    f.panel.setOpacity(0.4f);
    wb::animate(f.panel).fadeTo(1);
    CHECK(f.panel.opacity() == Approx(0.4));
    f.ctx.update(1);
    CHECK(f.panel.opacity() == 1);
    f.panel.setRenderTransform({.rotate = 30});
    wb::animate(f.panel).ease(wb::Ease::Linear).duration(1).rotateTo(90).translateTo({10, 20});
    CHECK(f.panel.renderTransform().rotate == Approx(30));
    f.ctx.update(0.5);
    CHECK(f.panel.renderTransform().rotate == Approx(60));
    CHECK(f.panel.renderTransform().translate.x == Approx(5));
    CHECK(f.panel.renderTransform().translate.y == Approx(10));
}

TEST_CASE("the builder starts on destruction unless built or started") {
    Fixture f;
    wb::animate(f.panel).fade(0, 1);
    CHECK(f.anim.running() == 1);
    f.anim.stopAll(f.panel);
    CHECK(f.anim.running() == 0);

    auto a = wb::animate(f.panel).fade(0, 1).build();
    CHECK(f.anim.running() == 0);
    CHECK(a.tracks.size() == 1);
    {
        auto b = wb::animate(f.panel);
        b.fade(0, 1).then().scale(1, 2);
        const wb::Animation x = b.build();
        const wb::Animation y = b.build();
        CHECK(x == y);
        CHECK(x.tracks.size() == 3);
    }
    CHECK(f.anim.running() == 0);

    {
        auto b = wb::animate(f.panel);
        b.fade(0, 1);
        auto h = b.start();
        CHECK(h.running());
    }
    CHECK(f.anim.running() == 1);  // started once, not again by the destructor
    f.anim.stopAll(f.panel);

    try {
        auto b = wb::animate(f.panel);
        b.fade(0, 1);
        throw std::runtime_error("unwind");
    } catch (const std::runtime_error&) {
    }
    CHECK(f.anim.running() == 0);

    {
        auto b1 = wb::animate(f.panel);
        b1.fade(0, 1);
        auto b2 = std::move(b1);
        b1.scale(1, 2);  // inert
    }
    CHECK(f.anim.running() == 1);
    CHECK(f.panel.renderTransform().scale.x == 1);
}

TEST_CASE("a setter that throws during a destructor start is rethrown from the next update") {
    Fixture f;
    f.panel.setAnimatableProperty("x", [](float) { throw std::runtime_error("setter"); }, [] { return 0.f; });
    CHECK_NOTHROW(wb::animate(f.panel).property("x", 0, 1));
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK_NOTHROW(f.ctx.update(0));
    f.anim.stopAll(f.panel);
    auto b = wb::animate(f.panel);
    b.property("x", 0, 1);
    CHECK_THROWS_AS(b.start(), std::runtime_error);
    CHECK_NOTHROW(f.ctx.update(0));
}

TEST_CASE("a throwing setter in a ScopedAnimation's revert is rethrown from the next update") {
    Fixture f;
    bool armed = false;
    f.panel.setAnimatableProperty(
        "x",
        [&armed](float) {
            if (armed) throw std::runtime_error("revert");
        },
        [] { return 0.f; });
    {
        wb::ScopedAnimation s = wb::animate(f.panel).property("x", 0, 1).fill(wb::AnimFill::Revert).start();
        CHECK(s.handle().running());
        armed = true;
    }  // stop() reverts through the throwing setter: no terminate
    CHECK(f.anim.running() == 0);
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    CHECK_NOTHROW(f.ctx.update(0));
    // Move assignment stops the old handle too.
    armed = false;
    wb::ScopedAnimation s = wb::animate(f.panel).property("x", 0, 1).fill(wb::AnimFill::Revert).start();
    armed = true;
    s = wb::ScopedAnimation{};
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
}

TEST_CASE("a throwing getter at start leaves the engine consistent") {
    Fixture f;
    f.panel.setAnimatableProperty(
        "x", [](float) {}, []() -> float { throw std::runtime_error("getter"); });
    // Explicit from values never read the getter.
    CHECK_NOTHROW(wb::animate(f.panel).fade(0, 1).property("x", 0, 1).start());
    f.anim.stopAll(f.panel);
    f.ctx.update(0);
    // A fromCurrent key reads it at start: start() propagates, nothing is left running.
    auto a = std::make_shared<wb::Animation>();
    a->tracks.push_back({.property = AnimProperty::Opacity, .duration = 1,
                         .keys = {{.at = 0, .value = 0}, {.at = 1, .value = 1}}});
    a->tracks.push_back({.property = AnimProperty::Custom, .custom = "x", .duration = 1,
                         .keys = {{.at = 0, .fromCurrent = true}, {.at = 1, .value = 1}}});
    int called = 0;
    CHECK_THROWS_AS(f.anim.start(f.panel, a, {.onFinish = [&](AnimationEnd) { ++called; }}), std::runtime_error);
    CHECK(f.anim.running() == 0);
    f.ctx.update(0.5);
    CHECK(called == 0);
    // The property is free again.
    auto h = wb::animate(f.panel).fade(0, 1).start();
    CHECK(h.running());
}

TEST_CASE("with() sequences another widget and fills backwards") {
    Fixture f;
    auto& b = f.row.add<wb::Panel>();
    f.ctx.update(0);
    wb::animate(f.panel).fade(0, 1).then().with(b).fade(0, 1);
    CHECK(f.panel.opacity() == 0);
    CHECK(b.opacity() == 0);
    f.ctx.update(0.2);
    CHECK(b.opacity() == 0);
    CHECK(f.panel.opacity() > 0);
    f.ctx.update(0.1);
    CHECK(b.opacity() > 0);
    f.ctx.update(1);
    CHECK(b.opacity() == 1);
    CHECK(f.panel.opacity() == 1);
}

TEST_CASE("animate over targets staggers them") {
    Fixture f;
    std::array<wb::Widget*, 3> ws{&f.row.add<wb::Panel>(), &f.row.add<wb::Panel>(), &f.row.add<wb::Panel>()};
    const wb::Animation a = wb::animate(std::span<wb::Widget* const>(ws), 0.1f).fade(0, 1).build();
    REQUIRE(a.tracks.size() == 3);
    for (std::uint16_t i = 0; i < 3; ++i) {
        const auto* t = findTrack(a, AnimProperty::Opacity, i);
        REQUIRE(t);
        CHECK(t->start == Approx(0.1 * i));
    }
    f.ctx.update(0);
    wb::animate(std::span<wb::Widget* const>(ws), 0.1f).ease(wb::Ease::Linear).duration(1).fade(0, 1);
    f.ctx.update(0.15);
    CHECK(ws[0]->opacity() == Approx(0.15));
    CHECK(ws[1]->opacity() == Approx(0.05));
    CHECK(ws[2]->opacity() == 0);
}

TEST_CASE("style colours and radius override the theme until cleared") {
    wb::Context ctx;
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    t->rule({"Button", "", wb::WidgetState::Hovered}, {.border = kBlue, .transitionSeconds = 0});
    ctx.setTheme(t);
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& button = win.root().add<wb::Button>("OK");
    ctx.update(0);
    const wb::Color themeBg = button.style().background;
    wb::animate(button).ease(wb::Ease::Linear).duration(1).colorTo(AnimProperty::Background, kRed).radius(0, 9);
    CHECK(button.style().background == themeBg);
    ctx.update(0.5);
    CHECK(button.style().background == wb::lerp(themeBg, kRed, 0.5f));
    CHECK(button.style().radius == Approx(4.5));
    ctx.update(0.5);
    CHECK(button.style().background == kRed);
    CHECK(button.style().radius == 9);
    wb::test::setState(button, wb::WidgetState::Hovered);
    ctx.update(0);
    CHECK(button.style().border == kBlue);
    CHECK(button.style().background == kRed);
    CHECK(button.style().radius == 9);
    button.clearAnimatedStyle();
    CHECK(button.style() == t->resolve("Button", "", button.state()));
    // A theme change re-resolves underneath an override.
    wb::animate(button).duration(0).color(AnimProperty::Foreground, kRed, kBlue).color(AnimProperty::BorderColor, kRed, kRed);
    ctx.update(0.1);
    CHECK(button.style().foreground == kBlue);
    CHECK(button.style().border == kRed);
    ctx.setTheme(wb::themes::light());
    ctx.update(0);
    CHECK(button.style().foreground == kBlue);
    button.clearAnimatedStyle();
    CHECK(button.style() == wb::themes::light()->resolve("Button", "", button.state()));
}

TEST_CASE("a Revert fill restores the theme's style values") {
    Fixture f;
    auto& button = f.row.add<wb::Button>("OK");
    f.ctx.update(0);
    const wb::Style before = button.style();
    wb::animate(button).colorTo(AnimProperty::Background, kRed).fill(wb::AnimFill::Revert);
    f.ctx.update(0.1);
    CHECK(button.style().background != before.background);
    f.ctx.update(1);
    CHECK(button.style() == before);
}

TEST_CASE("animated style values never relayout") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& row = win.root().add<wb::Row>();
    auto& button = row.add<wb::Button>("OK");
    auto& leaf = row.add<wb::test::CountingLeaf>();
    ctx.update(0);
    leaf.reset();
    wb::animate(button).duration(1).radius(0, 12).colorTo(AnimProperty::Background, kRed);
    for (int i = 0; i < 12; ++i) {
        ctx.update(0.1);
        ctx.paintWindow(win);
    }
    CHECK(button.style().radius == 12);
    CHECK(leaf.measures == 0);
    CHECK(leaf.arranges == 0);
}

TEST_CASE("host properties drive their setters") {
    Fixture f;
    std::vector<float> seen;
    f.panel.setAnimatableProperty("fill", [&seen](float v) { seen.push_back(v); }, [] { return 0.2f; });
    wb::animate(f.panel).property("fill", 0, 1);
    for (int i = 0; i < 5; ++i) f.ctx.update(0.1);
    REQUIRE(seen.size() >= 3);
    CHECK(seen.front() == 0);
    for (std::size_t i = 1; i < seen.size(); ++i) CHECK(seen[i] > seen[i - 1]);
    CHECK(seen.back() == 1);
    CHECK(f.anim.running() == 0);

    seen.clear();
    wb::animate(f.panel).ease(wb::Ease::Linear).duration(1).property("fill", 0, 1).then().property("fill", 1, 0.5f);
    f.ctx.update(1.5);
    CHECK(seen.back() == Approx(0.75));
    f.anim.stopAll(f.panel);

    seen.clear();
    // The getter feeds the To form's start.
    wb::animate(f.panel).ease(wb::Ease::Linear).duration(1).propertyTo("fill", 1);
    CHECK(seen.back() == Approx(0.2));
    f.ctx.update(0.5);
    CHECK(seen.back() == Approx(0.6));
    f.anim.stopAll(f.panel);

    int ended = 0;
    wb::animate(f.panel).property("nope", 0, 1).onFinish([&](AnimationEnd e) {
        CHECK(e == AnimationEnd::Completed);
        ++ended;
    });
    f.ctx.update(0.1);
    CHECK(ended == 1);
    CHECK(f.anim.running() == 0);

    // An empty setter removes the property: its tracks are dropped.
    seen.clear();
    f.panel.setAnimatableProperty("fill", {}, {});
    wb::animate(f.panel).property("fill", 0, 1);
    f.ctx.update(0.1);
    CHECK(seen.empty());
    CHECK(f.anim.running() == 0);
}

TEST_CASE("a custom setter that removes its widget is safe") {
    Fixture f;
    auto& victim = f.row.add<wb::Panel>();
    f.ctx.update(0);
    int calls = 0, callbacks = 0;
    victim.setAnimatableProperty(
        "x",
        [&](float v) {
            ++calls;
            if (v > 0.3f) victim.remove();
        },
        [] { return 0.f; });
    wb::animate(victim).ease(wb::Ease::Linear).duration(1).property("x", 0, 1).fade(0, 1).onFinish(
        [&](AnimationEnd) { ++callbacks; });
    f.ctx.update(0.2);
    const int before = calls;
    f.ctx.update(0.2);  // removes it
    CHECK(calls == before + 1);
    CHECK(f.row.children().size() == 1);
    for (int i = 0; i < 10; ++i) f.ctx.update(0.2);
    CHECK(calls == before + 1);
    CHECK(callbacks == 0);
    CHECK(f.anim.running() == 0);
}

TEST_CASE("the newest builder on a property wins") {
    Fixture f;
    std::vector<AnimationEnd> ends;
    wb::animate(f.panel).fadeTo(0.5f).onFinish([&](AnimationEnd e) { ends.push_back(e); });
    wb::animate(f.panel).fadeTo(0.2f).onFinish([&](AnimationEnd e) { ends.push_back(e); });
    f.ctx.update(1);
    REQUIRE(ends.size() == 2);
    CHECK(ends[0] == AnimationEnd::Stopped);
    CHECK(ends[1] == AnimationEnd::Completed);
    CHECK(f.panel.opacity() == Approx(0.2));
}

TEST_CASE("builder options reach the animation") {
    Fixture f;
    const wb::Animation a = wb::animate(f.panel)
                                .delay(0.1f)
                                .origin({0, 1})
                                .rotate(0, 90)
                                .repeat(2)
                                .yoyo()
                                .fill(wb::AnimFill::Revert)
                                .startDelay(0.3f)
                                .build();
    CHECK(a.repeat == 2);
    CHECK(a.yoyo);
    CHECK(a.fill == wb::AnimFill::Revert);
    CHECK(a.delay == Approx(0.3));
    const auto* ox = findTrack(a, AnimProperty::OriginX);
    const auto* oy = findTrack(a, AnimProperty::OriginY);
    const auto* r = findTrack(a, AnimProperty::Rotate);
    REQUIRE(ox);
    REQUIRE(oy);
    REQUIRE(r);
    CHECK(ox->duration == 0);
    CHECK(ox->keys.front().value == 0);
    CHECK(oy->keys.front().value == 1);
    CHECK(r->start == Approx(0.1));
    CHECK(r->duration == Approx(0.25));
    CHECK(r->keys.front().easing == wb::Easing(wb::Ease::OutCubic));
    // A widget in no window gives an inert start.
    wb::Panel loose;
    CHECK_FALSE(wb::animate(loose).fade(0, 1).start().running());
    // An empty target list builds nothing.
    CHECK(wb::animate(std::span<wb::Widget* const>{}, 0.1f).fade(0, 1).build().tracks.empty());
}

TEST_CASE("then() resets the delay and adds no extra gap") {
    Fixture f;
    const wb::Animation a =
        wb::animate(f.panel).delay(0.5f).fade(0, 1).then().scale(1, 2).then().rotate(0, 90).build();
    const auto* sx = findTrack(a, AnimProperty::ScaleX);
    const auto* sy = findTrack(a, AnimProperty::ScaleY);
    const auto* r = findTrack(a, AnimProperty::Rotate);
    REQUIRE(sx);
    REQUIRE(sy);
    REQUIRE(r);
    CHECK(sx->start == Approx(0.75));
    CHECK(sy->start == Approx(0.75));
    CHECK(r->start == Approx(1.0));
    CHECK(a.iterationSeconds() == Approx(1.25));
}

TEST_CASE("propertyTo and radiusTo start from the current value") {
    Fixture f;
    std::vector<float> seen;
    f.panel.setAnimatableProperty("fill", [&seen](float v) { seen.push_back(v); }, [] { return 0.2f; });
    wb::animate(f.panel).ease(wb::Ease::Linear).duration(1).propertyTo("fill", 1);
    REQUIRE_FALSE(seen.empty());
    CHECK(seen.back() == Approx(0.2));
    f.ctx.update(0.5);
    CHECK(seen.back() == Approx(0.6));
    f.ctx.update(0.5);
    CHECK(seen.back() == Approx(1));

    auto& button = f.row.add<wb::Button>("OK");
    f.ctx.update(0);
    const float themeRadius = button.style().radius;
    wb::animate(button).ease(wb::Ease::Linear).duration(1).radiusTo(themeRadius + 10);
    f.ctx.update(0.5);
    CHECK(button.style().radius == Approx(themeRadius + 5));
}

TEST_CASE("then continues a host property from where the previous step ended") {
    Fixture f;
    std::vector<float> seen;
    f.panel.setAnimatableProperty("fill", [&seen](float v) { seen.push_back(v); }, [] { return 0.2f; });
    wb::animate(f.panel).ease(wb::Ease::Linear).duration(1).propertyTo("fill", 1).then().propertyTo("fill", 0);
    f.ctx.update(0.5);
    CHECK(seen.back() == Approx(0.6));
    f.ctx.update(0.5);
    CHECK(seen.back() == Approx(1));
    f.ctx.update(0.5);
    CHECK(seen.back() == Approx(0.5));
    f.ctx.update(0.5);
    CHECK(seen.back() == Approx(0));
}

TEST_CASE("a To form continues only from an earlier step") {
    Fixture f;
    // Same step: both start from the current value (the newer sequence step wins once started).
    const wb::Animation a = wb::animate(f.panel).fadeTo(0.5f).fadeTo(1).build();
    REQUIRE(a.tracks.size() == 2);
    CHECK(a.tracks[0].keys.front().fromCurrent);
    CHECK(a.tracks[1].keys.front().fromCurrent);
    const wb::Animation b = wb::animate(f.panel).fadeTo(0.5f).then().fadeTo(1).build();
    REQUIRE(b.tracks.size() == 2);
    CHECK_FALSE(b.tracks[1].keys.front().fromCurrent);
    CHECK(b.tracks[1].keys.front().value == 0.5f);
}

TEST_CASE("start() keeps onFinish for every start and a throwing first setter ends the instance") {
    Fixture f;
    int ends = 0;
    auto b = wb::animate(f.panel);
    b.fade(0, 1).onFinish([&](AnimationEnd) { ++ends; });
    b.start();
    b.start();  // the second takes the property: the first ends Stopped
    f.ctx.update(1);
    CHECK(ends == 2);

    int called = 0;
    f.panel.setAnimatableProperty("x", [](float) { throw std::runtime_error("setter"); }, [] { return 0.f; });
    auto c = wb::animate(f.panel);
    c.fade(0, 1).property("x", 0, 1).onFinish([&](AnimationEnd) { ++called; });
    CHECK_THROWS_AS(c.start(), std::runtime_error);
    CHECK(f.anim.running() == 0);
    f.ctx.update(0.5);
    CHECK(called == 0);
}

TEST_CASE("a removed host property's entry is reused by a new name") {
    Fixture f;
    float got = 0;
    for (int i = 0; i < 50; ++i) {
        const std::string name = "p" + std::to_string(i);
        f.panel.setAnimatableProperty(name, [&got](float v) { got = v; }, {});
        wb::animate(f.panel).duration(0).property(name, 0, 1);
        f.ctx.update(0.1);
        f.panel.setAnimatableProperty(name, {}, {});
    }
    CHECK(got == 1);
    CHECK(wb::test::hostPropertyCount(f.panel) == 1);
}

TEST_CASE("a size-relative slide on a widget not yet laid out shows its first values in its first frame") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& row = win.root().add<wb::Row>();
    ctx.update(0);
    auto& panel = row.add<wb::Panel>();
    panel.layout().preferred = wb::Size{120, 50};
    wb::animate(panel).duration(1).ease(wb::Ease::Linear).slideFrom(wb::Edge::Left);
    ctx.update(1.0 / 60);  // laid out in this update, before anything paints
    REQUIRE(panel.bounds().w == 120);
    CHECK(panel.renderTransform().translate.x == Approx(-120 * (1 - 1.0 / 60)));
    ctx.update(1.0 / 60);
    CHECK(panel.renderTransform().translate.x == Approx(-120 * (1 - 2.0 / 60)));

    // Shown after being hidden since before its first layout: the same.
    auto& late = row.add<wb::Panel>();
    late.layout().preferred = wb::Size{80, 50};
    late.setVisible(false, wb::Transition::Immediate);
    ctx.update(0);
    late.setVisible(true);
    wb::animate(late).duration(1).ease(wb::Ease::Linear).slideFrom(wb::Edge::Top);
    ctx.update(0);
    REQUIRE(late.bounds().h > 0);
    CHECK(late.renderTransform().translate.y == Approx(-late.bounds().h));
}
