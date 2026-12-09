#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

#include "widgetbox/skin.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"

using doctest::Approx;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

wb::NineSlice sheet(wb::TextureId id, wb::Size texture) {
    wb::NineSlice n;
    n.texture = id;
    n.textureSize = texture;
    return n;
}

wb::NineSlice sanitized(wb::NineSlice n) {
    wb::detail::sanitize(n);
    return n;
}

}  // namespace

TEST_CASE("skin values are sanitised") {
    const wb::NineSlice base = sheet(wb::TextureId{1}, {4096, 4096});

    SUBCASE("density") {
        for (float d : {kNaN, -2.f, 0.f}) {
            wb::NineSlice n = base;
            n.density = d;
            CHECK(sanitized(n).density == 1);
        }
        wb::NineSlice n = base;
        n.density = 1e9f;
        CHECK(sanitized(n).density == 16);
    }
    SUBCASE("count") {
        wb::NineSlice n = base;
        n.region = {0, 0, 1, 1};
        n.frames.count = 0;
        CHECK(sanitized(n).frames.count == 1);
        n.frames.count = 5000;
        CHECK(sanitized(n).frames.count == 1024);
    }
    SUBCASE("columns") {
        wb::NineSlice n = base;
        n.region = {0, 0, 8, 8};
        n.frames.count = 8;
        n.frames.columns = 0;
        CHECK(sanitized(n).frames.columns == 8);
        n.frames.columns = 9;
        CHECK(sanitized(n).frames.columns == 8);
        n.frames.columns = 3;
        CHECK(sanitized(n).frames.columns == 3);
    }
    SUBCASE("fps") {
        for (float f : {kNaN, 0.f}) {
            wb::NineSlice n = base;
            n.frames.fps = f;
            CHECK(sanitized(n).frames.fps == 12);
        }
        wb::NineSlice n = base;
        n.frames.fps = 1000;
        CHECK(sanitized(n).frames.fps == 240);
    }
    SUBCASE("gap") {
        // The brief's 1e6 does not fit the uint16 field: its largest value stands in.
        wb::NineSlice n = base;
        n.frames.gap = 65535;
        CHECK(sanitized(n).frames.gap == 4096);
    }
    SUBCASE("region") {
        wb::NineSlice n = sheet(wb::TextureId{1}, {64, 64});
        n.region = {60, 60, 10, 10};
        CHECK(sanitized(n).region == wb::Rect{60, 60, 4, 4});
        n.region = {70, 0, 10, 10};  // wholly outside: the whole texture
        CHECK(sanitized(n).region == wb::Rect{});
    }
    SUBCASE("frames past the texture") {
        wb::NineSlice n = sheet(wb::TextureId{1}, {128, 32});
        n.region = {0, 0, 32, 32};
        n.frames.count = 8;
        const wb::NineSlice s = sanitized(n);
        CHECK(s.frames.count == 4);
        CHECK(s.frames.columns == 4);
    }
    SUBCASE("slices") {
        wb::NineSlice n = sheet(wb::TextureId{1}, {64, 64});
        n.slice = {40, 40, 40, 40};
        const wb::NineSlice s = sanitized(n);
        CHECK(s.slice.left == Approx(32));
        CHECK(s.slice.right == Approx(32));
        CHECK(s.slice.top == Approx(32));
        CHECK(s.slice.bottom == Approx(32));
        n.slice = {-3, kNaN, 4, 4};
        const wb::NineSlice t = sanitized(n);
        CHECK(t.slice == wb::Insets{0, 0, 4, 4});
    }
    SUBCASE("sanitising twice changes nothing") {
        wb::NineSlice n = sheet(wb::TextureId{1}, {100, 50});
        n.region = {10, 10, 30, 30};
        n.frames = {.count = 9, .columns = 0, .gap = 3, .fps = 1000, .loop = false};
        n.slice = {20, 20, 20, 20};
        n.density = kNaN;
        const wb::NineSlice once = sanitized(n);
        CHECK(sanitized(once) == once);
    }
}

TEST_CASE("skinFrame steps at the frame rate and loops") {
    const wb::SkinFrames f{.count = 8, .fps = 12};
    auto a = wb::detail::skinFrame(f, 0);
    CHECK(a.index == 0);
    CHECK(a.nextIn == Approx(1.0 / 12));
    CHECK(wb::detail::skinFrame(f, 0.5).index == 6);
    auto b = wb::detail::skinFrame(f, 0.7);
    CHECK(b.index == 0);
    CHECK(std::abs(b.nextIn - 0.05) < 1e-9);
    CHECK(wb::detail::skinFrame(f, -1).index == 0);
    CHECK(wb::detail::skinFrame(f, std::numeric_limits<double>::quiet_NaN()).index == 0);
}

TEST_CASE("skinFrame treats an elapsed time whose frame count overflows as infinite") {
    // 1e306 s at 240 fps overflows a double: the infinite time's answer, never a NaN frame.
    const wb::SkinFrames loop{.count = 8, .fps = 1000};
    const auto a = wb::detail::skinFrame(loop, 1e306);
    CHECK(a.index == 0);
    CHECK(a.nextIn == Approx(1.0 / 240));
    const wb::SkinFrames once{.count = 8, .fps = 1000, .loop = false};
    const auto b = wb::detail::skinFrame(once, 1e306);
    CHECK(b.index == 7);
    CHECK(std::isinf(b.nextIn));
}

TEST_CASE("a one-shot holds its last frame and reports no next change") {
    const wb::SkinFrames f{.count = 8, .fps = 12, .loop = false};
    auto a = wb::detail::skinFrame(f, 10);
    CHECK(a.index == 7);
    CHECK(std::isinf(a.nextIn));
    CHECK(wb::detail::skinFrame(f, 0.25).index == 3);
}

TEST_CASE("a single-frame skin never changes") {
    const wb::SkinFrames f{};
    for (double e : {0.0, 0.5, 100.0}) {
        auto a = wb::detail::skinFrame(f, e);
        CHECK(a.index == 0);
        CHECK(std::isinf(a.nextIn));
    }
}

TEST_CASE("frameRegion walks the sheet by columns and gap") {
    wb::NineSlice n = sheet(wb::TextureId{1}, {256, 256});
    n.region = {0, 0, 32, 32};
    n.frames = {.count = 8, .columns = 4, .gap = 2};
    CHECK(wb::detail::frameRegion(n, 5) == wb::Rect{34, 34, 32, 32});
    CHECK(wb::detail::frameRegion(n, 0) == wb::Rect{0, 0, 32, 32});
    // An empty region is the whole texture.
    wb::NineSlice w = sheet(wb::TextureId{1}, {16, 16});
    CHECK(wb::detail::frameRegion(w, 0) == wb::Rect{0, 0, 16, 16});
}

TEST_CASE("lerp blends the tint of the same skin and cross-fades different ones") {
    const wb::NineSlice skinA = sheet(wb::TextureId{1}, {32, 32});
    const wb::NineSlice skinB = sheet(wb::TextureId{2}, {32, 32});
    const wb::Color white{255, 255, 255, 255}, red{255, 0, 0, 255};

    SUBCASE("same image") {
        wb::Style a, b;
        a.skin = skinA;
        b.skin = skinA;
        a.skinTint = white;
        b.skinTint = red;
        const wb::Style r = wb::lerp(a, b, 0.5f);
        CHECK(r.skin == skinA);
        CHECK_FALSE(r.skinFrom);
        CHECK(r.skinMix == 1);
        CHECK(r.skinTint == wb::lerp(white, red, 0.5f));
    }
    SUBCASE("skins") {
        wb::Style a, b;
        a.skin = skinA;
        b.skin = skinB;
        wb::Style r = wb::lerp(a, b, 0.3f);
        CHECK(r.skin == skinB);
        CHECK(r.skinFrom == skinA);
        CHECK(r.skinMix == Approx(0.3f));
        r = wb::lerp(a, b, 1);
        CHECK(r.skin == skinB);
        CHECK_FALSE(r.skinFrom);
        CHECK(r.skinMix == 1);
        a.skin.reset();
        r = wb::lerp(a, b, 0.3f);
        CHECK(r.skin == skinB);
        CHECK_FALSE(r.skinFrom);
        CHECK(r.skinMix == Approx(0.3f));
    }
    SUBCASE("marks") {
        wb::Style a, b;
        a.mark = skinA;
        b.mark = skinB;
        a.markTint = white;
        b.markTint = red;
        wb::Style r = wb::lerp(a, b, 0.3f);
        CHECK(r.mark == skinB);
        CHECK(r.markFrom == skinA);
        CHECK(r.markMix == Approx(0.3f));
        CHECK(r.markTint == wb::lerp(white, red, 0.3f));
        r = wb::lerp(a, b, 1);
        CHECK_FALSE(r.markFrom);
        CHECK(r.markMix == 1);
        a.mark.reset();
        r = wb::lerp(a, b, 0.3f);
        CHECK(r.mark == skinB);
        CHECK_FALSE(r.markFrom);
        CHECK(r.markMix == Approx(0.3f));
        b.mark = skinA;
        a.mark = skinA;
        r = wb::lerp(a, b, 0.5f);
        CHECK(r.mark == skinA);
        CHECK_FALSE(r.markFrom);
        CHECK(r.markMix == 1);
    }
    SUBCASE("filter, fit and ring skin snap at 0.5") {
        wb::Style a, b;
        b.imageFilter = wb::TextureFilter::Nearest;
        b.skinFit = wb::SkinFit::Reveal;
        b.focusRingSkin = skinB;
        wb::Style r = wb::lerp(a, b, 0.4f);
        CHECK(r.imageFilter == wb::TextureFilter::Linear);
        CHECK(r.skinFit == wb::SkinFit::Stretch);
        CHECK_FALSE(r.focusRingSkin);
        r = wb::lerp(a, b, 0.5f);
        CHECK(r.imageFilter == wb::TextureFilter::Nearest);
        CHECK(r.skinFit == wb::SkinFit::Reveal);
        CHECK(r.focusRingSkin == skinB);
    }
}

TEST_CASE("a state rule's skin-tint survives a more specific rule's new skin") {
    const wb::NineSlice skinA = sheet(wb::TextureId{1}, {32, 32});
    const wb::NineSlice skinB = sheet(wb::TextureId{2}, {32, 32});
    const wb::Color red{255, 0, 0, 255};
    const auto hovered = static_cast<std::uint8_t>(wb::WidgetState::Hovered);
    wb::Theme t(wb::themes::darkTokens());
    t.rule({.type = "Button"}, {.skin = skinA});
    t.rule({.type = "Button", .states = hovered}, {.skinTint = red});
    t.rule({.type = "Button", .tag = "big", .states = hovered}, {.skin = skinB});
    const wb::Style s = t.resolve("Button", "big", hovered);
    CHECK(s.skin == sanitized(skinB));
    CHECK(s.skinTint == red);
    CHECK(t.resolve("Button", "big", 0).skin == sanitized(skinA));
    CHECK(t.resolve("Button", "big", 0).skinTint == wb::Color{255, 255, 255, 255});
}

TEST_CASE("clearMark and clearFocusRingSkin win over a value in the same patch") {
    const wb::NineSlice skinA = sheet(wb::TextureId{1}, {32, 32});
    wb::Style s;
    s.mark = skinA;
    s.focusRingSkin = skinA;
    wb::StylePatch{.mark = skinA, .focusRingSkin = skinA, .clearMark = true, .clearFocusRingSkin = true}
        .applyTo(s);
    CHECK_FALSE(s.mark);
    CHECK_FALSE(s.focusRingSkin);
    wb::StylePatch{.mark = skinA, .focusRingSkin = skinA, .skinTint = wb::Color{1, 2, 3, 4},
                   .markTint = wb::Color{5, 6, 7, 8}, .imageFilter = wb::TextureFilter::Nearest,
                   .skinFit = wb::SkinFit::Reveal}
        .applyTo(s);
    CHECK(s.mark == skinA);
    CHECK(s.focusRingSkin == skinA);
    CHECK(s.skinTint == wb::Color{1, 2, 3, 4});
    CHECK(s.markTint == wb::Color{5, 6, 7, 8});
    CHECK(s.imageFilter == wb::TextureFilter::Nearest);
    CHECK(s.skinFit == wb::SkinFit::Reveal);
}

TEST_CASE("resolve sanitises every skin, mark and ring skin it returns") {
    wb::NineSlice bad = sheet(wb::TextureId{1}, {64, 64});
    bad.region = {60, 60, 10, 10};
    bad.density = kNaN;
    bad.frames.count = 0;
    bad.frames.fps = 0;
    bad.slice = {-1, 40, 40, 40};
    wb::Theme t(wb::themes::darkTokens());
    t.rule({.type = "Button"}, {.skin = bad, .mark = bad, .focusRingSkin = bad});
    const wb::Style s = t.resolve("Button", "", 0);
    const wb::NineSlice want = sanitized(bad);
    CHECK(want.region == wb::Rect{60, 60, 4, 4});
    CHECK(want.density == 1);
    CHECK(s.skin == want);
    CHECK(s.mark == want);
    CHECK(s.focusRingSkin == want);
}
