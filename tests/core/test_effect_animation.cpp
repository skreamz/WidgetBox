#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widget.hpp"

// Layer 3c: animatable effect values (AnimProperty::EffectAmount .. EffectColor), from code and
// from theme keyframes.

using doctest::Approx;
using wb::AnimProperty;

namespace {

constexpr wb::Color kRed{255, 0, 0, 255};
constexpr wb::Color kBlue{0, 0, 255, 255};

// Paints its bounds white, so a layer has content.
struct Box : wb::Widget {
    void paint(wb::Painter& p) override { p.fillRect(bounds(), {255, 255, 255, 255}); }
};

// A window with a Box at (40, 20, 80 x 40) beside a CountingLeaf, on a Canvas.
struct Scene {
    wb::Context ctx;
    wb::Window* win = nullptr;
    Box* box = nullptr;
    wb::test::CountingLeaf* leaf = nullptr;
    Scene() {
        win = &ctx.createWindow({.size{200, 100}});
        auto& canvas = win->root().add<wb::Canvas>();
        box = &canvas.add<Box>();
        box->layout().offsets = {40, 20, 120, 60};
        leaf = &canvas.add<wb::test::CountingLeaf>();
        ctx.update(0);
        ctx.paintWindow(*win);
        leaf->reset();
    }
    // The box's layer: the last one recorded (a backdrop's comes before it).
    const wb::DrawLayer& layer() {
        const wb::DrawList& list = ctx.paintWindow(*win);
        REQUIRE(!list.layers.empty());
        REQUIRE(list.layers.back().key == box->serial());
        return list.layers.back();
    }
};

wb::AnimationTrack track(AnimProperty p, float from, float to, std::string custom = {}) {
    return {.property = p, .custom = std::move(custom), .duration = 1,
            .keys = {{.at = 0, .value = from}, {.at = 1, .value = to}}};
}

std::shared_ptr<const wb::Animation> animation(std::vector<wb::AnimationTrack> tracks) {
    return std::make_shared<const wb::Animation>(wb::Animation{.tracks = std::move(tracks)});
}

}  // namespace

TEST_CASE("effect keyframes animate without relayout") {
    auto r = wb::parseTheme(R"(@animation fx {
        duration: 1;
        ease: linear;
        from { effect-amount: 0; spread-radius: 2; spread-strength: 1; deform-amplitude: 0;
               deform-phase: 0; backdrop-radius: 0; shader-param-3: 0; effect-color: #ff0000 }
        to   { effect-amount: 100%; spread-radius: 10; spread-strength: 3; deform-amplitude: 6;
               deform-phase: 0.5; backdrop-radius: 20; shader-param-3: 8; effect-color: #0000ff }
    })");
    for (const auto& d : r.diagnostics) MESSAGE(d.format());
    REQUIRE(r.ok());
    REQUIRE(r.diagnostics.empty());
    const auto anim = r.theme->animation("fx");
    REQUIRE(anim);
    REQUIRE(anim->tracks.size() == 8);
    CHECK(anim->tracks[0].property == AnimProperty::EffectAmount);
    CHECK(anim->tracks[0].keys.back().value == 1.f);
    CHECK(anim->tracks[1].property == AnimProperty::SpreadRadius);
    CHECK(anim->tracks[2].property == AnimProperty::SpreadStrength);
    CHECK(anim->tracks[3].property == AnimProperty::DeformAmplitude);
    CHECK(anim->tracks[4].property == AnimProperty::DeformPhase);
    CHECK(anim->tracks[5].property == AnimProperty::BackdropRadius);
    CHECK(anim->tracks[6].property == AnimProperty::ShaderParam);
    CHECK(anim->tracks[6].custom == "3");
    CHECK(anim->tracks[7].property == AnimProperty::EffectColor);
    CHECK(anim->tracks[7].keys.back().color == kBlue);

    Scene s;
    s.box->setEffects(wb::Effects{.spread = wb::SpreadEffect{},
                                  .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Tint},
                                  .deform = wb::DeformEffect{.speed = 0},
                                  .backdrop = wb::BackdropBlur{},
                                  .shader = wb::CustomShader{.id = wb::ShaderId{5}}});
    s.ctx.animator().start(*s.box, anim);
    for (int i = 0; i < 4; ++i) {
        s.ctx.update(0.25);
        const float t = 0.25f * static_cast<float>(i + 1);
        const wb::Effects& e = s.box->effects();
        CHECK(e.color->amount == Approx(t));
        CHECK(e.color->color == wb::lerp(kRed, kBlue, t));
        CHECK(e.spread->radius == Approx(2 + 8 * t));
        CHECK(e.spread->strength == Approx(1 + 2 * t));
        CHECK(e.deform->amplitude == Approx(6 * t));
        CHECK(e.deform->phase == Approx(0.5f * t));
        CHECK(e.backdrop->radius == Approx(20 * t));
        CHECK(e.shader->params[3] == Approx(8 * t));
        const wb::DrawLayer& l = s.layer();
        CHECK(l.fx.colorFx.amount == Approx(t));
        CHECK(l.fx.spreadFx.radius == Approx(2 + 8 * t));
        CHECK(l.fx.shaderParams[3] == Approx(8 * t));
        const wb::DrawList& list = s.ctx.paintWindow(*s.win);
        REQUIRE(list.layers.size() == 2);
        CHECK(list.layers[0].fx.backdrop.radius == Approx(20 * t));
    }
    CHECK(s.leaf->measures == 0);
    CHECK(s.leaf->arranges == 0);
    // Hold keeps the last values; clearAnimatedStyle returns to the resolved effects.
    CHECK(s.box->effects().spread->radius == Approx(10));
    s.box->clearAnimatedStyle();
    CHECK(s.box->effects().spread->radius == wb::SpreadEffect{}.radius);
    CHECK(s.box->effects().color->amount == 1);
}

TEST_CASE("the builder's effect methods animate their values") {
    Scene s;
    s.box->setEffects(wb::Effects{.spread = wb::SpreadEffect{.radius = 4},
                                  .color = wb::ColorEffect{.kind = wb::ColorEffectKind::Desaturate, .amount = 1},
                                  .deform = wb::DeformEffect{.amplitude = 2, .speed = 0},
                                  .shader = wb::CustomShader{.id = wb::ShaderId{5}, .params = {9, 9, 9}}});
    wb::animate(*s.box)
        .duration(1)
        .ease(wb::Ease::Linear)
        .effectAmount(1, 0)
        .spreadRadius(4, 12)
        .deformAmplitude(2, 0)
        .shaderParam(2, 0, 1)
        .color(AnimProperty::EffectColor, kRed, kBlue)
        .fill(wb::AnimFill::Revert);
    s.ctx.update(0.5);
    const wb::Effects& e = s.box->effects();
    CHECK(e.color->amount == Approx(0.5f));
    CHECK(e.color->color == wb::lerp(kRed, kBlue, 0.5f));
    CHECK(e.spread->radius == Approx(8));
    CHECK(e.deform->amplitude == Approx(1));
    CHECK(e.shader->params[2] == Approx(0.5f));
    CHECK(e.shader->params[1] == 9);  // other params keep their values
    s.ctx.update(0.6);                // ends: the Revert fill restores the resolved values
    CHECK(s.box->effects().spread->radius == 4);
    CHECK(s.box->effects().color->amount == 1);
    CHECK(s.box->effects().deform->amplitude == 2);
    CHECK(s.box->effects().shader->params[2] == 9);
    CHECK(s.leaf->measures == 0);
}

TEST_CASE("a ShaderParam track drives a custom shader's params over frames") {
    // Task 8's renderer tests changed the params through setEffects; this is the animation path:
    // each frame's draw data carries the animated value, and the layer's content is unchanged
    // (the same key and content hash: the renderers' layer cache hits).
    Scene s;
    s.box->setEffects(wb::Effects{.shader = wb::CustomShader{.id = wb::ShaderId{5}}});
    const wb::DrawLayer before = s.layer();
    CHECK(before.fx.shader == wb::ShaderId{5});
    wb::animate(*s.box).duration(1).ease(wb::Ease::Linear).shaderParam(0, 0.2f, 1.f).shaderParam(15, 1, 0);
    float last = 0;
    for (int i = 1; i <= 4; ++i) {
        s.ctx.update(0.25);
        const wb::DrawLayer& l = s.layer();
        const float t = 0.25f * static_cast<float>(i);
        CHECK(l.fx.shaderParams[0] == Approx(0.2f + 0.8f * t));
        CHECK(l.fx.shaderParams[15] == Approx(1 - t));
        CHECK(l.fx.shaderParams[0] > last);
        last = l.fx.shaderParams[0];
        CHECK(l.key == before.key);
        CHECK(l.contentHash == before.contentHash);
        CHECK(l.rect.w == before.rect.w);
    }
    // Two instances on different params both run; one on the same param takes it over.
    wb::animate(*s.box).duration(1).ease(wb::Ease::Linear).shaderParam(1, 0, 1).shaderParam(3, 0, 1);
    wb::animate(*s.box).duration(1).ease(wb::Ease::Linear).shaderParam(2, 0, 1);
    auto third = wb::animate(*s.box).duration(1).ease(wb::Ease::Linear).shaderParam(1, 5, 6).start();
    CHECK(s.ctx.animator().running() == 3);
    s.ctx.update(0.5);
    CHECK(s.box->effects().shader->params[1] == Approx(5.5f));
    CHECK(s.box->effects().shader->params[2] == Approx(0.5f));
    third.stop();
    s.ctx.update(0.1);
    CHECK(s.box->effects().shader->params[1] == Approx(5.5f));  // the first instance no longer writes it
}

TEST_CASE("an EffectAmount track on a widget with no colour effect does nothing") {
    Scene s;
    s.box->setEffects(wb::Effects{.spread = wb::SpreadEffect{}});
    const wb::Effects resolved = s.box->effects();
    const wb::DrawLayer before = s.layer();
    auto h = s.ctx.animator().start(
        *s.box, animation({track(AnimProperty::EffectAmount, 0, 1), track(AnimProperty::BackdropRadius, 0, 30)}));
    s.ctx.update(0.5);
    CHECK(s.box->effects() == resolved);
    const wb::DrawLayer& l = s.layer();
    CHECK(l.fx.color == 0xff);
    CHECK(l.fx.colorFx == before.fx.colorFx);
    CHECK(s.ctx.paintWindow(*s.win).layers.size() == 1);  // no backdrop appeared

    // On a widget with no effects at all, nothing is drawn through a layer.
    Scene plain;
    plain.ctx.animator().start(*plain.box, animation({track(AnimProperty::EffectAmount, 0, 1)}));
    plain.ctx.update(0.5);
    CHECK(plain.box->effects() == wb::Effects{});
    CHECK(plain.ctx.paintWindow(*plain.win).layers.empty());
    (void)h;
}

TEST_CASE("a ShaderParam track with a bad index is dropped at start") {
    Scene s;
    s.box->setEffects(wb::Effects{.shader = wb::CustomShader{.id = wb::ShaderId{5}}});
    for (const char* bad : {"", "16", "-1", "x", "01", "1.0", " 1"}) {
        CAPTURE(bad);
        auto h = s.ctx.animator().start(*s.box, animation({track(AnimProperty::ShaderParam, 0, 1, bad)}));
        CHECK_FALSE(h.running());  // nothing to animate: it ends at once
    }
    // A good track beside a bad one runs; the bad one is dropped.
    auto h = s.ctx.animator().start(*s.box, animation({track(AnimProperty::ShaderParam, 0, 1, "99"),
                                                       track(AnimProperty::ShaderParam, 0, 4, "15")}));
    CHECK(h.running());
    s.ctx.update(0.5);
    CHECK(s.box->effects().shader->params[15] == Approx(2));
    // The builder's out-of-range index adds a track that is dropped the same way.
    auto b = wb::animate(*s.box).shaderParam(16, 0, 1).start();
    CHECK_FALSE(b.running());
    // Theme keyframes: shader-param-<n> takes n from 0 to 15.
    auto r = wb::parseTheme("@animation p { duration: 1; to { shader-param-16: 1 } }");
    REQUIRE(r.diagnostics.size() == 1);
    CHECK(r.diagnostics[0].message.find("shader-param-16") != std::string::npos);
}

TEST_CASE("an elastic overshoot is sanitised") {
    Scene s;
    s.box->setEffects(wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .amount = 0}});
    wb::animate(*s.box).duration(1).ease(wb::Ease::OutElastic).effectAmount(0, 1);
    bool overshot = false;
    for (int i = 0; i < 20; ++i) {
        s.ctx.update(0.05);
        const float raw = wb::Easing{wb::Ease::OutElastic}(0.05f * static_cast<float>(i + 1));
        overshot |= raw > 1;
        const wb::DrawLayer& l = s.layer();
        CHECK(l.fx.colorFx.amount >= 0);
        CHECK(l.fx.colorFx.amount <= 1);
        CHECK(s.box->effects().color->amount <= 1);
    }
    CHECK(overshot);  // the easing does leave [0, 1]
    // A spread radius overshooting past its cap clamps too.
    s.box->setEffects(wb::Effects{.spread = wb::SpreadEffect{}});
    wb::animate(*s.box).duration(1).ease(wb::Ease::OutElastic).spreadRadius(0, 64);
    for (int i = 0; i < 20; ++i) {
        s.ctx.update(0.05);
        CHECK(s.box->effects().spread->radius <= 64);
        CHECK(s.box->effects().spread->radius >= 0);
    }
}
