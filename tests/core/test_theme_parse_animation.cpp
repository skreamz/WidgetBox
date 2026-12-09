#include <doctest/doctest.h>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/animation.hpp"
#include "widgetbox/easing.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widget.hpp"

// Layer 3a: @animation blocks, keyframes, easing names and the trigger properties in .wbtheme.

namespace wb::detail {
// Keyframe values written by parseTheme, ever (theme_parse.cpp): a count for tests.
std::uint64_t themeAnimationKeyWrites();
}  // namespace wb::detail

using doctest::Approx;
using wb::AnimProperty;
using wb::Ease;
using wb::Easing;

namespace {

wb::ThemeParseResult parseOk(std::string_view src, const wb::ThemeParseOptions& opts = {}) {
    auto r = wb::parseTheme(src, opts);
    for (const auto& d : r.diagnostics) MESSAGE(d.format());
    REQUIRE(r.ok());
    REQUIRE(r.theme);
    return r;
}

const wb::AnimationTrack* findTrack(const wb::Animation& a, AnimProperty p, std::string_view custom = {}) {
    for (const auto& t : a.tracks)
        if (t.property == p && t.custom == custom) return &t;
    return nullptr;
}

// Every diagnostic, formatted, one per line.
std::string formatted(const wb::ThemeParseResult& r) {
    std::string out;
    for (const auto& d : r.diagnostics) out += d.format() + "\n";
    return out;
}

wb::ThemeParseOptions named(const char* path) { return {.path = path}; }

const char* const kPopIn = R"(@animation pop-in {
    duration: 0.3;          // seconds, required, > 0
    delay: 0.05;            // default 0
    repeat: 2;              // default 0
    yoyo: true;             // default false
    fill: hold;             // default hold
    ease: out-back;         // the keys' default easing; default smoothstep
    stagger: 0.04;          // > 0: plays on each visible child, offset
    from, 0% { opacity: 0; scale: 0.8; translate-y: 20% }
    60%      { scale: 1.05; ease: in-out-quad }
    to       { opacity: 1; scale: 1; translate-y: 0 }
}
)";

}  // namespace

TEST_CASE("@animation parses settings and keyframes into tracks") {
    auto r = parseOk(kPopIn);
    auto a = r.theme->animation("pop-in");
    REQUIRE(a);
    CHECK(a->name == "pop-in");
    CHECK(a->delay == Approx(0.05));
    CHECK(a->repeat == 2);
    CHECK(a->yoyo);
    CHECK(a->fill == wb::AnimFill::Hold);
    CHECK(a->stagger == Approx(0.04));
    CHECK(a->tracks.size() == 4);
    for (const auto& t : a->tracks) {
        CHECK(t.start == 0.f);
        CHECK(t.duration == Approx(0.3));
        CHECK(t.target == 0);
    }

    const auto* op = findTrack(*a, AnimProperty::Opacity);
    REQUIRE(op);
    REQUIRE(op->keys.size() == 2);
    CHECK(op->keys[0].at == 0.f);
    CHECK(op->keys[0].value == 0.f);
    CHECK(op->keys[1].at == 1.f);
    CHECK(op->keys[1].value == 1.f);
    for (const auto& k : op->keys) {
        CHECK_FALSE(k.fromCurrent);
        CHECK(k.easing == Easing{Ease::OutBack});
    }

    for (AnimProperty p : {AnimProperty::ScaleX, AnimProperty::ScaleY}) {
        const auto* s = findTrack(*a, p);
        REQUIRE(s);
        REQUIRE(s->keys.size() == 3);
        CHECK(s->keys[0].at == 0.f);
        CHECK(s->keys[0].value == Approx(0.8));
        CHECK(s->keys[0].easing == Easing{Ease::OutBack});
        CHECK(s->keys[1].at == Approx(0.6));
        CHECK(s->keys[1].value == Approx(1.05));
        CHECK(s->keys[1].easing == Easing{Ease::InOutQuad});
        CHECK(s->keys[2].at == 1.f);
        CHECK(s->keys[2].value == 1.f);
        CHECK(s->keys[2].easing == Easing{Ease::OutBack});
    }

    const auto* ty = findTrack(*a, AnimProperty::TranslateY);
    REQUIRE(ty);
    REQUIRE(ty->keys.size() == 2);
    CHECK(ty->keys[0].at == 0.f);
    CHECK(ty->keys[0].value == Approx(0.2));
    CHECK(ty->keys[0].ofSize);
    CHECK(ty->keys[1].at == 1.f);
    CHECK(ty->keys[1].value == 0.f);
    CHECK_FALSE(ty->keys[1].ofSize);

    CHECK(r.theme->animationNames() == std::vector<std::string>{"pop-in"});
}

TEST_CASE("from, to and comma lists") {
    auto r = parseOk(R"(
        @animation a { duration: 1; from, 50% { opacity: 0 } }
        @animation b { duration: 1; from, 0% { opacity: 0 } 0% { opacity: 0.5 } }
        @animation c { duration: 1; 100%, to { rotate: 5; rotate: 7 } }
    )");
    auto a = r.theme->animation("a");
    REQUIRE(a);
    const auto* t = findTrack(*a, AnimProperty::Opacity);
    REQUIRE(t);
    REQUIRE(t->keys.size() == 3);
    CHECK(t->keys[0].at == 0.f);
    CHECK(t->keys[0].value == 0.f);
    CHECK_FALSE(t->keys[0].fromCurrent);
    CHECK(t->keys[1].at == Approx(0.5));
    CHECK(t->keys[1].value == 0.f);
    CHECK(t->keys[2].at == 1.f);
    CHECK(t->keys[2].fromCurrent);  // no 100% key: back to the starting value

    auto b = r.theme->animation("b");
    REQUIRE(b);
    t = findTrack(*b, AnimProperty::Opacity);
    REQUIRE(t);
    REQUIRE(t->keys.size() == 2);
    CHECK(t->keys[0].at == 0.f);
    CHECK(t->keys[0].value == Approx(0.5));  // one keyframe: the later declaration wins
    CHECK(t->keys[1].fromCurrent);

    auto c = r.theme->animation("c");
    REQUIRE(c);
    t = findTrack(*c, AnimProperty::Rotate);
    REQUIRE(t);
    REQUIRE(t->keys.size() == 2);
    CHECK(t->keys[0].fromCurrent);
    CHECK(t->keys[1].at == 1.f);
    CHECK(t->keys[1].value == 7.f);
}

TEST_CASE("a property missing at 0% or 100% returns to its starting value") {
    auto r = parseOk("@animation wiggle { duration: 0.5; 50% { rotate: 10 } }");
    auto a = r.theme->animation("wiggle");
    REQUIRE(a);
    REQUIRE(a->tracks.size() == 1);
    const auto& t = a->tracks[0];
    CHECK(t.property == AnimProperty::Rotate);
    REQUIRE(t.keys.size() == 3);
    CHECK(t.keys[0].at == 0.f);
    CHECK(t.keys[0].fromCurrent);
    CHECK(t.keys[0].easing == Easing{Ease::Smoothstep});  // the default ease
    CHECK(t.keys[1].at == Approx(0.5));
    CHECK(t.keys[1].value == 10.f);
    CHECK_FALSE(t.keys[1].fromCurrent);
    CHECK(t.keys[2].at == 1.f);
    CHECK(t.keys[2].fromCurrent);
    CHECK(a->delay == 0.f);
    CHECK(a->repeat == 0);
    CHECK_FALSE(a->yoyo);
    CHECK(a->fill == wb::AnimFill::Hold);
    CHECK(a->stagger == 0.f);
}

TEST_CASE("percents: translate of the own size, origin and opacity as fractions") {
    auto r = parseOk(R"(
        @tokens { shade: #102030; }
        @animation m {
            duration: 1; repeat: infinite; fill: revert; yoyo: false;
            from { translate: 10 -50%; origin: 50% 100%; opacity: 40%; scale-x: 2; scale-y: 3 }
            to { origin: 0.25 1; background: $shade; color: mix(white, black, 50%);
                 border-color: alpha(white, 50%); radius: 6; translate-x: 25%; scale: 1.5 2.5 }
        }
    )");
    auto a = r.theme->animation("m");
    REQUIRE(a);
    CHECK(a->repeat == -1);
    CHECK(a->fill == wb::AnimFill::Revert);
    CHECK_FALSE(a->yoyo);
    const auto* tx = findTrack(*a, AnimProperty::TranslateX);
    REQUIRE(tx);
    CHECK(tx->keys[0].value == 10.f);
    CHECK_FALSE(tx->keys[0].ofSize);
    CHECK(tx->keys[1].value == Approx(0.25));
    CHECK(tx->keys[1].ofSize);
    const auto* ty = findTrack(*a, AnimProperty::TranslateY);
    REQUIRE(ty);
    CHECK(ty->keys[0].value == Approx(-0.5));
    CHECK(ty->keys[0].ofSize);
    CHECK(ty->keys[1].fromCurrent);
    const auto* ox = findTrack(*a, AnimProperty::OriginX);
    const auto* oy = findTrack(*a, AnimProperty::OriginY);
    REQUIRE(ox);
    REQUIRE(oy);
    CHECK(ox->keys[0].value == Approx(0.5));
    CHECK(oy->keys[0].value == Approx(1));
    CHECK(ox->keys[1].value == Approx(0.25));
    CHECK(oy->keys[1].value == Approx(1));
    CHECK_FALSE(ox->keys[0].ofSize);
    const auto* op = findTrack(*a, AnimProperty::Opacity);
    REQUIRE(op);
    CHECK(op->keys[0].value == Approx(0.4));
    const auto* sx = findTrack(*a, AnimProperty::ScaleX);
    const auto* sy = findTrack(*a, AnimProperty::ScaleY);
    REQUIRE(sx);
    REQUIRE(sy);
    CHECK(sx->keys[0].value == 2.f);
    CHECK(sy->keys[0].value == 3.f);
    CHECK(sx->keys[1].value == 1.5f);
    CHECK(sy->keys[1].value == 2.5f);
    const auto* bg = findTrack(*a, AnimProperty::Background);
    REQUIRE(bg);
    CHECK(bg->keys[0].fromCurrent);
    CHECK(bg->keys[1].color == wb::Color{0x10, 0x20, 0x30, 255});
    const auto* fg = findTrack(*a, AnimProperty::Foreground);
    REQUIRE(fg);
    CHECK(fg->keys[1].color == wb::lerp(wb::Color{255, 255, 255, 255}, wb::Color{0, 0, 0, 255}, 0.5f));
    const auto* bc = findTrack(*a, AnimProperty::BorderColor);
    REQUIRE(bc);
    CHECK(bc->keys[1].color == wb::Color{255, 255, 255, 255}.withAlpha(0.5f));
    const auto* rad = findTrack(*a, AnimProperty::Radius);
    REQUIRE(rad);
    CHECK(rad->keys[1].value == 6.f);
}

TEST_CASE("x- properties are host properties") {
    auto r = parseOk("@animation glow { duration: 2; to { x-fill: 0.5; x-fill-rate: 3 } }");
    auto a = r.theme->animation("glow");
    REQUIRE(a);
    const auto* t = findTrack(*a, AnimProperty::Custom, "fill");
    REQUIRE(t);
    REQUIRE(t->keys.size() == 2);
    CHECK(t->keys[0].fromCurrent);
    CHECK(t->keys[1].value == 0.5f);
    CHECK(t->duration == 2.f);
    CHECK(findTrack(*a, AnimProperty::Custom, "fill-rate"));
}

TEST_CASE("rules name animations and none clears them") {
    auto r = parseOk(R"(
        @animation pop-in { duration: 0.3; from { opacity: 0 } }
        @animation fade-out { duration: 0.2; to { opacity: 0 } }
        @animation wiggle { duration: 0.2; 50% { rotate: 5 } }
        Panel.menu { on-appear: pop-in; on-disappear: fade-out }
        Panel.menu:hover { on-appear: none; on-enter: wiggle; on-leave: pop-in }
    )");
    const auto& t = *r.theme;
    auto s = t.resolve("Panel", "menu", {});
    CHECK(s.triggers.appear == t.animation("pop-in"));
    CHECK(s.triggers.disappear == t.animation("fade-out"));
    CHECK_FALSE(s.triggers.enter);
    auto h = t.resolve("Panel", "menu", wb::WidgetState::Hovered);
    CHECK_FALSE(h.triggers.appear);
    CHECK(h.triggers.disappear == t.animation("fade-out"));
    CHECK(h.triggers.enter == t.animation("wiggle"));
    CHECK(h.triggers.leave == t.animation("pop-in"));
    CHECK(h.triggers.enter != nullptr);
}

TEST_CASE("transition-ease takes every easing name and cubic-bezier") {
    struct Case {
        const char* name;
        Easing easing;
    };
    const Case cases[] = {
        {"linear", Ease::Linear},
        {"smoothstep", Ease::Smoothstep},
        {"ease", Easing::cubicBezier(0.25f, 0.1f, 0.25f, 1)},
        {"ease-in", Easing::cubicBezier(0.42f, 0, 1, 1)},
        {"ease-out", Easing::cubicBezier(0, 0, 0.58f, 1)},
        {"ease-in-out", Easing::cubicBezier(0.42f, 0, 0.58f, 1)},
        {"in-quad", Ease::InQuad},
        {"out-quad", Ease::OutQuad},
        {"in-out-quad", Ease::InOutQuad},
        {"in-cubic", Ease::InCubic},
        {"out-cubic", Ease::OutCubic},
        {"in-out-cubic", Ease::InOutCubic},
        {"in-back", Ease::InBack},
        {"out-back", Ease::OutBack},
        {"in-out-back", Ease::InOutBack},
        {"out-elastic", Ease::OutElastic},
        {"out-bounce", Ease::OutBounce},
        {"cubic-bezier(0.1, 0.7, 1, 0.1)", Easing::cubicBezier(0.1f, 0.7f, 1, 0.1f)},
    };
    for (const auto& c : cases) {
        INFO(c.name);
        auto r = parseOk(std::string("Button:hover { transition-ease: ") + c.name + " }");
        CHECK(r.theme->resolve("Button", "", wb::WidgetState::Hovered).transitionEase == c.easing);
        // The same names are the keys' easings.
        auto k = parseOk(std::string("@animation a { duration: 1; ease: ") + c.name + "; to { opacity: 1 } }");
        CHECK(k.theme->animation("a")->tracks[0].keys[1].easing == c.easing);
    }
    // Unset, the style keeps its default curve.
    auto r = parseOk("Button { radius: 2 }");
    CHECK(r.theme->resolve("Button", "", {}).transitionEase == Easing{Ease::Smoothstep});
}

TEST_CASE("an animation defined in an import is visible after it") {
    std::map<std::string, std::string> files{
        {"dir/anims.wbtheme", "@animation spin { duration: 1; to { rotate: 360 } }"},
        {"dir/main.wbtheme", "@import \"anims.wbtheme\";\nButton { on-enter: spin }\n"
                             "@import \"anims.wbtheme\";\n"},  // imported twice: one definition
    };
    wb::ThemeParseOptions opts{
        .path = "dir/main.wbtheme",
        .read = [files](const std::string& p) -> std::optional<std::string> {
            auto it = files.find(p);
            if (it == files.end()) return std::nullopt;
            return it->second;
        }};
    auto r = parseOk(files["dir/main.wbtheme"], opts);
    auto spin = r.theme->animation("spin");
    REQUIRE(spin);
    CHECK(r.theme->resolve("Button", "", {}).triggers.enter == spin);

    // Named before the import: unknown.
    auto bad = wb::parseTheme("Button { on-enter: spin }\n@import \"anims.wbtheme\";", opts);
    CHECK_FALSE(bad.ok());
    CHECK(formatted(bad) == "dir/main.wbtheme:1:20: error: unknown animation 'spin'\n");
}

TEST_CASE("animation diagnostics") {
    struct Case {
        const char* source;
        const char* expected;
    };
    const Case cases[] = {
        {"Button { on-enter: nope }", "t.wbtheme:1:20: error: unknown animation 'nope'\n"},
        {"@animation a { duration: 1 }\n@animation a { duration: 2 }",
         "t.wbtheme:2:12: error: animation 'a' is already defined\n"},
        {"@animation a { to { opacity: 1 } }", "t.wbtheme:1:1: error: an @animation needs a positive duration\n"},
        {"@animation a {\n  duration: 0;\n}", "t.wbtheme:2:13: error: an @animation needs a positive duration\n"},
        {"@animation a { duration: 1; 120% { } }",
         "t.wbtheme:1:29: error: a keyframe must be a percent from 0% to 100%, 'from' or 'to'\n"},
        {"@animation a { duration: 1; ease: wobbly }", "t.wbtheme:1:35: error: unknown easing 'wobbly'\n"},
        {"@animation a { duration: 1; to { ease: wobbly } }", "t.wbtheme:1:40: error: unknown easing 'wobbly'\n"},
        {"Button { transition-ease: wobbly }", "t.wbtheme:1:27: error: unknown easing 'wobbly'\n"},
        {"@animation a { duration: 1; to { opacity: ; } }", "t.wbtheme:1:43: error: expected a number\n"},
        {"@animation a { duration: 1; to { background: mix(white, 6%) } }",
         "t.wbtheme:1:46: error: a relative mix() cannot be animated\n"},
        {"@animation a { duration: 1; opacity: 1 }",
         "t.wbtheme:1:29: error: 'opacity' goes inside a keyframe (a from, to or percent block)\n"},
        {"Button { transition-ease: cubic-bezier(5, 0, 0.5, 1) }",
         "t.wbtheme:1:40: error: cubic-bezier x values must be from 0 to 1\n"},
        {"Button { transition-ease: cubic-bezier(0, 0, -3, 1) }",
         "t.wbtheme:1:46: error: cubic-bezier x values must be from 0 to 1\n"},
        {"@animation a { duration: 1; delay: -1 }", "t.wbtheme:1:36: error: delay cannot be negative\n"},
        {"@animation a { duration: 1; stagger: -0.5 }", "t.wbtheme:1:38: error: stagger cannot be negative\n"},
        {"@animation a { duration: 1; repeat: 99999999 }",
         "t.wbtheme:1:37: error: expected a whole number from 0 to 1000000, or infinite\n"},
        {"@animation a { duration: 1; repeat: 1.5 }",
         "t.wbtheme:1:37: error: expected a whole number from 0 to 1000000, or infinite\n"},
        {"@animation a { duration: x }", "t.wbtheme:1:26: error: expected a number\n"},
    };
    for (const auto& c : cases) {
        INFO(c.source);
        auto r = wb::parseTheme(c.source, named("t.wbtheme"));
        CHECK_FALSE(r.ok());
        CHECK_FALSE(r.theme);
        CHECK(formatted(r) == c.expected);
    }

    // An unknown keyframe property warns, is skipped, and the theme still loads.
    auto r = wb::parseTheme("@animation a { duration: 1; to { glow: 1; opacity: 1 } }", named("t.wbtheme"));
    CHECK(r.ok());
    REQUIRE(r.theme);
    CHECK(formatted(r) == "t.wbtheme:1:34: warning: unknown animation property 'glow'\n");
    auto a = r.theme->animation("a");
    REQUIRE(a);
    REQUIRE(a->tracks.size() == 1);
    CHECK(a->tracks[0].property == AnimProperty::Opacity);
}

TEST_CASE("animation bounds against hostile input") {
    // More keyframes than the cap: one Error, no theme.
    std::string many = "@animation a { duration: 1;";
    const char* const quarters[] = {".0", ".25", ".5", ".75"};
    for (int i = 0; i < 400; ++i) many += " " + std::to_string(i / 4) + quarters[i % 4] + "% { opacity: 1 }";
    many += " }";
    auto r = wb::parseTheme(many, named("t.wbtheme"));
    CHECK_FALSE(r.ok());
    CHECK(formatted(r).find("error: an @animation has too many keyframes (more than 256)") != std::string::npos);

    std::string props = "@animation a { duration: 1; to {";
    for (int i = 0; i < 100; ++i) props += " x-p" + std::to_string(i) + ": 1;";
    props += " } }";
    r = wb::parseTheme(props, named("t.wbtheme"));
    CHECK_FALSE(r.ok());
    CHECK(formatted(r).find("error: an @animation animates too many properties (more than 64)") !=
          std::string::npos);

    std::string anims;
    for (int i = 0; i < 1100; ++i) anims += "@animation a" + std::to_string(i) + " { duration: 1 }\n";
    r = wb::parseTheme(anims, named("t.wbtheme"));
    CHECK_FALSE(r.ok());
    CHECK(formatted(r) == "t.wbtheme:1025:1: error: too many animations (more than 1024)\n");
}

namespace {

// "@animation <name> { duration: 1; <256 distinct offsets> { x-p0: 1; ... x-p63: 1 } }":
// 16384 keys (0% and 100% are named, so no fromCurrent keys are added).
std::string fullAnimation(const std::string& name) {
    std::string s = "@animation " + name + " { duration: 1; 0%";
    const char* const quarters[] = {".0", ".25", ".5", ".75"};
    for (int i = 1; i < 255; ++i) s += ", " + std::to_string(i / 4) + quarters[i % 4] + "%";
    s += ", 100% {";
    for (int p = 0; p < 64; ++p) s += " x-p" + std::to_string(p) + ": 1;";
    return s + " } }\n";
}

}  // namespace

TEST_CASE("the keys of one parse are counted against a budget") {
    std::string four;
    for (int i = 0; i < 4; ++i) four += fullAnimation("a" + std::to_string(i));
    auto before = wb::detail::themeAnimationKeyWrites();
    auto r = parseOk(four);
    CHECK(wb::detail::themeAnimationKeyWrites() - before == 65536);
    std::size_t keys = 0;
    for (const auto& n : r.theme->animationNames())
        for (const auto& t : r.theme->animation(n)->tracks) keys += t.keys.size();
    CHECK(keys == 65536);

    // One key more (a written one and its fromCurrent partner) is one Error.
    auto over = wb::parseTheme(four + "@animation b { duration: 1; to { opacity: 1 } }", named("t.wbtheme"));
    CHECK_FALSE(over.ok());
    CHECK(formatted(over) == "t.wbtheme:5:34: error: too many animation keys (more than 65536)\n");

    // Comma lists cannot multiply past it: 64 such animations write at most the budget.
    std::string amp;
    for (int i = 0; i < 64; ++i) amp += fullAnimation("m" + std::to_string(i));
    before = wb::detail::themeAnimationKeyWrites();
    over = wb::parseTheme(amp, named("t.wbtheme"));
    CHECK(wb::detail::themeAnimationKeyWrites() - before <= 65536);
    CHECK_FALSE(over.ok());
    int errors = 0;
    for (const auto& d : over.diagnostics) errors += d.severity == wb::ThemeDiagnostic::Severity::Error;
    CHECK(errors == 1);
}

TEST_CASE("a repeated offset is one keyframe written once per declaration") {
    std::string s = "@animation a { duration: 1; 0%";
    for (int i = 0; i < 255; ++i) s += i % 2 ? ", 0%" : ", from";
    s += " {";
    for (int i = 0; i < 100; ++i) s += " opacity: 1;";
    s += " } }";
    const auto before = wb::detail::themeAnimationKeyWrites();
    auto r = parseOk(s);
    CHECK(wb::detail::themeAnimationKeyWrites() - before == 101);  // 100 writes and the fromCurrent key at 1
    REQUIRE(r.theme->animation("a")->tracks.size() == 1);
    CHECK(r.theme->animation("a")->tracks[0].keys.size() == 2);

    // A list longer than the keyframe cap is an Error, so a list's work stays bounded.
    std::string longList = "@animation a { duration: 1; 0%";
    for (int i = 0; i < 300; ++i) longList += ", 0%";
    longList += " { opacity: 1 } }";
    auto bad = wb::parseTheme(longList, named("t.wbtheme"));
    CHECK_FALSE(bad.ok());
    CHECK(formatted(bad) == "t.wbtheme:1:1053: error: a keyframe list names more than 256 offsets\n");
}

TEST_CASE("a declaration past the property cap writes nothing") {
    std::string s = "@animation a { duration: 1; from, to {";
    for (int p = 0; p < 63; ++p) s += " x-p" + std::to_string(p) + ": 1;";
    s += " scale: 2; } }";
    const auto before = wb::detail::themeAnimationKeyWrites();
    auto r = wb::parseTheme(s, named("t.wbtheme"));
    CHECK_FALSE(r.ok());
    CHECK(formatted(r).find("error: an @animation animates too many properties (more than 64)") != std::string::npos);
    CHECK(wb::detail::themeAnimationKeyWrites() - before == 126);  // ScaleX is not written either
}
