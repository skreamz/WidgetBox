#include <doctest/doctest.h>

#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/skin.hpp"

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

wb::TextureRef ref(std::uint32_t id, wb::Size size = {64, 32}) {
    wb::TextureRef r;
    r.texture = static_cast<wb::TextureId>(id);
    r.textureSize = size;
    return r;
}

// A resolver over a table the test edits, counting the calls per name.
struct Table {
    std::vector<std::pair<std::string, std::optional<wb::TextureRef>>> entries;
    std::vector<std::string> calls;
    void set(std::string_view name, std::optional<wb::TextureRef> r) {
        for (auto& e : entries)
            if (e.first == name) {
                e.second = r;
                return;
            }
        entries.emplace_back(std::string(name), r);
    }
    int callsFor(std::string_view name) const {
        int n = 0;
        for (const auto& c : calls)
            if (c == name) ++n;
        return n;
    }
    wb::TextureResolver resolver() {
        return [this](std::string_view name) -> std::optional<wb::TextureRef> {
            calls.emplace_back(name);
            for (const auto& e : entries)
                if (e.first == name) return e.second;
            return std::nullopt;
        };
    }
};

}  // namespace

TEST_CASE("names are interned once") {
    wb::Context ctx;
    const wb::TextureName a = ctx.textureName("a");
    CHECK(a != wb::TextureName::Invalid);
    CHECK(ctx.textureName("a") == a);
    const wb::TextureName b = ctx.textureName("b");
    CHECK(b != a);
    CHECK(ctx.textureName("") == wb::TextureName::Invalid);
    CHECK(ctx.textureNameText(a) == "a");
    CHECK(ctx.textureNameText(b) == "b");
    CHECK(ctx.textureNameText(wb::TextureName::Invalid).empty());
    CHECK(ctx.textureNameText(static_cast<wb::TextureName>(999)).empty());
    CHECK(ctx.lookupTexture(wb::TextureName::Invalid) == nullptr);
    CHECK(ctx.lookupTexture(static_cast<wb::TextureName>(999)) == nullptr);
    CHECK(ctx.resolveTextureName("a").first == a);
}

TEST_CASE("a name resolves in the next update and not before") {
    wb::Context ctx;
    Table t;
    t.set("a", ref(7));
    ctx.setTextureResolver(t.resolver());
    const wb::TextureName a = ctx.textureName("a");
    CHECK(ctx.lookupTexture(a) == nullptr);
    CHECK(t.calls.empty());
    ctx.update(0);
    REQUIRE(ctx.lookupTexture(a) != nullptr);
    CHECK(*ctx.lookupTexture(a) == ref(7));
    CHECK(t.callsFor("a") == 1);
    ctx.update(0);
    CHECK(t.callsFor("a") == 1);
}

TEST_CASE("resolveTextureName resolves at once and reports unknown names") {
    wb::Context ctx;
    Table t;
    t.set("a", ref(7));
    ctx.setTextureResolver(t.resolver());
    const auto [a, ok] = ctx.resolveTextureName("a");
    CHECK(ok);
    REQUIRE(ctx.lookupTexture(a) != nullptr);
    CHECK(ctx.lookupTexture(a)->texture == wb::TextureId{7});
    CHECK(t.callsFor("a") == 1);
    const auto [u, known] = ctx.resolveTextureName("unknown");
    CHECK_FALSE(known);
    CHECK(u != wb::TextureName::Invalid);
    CHECK(ctx.lookupTexture(u) == nullptr);
    CHECK(ctx.resolveTextureName("") == std::pair{wb::TextureName::Invalid, false});
    // Resolved now, so the next update does not ask again.
    ctx.update(0);
    CHECK(t.callsFor("a") == 1);
    CHECK(t.callsFor("unknown") == 1);
    // Asked again on every call (a theme reload asks the engine again).
    ctx.resolveTextureName("a");
    CHECK(t.callsFor("a") == 2);
    // Without a resolver nothing resolves.
    wb::Context bare;
    const auto [n, resolved] = bare.resolveTextureName("a");
    CHECK_FALSE(resolved);
    CHECK(bare.lookupTexture(n) == nullptr);
}

TEST_CASE("the resolver is never called during paint or render") {
    wb::Context ctx;
    wb::test::RecordingRenderer renderer;
    ctx.setRenderer(&renderer);
    ctx.createWindow({.size = {100, 100}});
    Table t;
    t.set("a", ref(7));
    bool painting = false;
    ctx.setTextureResolver([&](std::string_view name) -> std::optional<wb::TextureRef> {
        CHECK_FALSE(painting);
        return t.resolver()(name);
    });
    const wb::TextureName a = ctx.textureName("a");
    ctx.update(0);
    t.set("a", ref(8));
    ctx.refreshTextureNames();
    ctx.textureName("b");
    const auto before = t.calls.size();
    painting = true;
    ctx.prepareFrame();
    ctx.render();
    ctx.render();
    painting = false;
    CHECK(t.calls.size() == before);
    REQUIRE(ctx.lookupTexture(a) != nullptr);
    CHECK(ctx.lookupTexture(a)->texture == wb::TextureId{7});
    ctx.update(0);
    CHECK(ctx.lookupTexture(a)->texture == wb::TextureId{8});
}

TEST_CASE("refreshTextureName asks again and a new handle repaints without relayout") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size = {100, 100}});
    auto& leaf = w.root().add<wb::test::CountingLeaf>();
    Table t;
    t.set("a", ref(7));
    t.set("b", ref(9));
    ctx.setTextureResolver(t.resolver());
    const wb::TextureName a = ctx.textureName("a");
    ctx.textureName("b");
    ctx.update(0);
    ctx.render();
    leaf.reset();
    const int layoutPasses = leaf.arranges + leaf.measures;
    wb::test::clearRedraw(ctx);

    // The same result changes nothing.
    ctx.refreshTextureName("a");
    ctx.update(0);
    CHECK(t.callsFor("a") == 2);
    CHECK_FALSE(ctx.needsRedraw());

    t.set("a", ref(8));
    ctx.refreshTextureName("a");
    ctx.update(0);
    CHECK(t.callsFor("a") == 3);
    CHECK(t.callsFor("b") == 1);  // only the refreshed name
    CHECK(ctx.needsRedraw());
    CHECK(leaf.arranges + leaf.measures == layoutPasses);
    REQUIRE(ctx.lookupTexture(a) != nullptr);
    CHECK(ctx.lookupTexture(a)->texture == wb::TextureId{8});
    // An unknown name is ignored (not interned).
    ctx.refreshTextureName("never");
    ctx.update(0);
    CHECK(t.callsFor("never") == 0);
}

TEST_CASE("destroying a bound texture re-resolves its names in the next update") {
    wb::Context ctx;
    const std::vector<std::byte> px(4 * 4 * 4);
    const wb::TextureId tex = ctx.createTexture({4, 4, wb::PixelFormat::RGBA8}, px);
    Table t;
    t.set("a", ref(static_cast<std::uint32_t>(tex), {4, 4}));
    t.set("b", ref(1, {1, 1}));
    ctx.setTextureResolver(t.resolver());
    const wb::TextureName a = ctx.textureName("a");
    const wb::TextureName b = ctx.textureName("b");
    ctx.update(0);
    REQUIRE(ctx.lookupTexture(a) != nullptr);
    t.set("a", std::nullopt);
    ctx.destroyTexture(tex);
    CHECK(t.callsFor("a") == 1);
    ctx.update(0);
    CHECK(t.callsFor("a") == 2);
    CHECK(t.callsFor("b") == 1);
    CHECK(ctx.lookupTexture(a) == nullptr);
    CHECK(ctx.lookupTexture(b) != nullptr);
}

TEST_CASE("resume after deviceLost re-resolves every name and a plain resume does not") {
    wb::Context ctx;
    wb::test::RecordingRenderer renderer;
    ctx.setRenderer(&renderer);
    Table t;
    t.set("a", ref(7));
    ctx.setTextureResolver(t.resolver());
    ctx.textureName("a");
    ctx.textureName("b");
    ctx.update(0);
    CHECK(t.callsFor("a") == 1);

    ctx.suspend();
    ctx.resume();
    ctx.update(0);
    CHECK(t.callsFor("a") == 1);
    CHECK(t.callsFor("b") == 1);

    ctx.deviceLost();
    ctx.update(0);
    CHECK(t.callsFor("a") == 1);
    ctx.resume();
    CHECK(t.callsFor("a") == 1);  // not before the next update
    ctx.update(0);
    CHECK(t.callsFor("a") == 2);
    CHECK(t.callsFor("b") == 2);
}

TEST_CASE("an unresolved name emits textureNameUnresolved once per resolution") {
    wb::Context ctx;
    Table t;
    ctx.setTextureResolver(t.resolver());
    std::vector<std::string> unresolved;
    ctx.textureNameUnresolved.connect([&](std::string_view n) { unresolved.emplace_back(n); });
    ctx.textureName("a");
    ctx.update(0);
    REQUIRE(unresolved.size() == 1);
    CHECK(unresolved[0] == "a");
    ctx.update(0);
    CHECK(unresolved.size() == 1);
    ctx.refreshTextureNames();
    ctx.update(0);
    CHECK(unresolved.size() == 2);
    // resolveTextureName reports through its result, not the signal.
    ctx.resolveTextureName("c");
    CHECK(unresolved.size() == 2);
    // A name that resolves emits nothing.
    t.set("a", ref(7));
    ctx.refreshTextureName("a");
    ctx.update(0);
    CHECK(unresolved.size() == 2);
}

TEST_CASE("a resolver result with an invalid id or empty size counts as unresolved") {
    wb::Context ctx;
    Table t;
    ctx.setTextureResolver(t.resolver());
    int unresolved = 0;
    ctx.textureNameUnresolved.connect([&](std::string_view) { ++unresolved; });

    SUBCASE("invalid id") {
        t.set("a", ref(0));
        CHECK_FALSE(ctx.resolveTextureName("a").second);
        ctx.refreshTextureName("a");
        ctx.update(0);
        CHECK(unresolved == 1);
    }
    SUBCASE("empty or broken sizes") {
        for (wb::Size s : {wb::Size{0, 32}, wb::Size{32, 0}, wb::Size{-4, 4}, wb::Size{kNaN, 4},
                           wb::Size{std::numeric_limits<float>::infinity(), 4}}) {
            t.set("a", ref(7, s));
            const auto [a, ok] = ctx.resolveTextureName("a");
            CHECK_FALSE(ok);
            CHECK(ctx.lookupTexture(a) == nullptr);
        }
    }
    SUBCASE("the region is clamped to the texture") {
        wb::TextureRef r = ref(7, {64, 32});
        r.region = {48, -8, 32, 16};
        t.set("a", r);
        const auto [a, ok] = ctx.resolveTextureName("a");
        CHECK(ok);
        REQUIRE(ctx.lookupTexture(a) != nullptr);
        CHECK(ctx.lookupTexture(a)->region == wb::Rect{48, 0, 16, 8});
        // A region wholly outside (or NaN) means the whole texture.
        r.region = {100, 100, 8, 8};
        t.set("a", r);
        ctx.resolveTextureName("a");
        CHECK(ctx.lookupTexture(a)->region == wb::Rect{});
        r.region = {kNaN, 0, 8, 8};
        t.set("a", r);
        ctx.resolveTextureName("a");
        CHECK(ctx.lookupTexture(a)->region == wb::Rect{});
    }
    SUBCASE("a NaN density gives 1") {
        for (float d : {kNaN, 0.f, -2.f, std::numeric_limits<float>::infinity()}) {
            wb::TextureRef r = ref(7);
            r.density = d;
            t.set("a", r);
            const auto [a, ok] = ctx.resolveTextureName("a");
            CHECK(ok);
            REQUIRE(ctx.lookupTexture(a) != nullptr);
            CHECK(ctx.lookupTexture(a)->density == 1);
        }
        wb::TextureRef r = ref(7);
        r.density = 2;
        t.set("a", r);
        CHECK(ctx.lookupTexture(ctx.resolveTextureName("a").first)->density == 2);
    }
}

TEST_CASE("a throwing resolver propagates from update and the other pending names resolve in the next update") {
    wb::Context ctx;
    Table t;
    t.set("a", ref(7));
    t.set("b", ref(8));
    t.set("c", ref(9));
    bool throwing = true;
    ctx.setTextureResolver([&](std::string_view name) -> std::optional<wb::TextureRef> {
        if (name == "b" && throwing) throw std::runtime_error("boom");
        return t.resolver()(name);
    });
    const wb::TextureName a = ctx.textureName("a");
    const wb::TextureName b = ctx.textureName("b");
    const wb::TextureName c = ctx.textureName("c");
    CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
    CHECK(ctx.lookupTexture(a) != nullptr);
    CHECK(ctx.lookupTexture(b) == nullptr);
    ctx.update(0);
    CHECK(ctx.lookupTexture(c) != nullptr);
    CHECK(ctx.lookupTexture(b) == nullptr);  // until a refresh
    throwing = false;
    ctx.update(0);
    CHECK(ctx.lookupTexture(b) == nullptr);
    ctx.refreshTextureName("b");
    ctx.update(0);
    CHECK(ctx.lookupTexture(b) != nullptr);
    // Through resolveTextureName it propagates too.
    throwing = true;
    CHECK_THROWS_AS(ctx.resolveTextureName("b"), std::runtime_error);
    CHECK(ctx.lookupTexture(b) == nullptr);
}

TEST_CASE("a re-entrant call from inside the resolver does nothing") {
    wb::Context ctx;
    Table t;
    t.set("a", ref(7));
    t.set("b", ref(8));
    int calls = 0;
    std::pair<wb::TextureName, bool> inner{};
    bool replaced = false;
    ctx.setTextureResolver([&](std::string_view name) -> std::optional<wb::TextureRef> {
        ++calls;
        if (name == "a") {
            inner = ctx.resolveTextureName("b");
            ctx.refreshTextureNames();
            ctx.refreshTextureName("a");
            ctx.setTextureResolver([&](std::string_view) -> std::optional<wb::TextureRef> {
                replaced = true;
                return std::nullopt;
            });
        }
        return t.resolver()(name);
    });
    const wb::TextureName a = ctx.textureName("a");
    ctx.update(0);
    CHECK(calls == 1);
    CHECK(inner == std::pair{wb::TextureName::Invalid, false});
    CHECK(ctx.lookupTexture(a) != nullptr);
    ctx.update(0);
    CHECK(calls == 1);  // the refreshes did nothing
    ctx.refreshTextureNames();
    ctx.update(0);
    CHECK_FALSE(replaced);  // the resolver was not replaced
    CHECK(calls == 2);
}

TEST_CASE("setTextureResolver marks every name pending") {
    wb::Context ctx;
    Table t;
    t.set("a", ref(7));
    ctx.setTextureResolver(t.resolver());
    const wb::TextureName a = ctx.textureName("a");
    ctx.update(0);
    Table u;
    u.set("a", ref(11));
    ctx.setTextureResolver(u.resolver());
    CHECK(ctx.lookupTexture(a)->texture == wb::TextureId{7});  // until the next update
    ctx.update(0);
    CHECK(u.callsFor("a") == 1);
    CHECK(ctx.lookupTexture(a)->texture == wb::TextureId{11});
    // An empty resolver unbinds every name in the next update and asks nothing.
    ctx.setTextureResolver({});
    ctx.update(0);
    CHECK(ctx.lookupTexture(a) == nullptr);
    CHECK(u.callsFor("a") == 1);
}

TEST_CASE("windowScalesChanged fires once in the update after the largest scale changes") {
    wb::Context ctx;
    CHECK(ctx.largestWindowScale() == 1);
    int fired = 0;
    ctx.windowScalesChanged.connect([&] { ++fired; });
    auto& w1 = ctx.createWindow({.size = {100, 100}});
    auto& w2 = ctx.createWindow({.size = {100, 100}});
    ctx.update(0);
    CHECK(fired == 0);

    w1.setDpiScale(2);
    CHECK(ctx.largestWindowScale() == 2);
    CHECK(fired == 0);
    ctx.update(0);
    CHECK(fired == 1);
    ctx.update(0);
    CHECK(fired == 1);

    ctx.setUserScale(1.5f);
    CHECK(ctx.largestWindowScale() == 3);
    ctx.update(0);
    CHECK(fired == 2);

    // A change that comes back before the update emits nothing.
    w2.setDpiScale(4);
    w2.setDpiScale(1);
    ctx.update(0);
    CHECK(fired == 2);

    ctx.destroyWindow(w1);
    CHECK(ctx.largestWindowScale() == 1.5f);
    ctx.update(0);
    CHECK(fired == 3);
    ctx.destroyWindow(w2);
    CHECK(ctx.largestWindowScale() == 1);
    ctx.update(0);
    CHECK(fired == 4);
}
