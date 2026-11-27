#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/easing.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/transients.hpp"

using doctest::Approx;
using wb::test::CountingLeaf;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

// World x and y are layout units of the 400x300 window; z is the distance (negative: behind).
std::optional<wb::Projection> project(wb::Vec3 p) {
    return wb::Projection{{p.x / 400, p.y / 300}, p.z < 0, std::abs(p.z)};
}

// A 400x300 window: a Canvas holding a CountingLeaf sibling and a TransientLayer filling it.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    CountingLeaf& sib;
    wb::TransientLayer& layer;

    Fixture()
        : win(ctx.createWindow({.size{400, 300}})), canvas(win.root().add<wb::Canvas>()),
          sib(canvas.add<CountingLeaf>(wb::Size{30, 10})), layer(canvas.add<wb::TransientLayer>()) {
        layer.layout().anchors = {0, 0, 1, 1};
        ctx.update(0);
    }
    // n steps of dt.
    void run(int n, double dt = 0.1) {
        for (int i = 0; i < n; ++i) ctx.update(dt);
    }
    auto at(std::size_t i) const { return wb::test::transientAt(layer, i); }
    // Shape lookups one paint of the window makes (the layer is the only text in it).
    std::uint64_t lookups() {
        auto& c = ctx.textCache();
        const std::uint64_t before = c.hits() + c.misses();
        (void)ctx.paintWindow(win);
        return c.hits() + c.misses() - before;
    }
    // Vertices drawn in the layer's foreground colour (any alpha).
    std::size_t inkVertices() {
        const wb::DrawList dl = ctx.paintWindow(win);
        const std::uint32_t rgb = layer.style().foreground.packABGR() & 0xFFFFFFu;
        std::size_t n = 0;
        for (const auto& v : dl.vertices)
            if ((v.color & 0xFFFFFFu) == rgb && (v.color >> 24) != 0) ++n;
        return n;
    }
};

float outCubic(float t) { return wb::Easing(wb::Ease::OutCubic)(t); }

}  // namespace

TEST_CASE("a number rises, pops and fades on schedule") {
    Fixture f;
    REQUIRE(f.layer.spawnNumber(wb::Vec2{100, 100}, -42));
    CHECK(f.layer.liveCount() == 1);
    CHECK(f.layer.isTicking());
    SUBCASE("pop") {
        f.ctx.update(0.06);
        const auto p = f.at(0);
        CHECK(p.shown);
        CHECK(p.scale == Approx(1.5f + (1.f - 1.5f) * outCubic(0.5f)).epsilon(1e-4));
        CHECK(p.opacity == Approx(1));
        CHECK(p.centre.y == Approx(100 - 48 * 0.06).epsilon(1e-4));
    }
    SUBCASE("rise, fade and expire") {
        f.run(3);
        auto p = f.at(0);
        CHECK(std::abs(p.centre.x - 100) < 0.01f);
        CHECK(std::abs(p.centre.y - (100 - 14.4f)) < 0.01f);
        CHECK(p.scale == Approx(1));
        CHECK(p.opacity == Approx(1));
        f.ctx.update(0.42);  // age 0.72
        p = f.at(0);
        CHECK(p.opacity == Approx(1 - (0.72 - 0.54) / 0.36).epsilon(1e-3));
        CHECK(f.layer.liveCount() == 1);
        f.ctx.update(0.18);  // age 0.9
        CHECK(f.layer.liveCount() == 0);
        f.ctx.update(0.1);
        CHECK_FALSE(f.layer.isTicking());
    }
}

TEST_CASE("the painted number sits on its placement") {
    Fixture f;
    REQUIRE(f.layer.spawnNumber(wb::Vec2{100, 100}, -42));
    f.run(3);  // scale 1, opacity 1
    const wb::DrawList dl = f.ctx.paintWindow(f.win);
    const std::uint32_t fg = f.layer.style().foreground.packABGR();
    float lo = 1e9f, hi = -1e9f, top = 1e9f, bottom = -1e9f;
    for (const auto& v : dl.vertices)
        if (v.color == fg) {
            lo = std::min(lo, v.pos.x);
            hi = std::max(hi, v.pos.x);
            top = std::min(top, v.pos.y);
            bottom = std::max(bottom, v.pos.y);
        }
    // Three MonoTestFont boxes inside 3 advances (0.6 em each) centred on x 100, around y 85.6.
    const float adv = 0.6f * f.layer.style().fontSize;
    CHECK(lo >= 100 - 1.5f * adv - 1);
    CHECK(hi <= 100 + 1.5f * adv + 1);
    CHECK(hi - lo > 2 * adv);
    CHECK(top < 85.6f);
    CHECK(bottom > 85.6f);
}

TEST_CASE("numbers draw one cached run per character with the sign") {
    Fixture f;
    REQUIRE(f.layer.spawnNumber(wb::Vec2{100, 100}, -42));
    f.ctx.update(0.01);
    CHECK(f.lookups() == 3);
    f.layer.clear();
    const wb::TransientKindId plus = f.layer.addKind({.plusSign = true});
    REQUIRE(f.layer.spawnNumber(wb::Vec2{100, 100}, 7, plus));
    CHECK(f.lookups() == 2);
    f.layer.clear();
    REQUIRE(f.layer.spawnNumber(wb::Vec2{100, 100}, 7));
    CHECK(f.lookups() == 1);
    f.layer.clear();
    REQUIRE(f.layer.spawnNumber(wb::Vec2{100, 100}, 0, plus));
    CHECK(f.lookups() == 1);
    f.layer.clear();
    REQUIRE(f.layer.spawnNumber(wb::Vec2{100, 100}, std::numeric_limits<std::int64_t>::min()));
    CHECK(f.lookups() == 20);
    f.layer.clear();
    REQUIRE(f.layer.spawnText(wb::Vec2{100, 100}, "CRIT!"));
    CHECK(f.lookups() == 1);
}

TEST_CASE("text is truncated at a UTF-8 boundary") {
    Fixture f;
    auto ink = [&](const std::string& text) {
        f.layer.clear();
        REQUIRE(f.layer.spawnText(wb::Vec2{200, 150}, text));
        return f.inkVertices();
    };
    // 22 ASCII bytes, a 2-byte character at bytes 22 and 23, then 6 more: 30 bytes.
    const std::string s = std::string(22, 'a') + "\xC3\xA9" + std::string(6, 'b');
    REQUIRE(s.size() == 30);
    const std::size_t kept22 = ink(std::string(22, 'a'));
    CHECK(kept22 > 0);
    CHECK(ink(s) == kept22);
    // 23 ASCII bytes are kept whole; a 24th is cut.
    const std::size_t kept23 = ink(std::string(23, 'a'));
    CHECK(kept23 > kept22);
    CHECK(ink(std::string(40, 'a')) == kept23);
}

TEST_CASE("gravity and spread follow the seed") {
    const wb::TransientKind k{.gravity{0, 100}, .spread = 20};
    auto positions = [&](std::uint32_t seed) {
        Fixture f;
        f.layer.setSeed(seed);
        const wb::TransientKindId id = f.layer.addKind(k);
        for (int i = 0; i < 5; ++i) REQUIRE(f.layer.spawnNumber(wb::Vec2{200, 150}, i, id));
        f.run(5);
        std::vector<wb::Vec2> out;
        for (std::size_t i = 0; i < f.layer.liveCount(); ++i) out.push_back(f.at(i).centre);
        return out;
    };
    const auto a = positions(7), b = positions(7), c = positions(8);
    REQUIRE(a.size() == 5);
    bool spread = false, differs = false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].x == b[i].x);
        CHECK(a[i].y == b[i].y);
        CHECK(std::abs(a[i].x - 200) <= 20 * 0.5f + 1e-3f);
        spread = spread || a[i].x != 200;
        differs = differs || a[i].x != c[i].x;
        // y = 150 - 48 * 0.5 + 0.5 * 100 * 0.25
        CHECK(a[i].y == Approx(150 - 24 + 12.5));
    }
    CHECK(spread);
    CHECK(differs);
}

TEST_CASE("overflow replaces the oldest and allocates nothing") {
    Fixture f;
    f.layer.setCapacity(4);
    CHECK(f.layer.capacity() == 4);
    // Ages tell spawns apart: spawn i of 1000 runs after i ticks of 0.0001.
    for (int i = 0; i < 1000; ++i) {
        REQUIRE(f.layer.spawnNumber(wb::Vec2{static_cast<float>(i % 400), 100}, i));
        f.ctx.update(0.0001);
    }
    CHECK(f.layer.liveCount() == 4);
    for (std::size_t i = 0; i < 4; ++i)
        CHECK(f.at(i).centre.x == Approx(static_cast<float>(996 + i) - 400 * 2));  // 996..999 % 400
    // Oldest first.
    CHECK(f.at(0).age > f.at(3).age);
    SUBCASE("1000 spawns into a 256 pool in one frame") {
        f.layer.setCapacity(256);
        f.layer.clear();
        for (int i = 0; i < 1000; ++i) REQUIRE(f.layer.spawnNumber(wb::Vec2{static_cast<float>(i % 400), 1}, i));
        CHECK(f.layer.liveCount() == 256);
        CHECK(f.at(0).centre.x == Approx(static_cast<float>(744 - 400)));
        CHECK(f.at(255).centre.x == Approx(static_cast<float>(999 - 800)));
    }
    SUBCASE("shrinking keeps the newest") {
        f.layer.setCapacity(2);
        CHECK(f.layer.liveCount() == 2);
        CHECK(f.at(0).centre.x == Approx(198));
        CHECK(f.at(1).centre.x == Approx(199));
        f.layer.setCapacity(0);
        CHECK(f.layer.capacity() == 1);
        CHECK(f.at(0).centre.x == Approx(199));
        f.layer.setCapacity(100000);
        CHECK(f.layer.capacity() == 4096);
        CHECK(f.layer.liveCount() == 1);
    }
}

TEST_CASE("bad spawns are dropped") {
    Fixture f;
    const wb::Rect uv{0, 0, 1, 1};
    const auto tex = static_cast<wb::TextureId>(1);
    CHECK_FALSE(f.layer.spawnNumber(wb::Vec2{kNaN, 10}, 1));
    CHECK_FALSE(f.layer.spawnText(wb::Vec2{10, std::numeric_limits<float>::infinity()}, "x"));
    CHECK_FALSE(f.layer.spawnNumber(wb::Vec2{10, 10}, 1, static_cast<wb::TransientKindId>(9)));
    CHECK_FALSE(f.layer.spawnIcon(wb::Vec2{10, 10}, wb::TextureId::Invalid, uv, {8, 8}));
    CHECK_FALSE(f.layer.spawnIcon(wb::Vec2{10, 10}, tex, uv, {0, 5}));
    CHECK_FALSE(f.layer.spawnIcon(wb::Vec2{10, 10}, tex, uv, {5, kNaN}));
    CHECK_FALSE(f.layer.spawnNumber(wb::Vec3{50, 50, 5}, 1));  // no projector
    f.layer.setProjector(project);
    CHECK_FALSE(f.layer.spawnNumber(wb::Vec3{50, 50, -5}, 1));  // behind
    CHECK_FALSE(f.layer.spawnNumber(wb::Vec3{kNaN, 50, 5}, 1));
    f.layer.setProjector([](wb::Vec3) { return std::optional<wb::Projection>{}; });
    CHECK_FALSE(f.layer.spawnText(wb::Vec3{50, 50, 5}, "x"));
    CHECK_FALSE(f.layer.setKind(static_cast<wb::TransientKindId>(9), {}));
    CHECK(f.layer.liveCount() == 0);
    CHECK_FALSE(f.layer.isTicking());
    CHECK(f.layer.spawnIcon(wb::Vec2{10, 10}, tex, uv, {8, 8}));
    CHECK(f.layer.liveCount() == 1);
}

TEST_CASE("a dt spike expires instead of overshooting") {
    Fixture f;
    REQUIRE(f.layer.spawnNumber(wb::Vec2{100, 100}, 5));
    REQUIRE(f.layer.spawnText(wb::Vec2{100, 200}, "ok"));
    f.ctx.update(0.1);
    CHECK(f.inkVertices() > 0);
    f.ctx.update(10);
    CHECK(f.layer.liveCount() == 0);
    CHECK(f.inkVertices() == 0);
}

TEST_CASE("time scale 0 freezes transients") {
    Fixture f;
    REQUIRE(f.layer.spawnNumber(wb::Vec2{100, 100}, 5));
    f.ctx.update(0.2);
    const auto before = f.at(0);
    f.ctx.animator().setTimeScale(0);
    f.run(50);
    CHECK(f.layer.liveCount() == 1);
    CHECK(f.at(0).age == before.age);
    CHECK(f.at(0).centre.y == before.centre.y);
    f.ctx.animator().setTimeScale(1);
    f.ctx.update(0.1);
    CHECK(f.at(0).age == Approx(before.age + 0.1));
}

TEST_CASE("a hidden layer pauses and resumes") {
    Fixture f;
    REQUIRE(f.layer.spawnNumber(wb::Vec2{100, 100}, 5));
    f.ctx.update(0.3);
    const double age = f.at(0).age;
    SUBCASE("itself hidden") { f.layer.setVisible(false, wb::Transition::Immediate); }
    SUBCASE("an ancestor hidden") { f.canvas.setVisible(false, wb::Transition::Immediate); }
    f.run(20);  // two seconds: far past its life
    CHECK(f.layer.liveCount() == 1);
    CHECK(f.at(0).age == age);
    CHECK_FALSE(f.layer.isTicking());
    CHECK(f.inkVertices() == 0);
    // A spawn while hidden waits too.
    REQUIRE(f.layer.spawnNumber(wb::Vec2{100, 100}, 6));
    f.run(3);
    CHECK(f.at(1).age == 0);
    f.layer.setVisible(true, wb::Transition::Immediate);
    f.canvas.setVisible(true, wb::Transition::Immediate);
    f.ctx.update(0);
    CHECK(f.inkVertices() > 0);  // the paint resumes it
    CHECK(f.layer.isTicking());
    f.ctx.update(0.1);
    CHECK(f.at(0).age == Approx(age + 0.1));
    CHECK(f.at(1).age == Approx(0.1));
}

TEST_CASE("world transients follow their point") {
    Fixture f;
    f.layer.setProjector(project);
    REQUIRE(f.layer.spawnNumber(wb::Vec3{50, 50, 5}, 12));
    f.run(2);  // age 0.2: rose 9.6
    auto p = f.at(0);
    CHECK(p.shown);
    CHECK(p.centre.x == Approx(50));
    CHECK(p.centre.y == Approx(50 - 9.6));
    f.layer.setProjector([](wb::Vec3 w) { return project({w.x + 20, w.y, w.z}); });
    f.layer.reproject();
    p = f.at(0);
    CHECK(p.centre.x == Approx(70));
    CHECK(p.centre.y == Approx(50 - 9.6));
    // Behind: skipped while it ages.
    f.layer.setProjector([](wb::Vec3 w) { return project({w.x, w.y, -w.z}); });
    f.layer.reproject();
    CHECK_FALSE(f.at(0).shown);
    CHECK(f.inkVertices() == 0);
    f.ctx.update(0.1);
    CHECK(f.at(0).age == Approx(0.3));
    f.layer.setProjector(project);
    f.layer.reproject();
    CHECK(f.at(0).shown);
    CHECK(f.at(0).centre.x == Approx(50));
    CHECK(f.inkVertices() > 0);
    // A NaN or nullopt projection skips it too.
    f.layer.setProjector([](wb::Vec3) { return std::optional<wb::Projection>{wb::Projection{{kNaN, 0.5f}}}; });
    f.layer.reproject();
    CHECK_FALSE(f.at(0).shown);
    f.layer.setProjector(project);
    f.layer.reproject();
    f.layer.setProjector({});
    f.layer.reproject();  // no projector: unprojectable, skipped
    CHECK_FALSE(f.at(0).shown);
}

TEST_CASE("a projector may throw, spawn, clear or remove the layer") {
    Fixture f;
    f.layer.setProjector(project);
    REQUIRE(f.layer.spawnNumber(wb::Vec3{50, 50, 5}, 1));
    REQUIRE(f.layer.spawnNumber(wb::Vec3{60, 50, 5}, 2));
    SUBCASE("throw on spawn spawns nothing") {
        f.layer.setProjector([](wb::Vec3) -> std::optional<wb::Projection> { throw std::runtime_error("x"); });
        CHECK_THROWS(f.layer.spawnNumber(wb::Vec3{1, 1, 1}, 3));
        CHECK(f.layer.liveCount() == 2);
        CHECK_THROWS(f.layer.reproject());
        CHECK(f.at(0).centre.x == Approx(50));
        CHECK(f.at(1).centre.x == Approx(60));
    }
    SUBCASE("spawn and clear from inside") {
        f.layer.setCapacity(2);
        int calls = 0;
        f.layer.setProjector([&](wb::Vec3 w) {
            if (++calls == 1) {
                f.layer.spawnNumber(wb::Vec2{1, 1}, 9);  // replaces the oldest
                f.layer.clear();
                f.layer.spawnText(wb::Vec2{2, 2}, "a");
            }
            return project(w);
        });
        f.layer.reproject();
        CHECK(f.layer.liveCount() == 1);
        CHECK(f.at(0).centre.x == Approx(2));
    }
    SUBCASE("remove the layer") {
        f.layer.setProjector([&](wb::Vec3 w) {
            f.layer.remove(wb::Transition::Immediate);
            return project(w);
        });
        f.layer.reproject();
        f.ctx.update(0.1);
        CHECK(f.canvas.children().size() == 1);
    }
}

TEST_CASE("spawning and ticking never relayout") {
    Fixture f;
    f.ctx.update(0);
    f.sib.reset();
    const std::uint64_t measures = wb::test::measureCalls();
    for (int i = 0; i < 60; ++i) {
        f.layer.spawnNumber(wb::Vec2{static_cast<float>(i * 5), 100}, i);
        f.layer.spawnText(wb::Vec2{100, static_cast<float>(i * 4)}, "hit");
        f.ctx.update(1.0 / 60);
        (void)f.ctx.paintWindow(f.win);
    }
    CHECK(f.layer.liveCount() > 0);
    CHECK(f.sib.measures == 0);
    CHECK(f.sib.arranges == 0);
    CHECK(wb::test::measureCalls() == measures);
}

TEST_CASE("the layer fills its parent and takes no input") {
    Fixture f;
    CHECK(f.layer.bounds().w == Approx(400));
    CHECK(f.layer.bounds().h == Approx(300));
    CHECK(f.layer.typeName() == "TransientLayer");
    CHECK(f.layer.role() == wb::Role::Generic);
    CHECK(f.layer.capacity() == wb::TransientLayer::kDefaultCapacity);
    CHECK(f.layer.style().fontSize == Approx(16));
    CHECK(f.layer.measure({kNaN, 50}).w == 0);
    CHECK(f.layer.measure({kNaN, 50}).h == 50);
}

TEST_CASE("a non-finite world point or empty text is dropped before the projector runs") {
    Fixture f;
    int calls = 0;
    f.layer.setProjector([&](wb::Vec3 w) {
        ++calls;
        return project(w);
    });
    const auto tex = static_cast<wb::TextureId>(1);
    CHECK_FALSE(f.layer.spawnNumber(wb::Vec3{kNaN, 50, 5}, 1));
    CHECK_FALSE(f.layer.spawnText(wb::Vec3{50, std::numeric_limits<float>::infinity(), 5}, "x"));
    CHECK_FALSE(f.layer.spawnIcon(wb::Vec3{50, 50, kNaN}, tex, {0, 0, 1, 1}, {8, 8}));
    CHECK_FALSE(f.layer.spawnText(wb::Vec3{50, 50, 5}, ""));
    CHECK(calls == 0);
    CHECK_FALSE(f.layer.spawnText(wb::Vec2{50, 50}, ""));
    CHECK(f.layer.liveCount() == 0);
}

TEST_CASE("world text and icons follow their point") {
    Fixture f;
    f.layer.setProjector(project);
    const auto tex = static_cast<wb::TextureId>(7);
    REQUIRE(f.layer.spawnText(wb::Vec3{80, 60, 5}, "CRIT"));
    REQUIRE(f.layer.spawnIcon(wb::Vec3{120, 90, 5}, tex, {0, 0, 1, 1}, {16, 16}));
    f.run(1);  // rose 4.8
    CHECK(f.at(0).shown);
    CHECK(f.at(0).centre.x == Approx(80));
    CHECK(f.at(0).centre.y == Approx(60 - 4.8));
    CHECK(f.at(1).centre.x == Approx(120));
    CHECK(f.at(1).centre.y == Approx(90 - 4.8));
    f.layer.setProjector([](wb::Vec3 w) { return project({w.x - 30, w.y, w.z}); });
    f.layer.reproject();
    CHECK(f.at(0).centre.x == Approx(50));
    CHECK(f.at(1).centre.x == Approx(90));
}

TEST_CASE("an icon entry draws an image of its texture") {
    Fixture f;
    const auto tex = static_cast<wb::TextureId>(42);
    REQUIRE(f.layer.spawnIcon(wb::Vec2{200, 150}, tex, {0, 0, 1, 1}, {20, 10}));
    f.run(3);  // scale 1, opacity 1
    const wb::DrawList dl = f.ctx.paintWindow(f.win);
    const wb::DrawCmd* cmd = nullptr;
    for (const auto& c : dl.commands)
        if (c.texture == tex) cmd = &c;
    REQUIRE(cmd != nullptr);
    CHECK(cmd->effect == wb::Effect::Textured);
    REQUIRE(cmd->indexCount >= 6);
    float lo = 1e9f, hi = -1e9f, top = 1e9f, bottom = -1e9f;
    for (std::uint32_t i = cmd->indexOffset; i < cmd->indexOffset + cmd->indexCount; ++i) {
        const wb::Vec2 v = dl.vertices[dl.indices[i]].pos;
        lo = std::min(lo, v.x);
        hi = std::max(hi, v.x);
        top = std::min(top, v.y);
        bottom = std::max(bottom, v.y);
    }
    // 20 x 10 centred on (200, 150 - 14.4), in pixels at the window's scale.
    const float k = f.win.dpiScale() * f.ctx.userScale();
    CHECK(lo == Approx(190 * k).epsilon(0.01));
    CHECK(hi == Approx(210 * k).epsilon(0.01));
    CHECK(top == Approx((150 - 14.4 - 5) * k).epsilon(0.01));
    CHECK(bottom == Approx((150 - 14.4 + 5) * k).epsilon(0.01));
}
