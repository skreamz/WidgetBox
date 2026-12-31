#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

wb::TextureRef ref(std::uint32_t id, wb::Size size = {16, 16}, wb::Rect region = {}, float density = 1) {
    wb::TextureRef r;
    r.texture = static_cast<wb::TextureId>(id);
    r.textureSize = size;
    r.region = region;
    r.density = density;
    return r;
}

struct Names {
    std::map<std::string, wb::TextureRef, std::less<>> table;
    int calls = 0;
    wb::TextureResolver resolver() {
        return [this](std::string_view name) -> std::optional<wb::TextureRef> {
            ++calls;
            const auto it = table.find(name);
            if (it == table.end()) return std::nullopt;
            return it->second;
        };
    }
};

// A Context with a window whose root holds a Row: the Row places `after` where the image ends.
struct Scene {
    Names names;
    wb::Context ctx;
    wb::Window& win;
    wb::Row& row;
    Scene() : win(ctx.createWindow({.size{200, 100}})), row(win.root().add<wb::Row>()) {
        row.setSpacing(0);
        ctx.setTextureResolver(names.resolver());
    }
    wb::Widget& addAfter() { return row.add<wb::test::CountingLeaf>(); }
};

struct Quad {
    wb::Rect dst, uv;
};

std::optional<Quad> drawn(wb::Context& ctx, wb::Window& win, std::uint32_t id) {
    const wb::DrawList& dl = ctx.paintWindow(win);
    for (const wb::DrawCmd& c : dl.commands) {
        if (c.texture != static_cast<wb::TextureId>(id) || c.indexCount == 0) continue;
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            const wb::Vertex& v = dl.vertices[dl.indices[c.indexOffset + i]];
            x0 = std::min(x0, v.pos.x);
            y0 = std::min(y0, v.pos.y);
            x1 = std::max(x1, v.pos.x);
            y1 = std::max(y1, v.pos.y);
            u0 = std::min(u0, v.uv.x);
            v0 = std::min(v0, v.uv.y);
            u1 = std::max(u1, v.uv.x);
            v1 = std::max(v1, v.uv.y);
        }
        return Quad{{x0, y0, x1 - x0, y1 - y0}, {u0, v0, u1 - u0, v1 - v0}};
    }
    return std::nullopt;
}

}  // namespace

TEST_CASE("an image shows a named texture") {
    Scene s;
    s.names.table["a"] = ref(7, {64, 64}, {32, 0, 16, 16}, 2);
    auto& image = s.row.add<wb::Image>("a");
    auto& after = s.addAfter();
    CHECK(image.textureName() == "a");
    s.ctx.update(0);
    CHECK(image.texture() == wb::TextureId{7});
    CHECK(image.measure({200, 100}) == wb::Size{8, 8});
    CHECK(after.bounds().x == doctest::Approx(8));
    const auto q = drawn(s.ctx, s.win, 7);
    REQUIRE(q);
    CHECK(q->uv.x == doctest::Approx(0.5f));
    CHECK(q->uv.y == doctest::Approx(0));
    CHECK(q->uv.w == doctest::Approx(0.25f));
    CHECK(q->uv.h == doctest::Approx(0.25f));
}

TEST_CASE("a named image follows its name") {
    Scene s;
    auto& image = s.row.add<wb::Image>("a");
    auto& after = s.addAfter();
    s.ctx.update(0);
    CHECK(image.texture() == wb::TextureId::Invalid);
    CHECK(after.bounds().x == 0);

    // Resolved later.
    s.names.table["a"] = ref(7);
    s.ctx.refreshTextureNames();
    s.ctx.update(0);
    CHECK(after.bounds().x == doctest::Approx(16));

    // Replaced by one of the same size: a repaint, no layout.
    s.names.table["a"] = ref(8);
    s.ctx.refreshTextureName("a");
    wb::test::clearRedraw(s.ctx);
    const auto measures = wb::detail::measureCalls();
    s.ctx.update(0);
    CHECK(wb::detail::measureCalls() == measures);
    CHECK(s.ctx.needsRedraw());
    CHECK(drawn(s.ctx, s.win, 8));
    CHECK_FALSE(drawn(s.ctx, s.win, 7));

    // Refreshed to a new size, lays out again in that update.
    s.names.table["a"] = ref(8, {32, 16});
    s.ctx.refreshTextureName("a");
    s.ctx.update(0);
    CHECK(after.bounds().x == doctest::Approx(32));

    // A new density alone changes the displayed size too.
    s.names.table["a"] = ref(8, {32, 16}, {}, 2);
    s.ctx.refreshTextureName("a");
    s.ctx.update(0);
    CHECK(after.bounds().x == doctest::Approx(16));

    // Resolved at once, outside update().
    s.names.table["a"] = ref(9, {24, 24});
    s.ctx.resolveTextureName("a");
    s.ctx.update(0);
    CHECK(after.bounds().x == doctest::Approx(24));

    // Destroyed.
    const wb::TextureId id = s.ctx.createTexture({1, 1, wb::PixelFormat::RGBA8}, std::vector<std::byte>(4));
    s.names.table["a"] = ref(static_cast<std::uint32_t>(id), {40, 40});
    s.ctx.refreshTextureName("a");
    s.ctx.update(0);
    CHECK(image.texture() == id);
    s.names.table.clear();
    s.ctx.destroyTexture(id);
    s.ctx.update(0);
    CHECK(image.texture() == wb::TextureId::Invalid);
    CHECK(after.bounds().x == 0);

    // After the device is lost and comes back.
    s.names.table["a"] = ref(7);
    s.ctx.refreshTextureName("a");
    s.ctx.update(0);
    s.ctx.deviceLost();
    s.names.table["a"] = ref(11, {48, 48});
    s.ctx.resume();
    s.ctx.update(0);
    CHECK(image.texture() == wb::TextureId{11});
    CHECK(after.bounds().x == doctest::Approx(48));
}

TEST_CASE("an unknown name takes no room") {
    Scene s;
    int unresolved = 0;
    const auto conn = s.ctx.textureNameUnresolved.connect([&](std::string_view n) { unresolved += n == "nope"; });
    auto& image = s.row.add<wb::Image>("nope");
    s.ctx.update(0);
    s.ctx.update(0);
    CHECK(unresolved == 1);
    const wb::Insets pad = image.style().padding;
    CHECK(image.measure({200, 100}) == wb::Size{pad.left + pad.right, pad.top + pad.bottom});
    CHECK(s.ctx.paintWindow(s.win).commands.empty());
}

TEST_CASE("a named image outside a Context") {
    Names one, two;
    one.table["a"] = ref(7);
    two.table["a"] = ref(8, {32, 32});
    wb::Context a, b;
    a.setTextureResolver(one.resolver());
    b.setTextureResolver(two.resolver());
    wb::Window& wa = a.createWindow({.size{200, 100}});
    wb::Window& wb_ = b.createWindow({.size{200, 100}});
    auto owned = std::make_unique<wb::Image>("a");
    wb::Image& image = *owned;
    CHECK(image.texture() == wb::TextureId::Invalid);
    CHECK(image.measure({200, 100}).w == 0);

    wb::Row& ra = wa.root().add<wb::Row>();
    wb::test::adopt(ra, std::move(owned));
    a.update(0);
    CHECK(image.texture() == wb::TextureId{7});
    CHECK(image.bounds().w == doctest::Approx(16));

    wb::Row& rb = wb_.root().add<wb::Row>();
    wb::test::transfer(image, rb);
    b.update(0);
    CHECK(image.texture() == wb::TextureId{8});
    CHECK(image.bounds().w == doctest::Approx(32));

    // The first Context's changes no longer reach it.
    one.table["a"] = ref(9, {64, 64});
    a.refreshTextureNames();
    a.update(0);
    CHECK(image.texture() == wb::TextureId{8});
}

TEST_CASE("setTextureName changes and clears what is shown") {
    Scene s;
    s.names.table["a"] = ref(7);
    s.names.table["b"] = ref(8, {32, 32});
    auto& image = s.row.add<wb::Image>(wb::TextureId{5}, wb::Size{10, 10});
    auto& after = s.addAfter();
    CHECK(image.textureName().empty());
    image.setTextureName("a");
    s.ctx.update(0);
    CHECK(image.texture() == wb::TextureId{7});
    CHECK(after.bounds().x == doctest::Approx(16));
    image.setTextureName("b");
    s.ctx.update(0);
    CHECK(after.bounds().x == doctest::Approx(32));
    image.setTextureName("");
    s.ctx.update(0);
    CHECK(image.texture() == wb::TextureId::Invalid);
    CHECK(image.textureName().empty());
    CHECK(after.bounds().x == 0);
}

TEST_CASE("setTexture ends the name") {
    Scene s;
    s.names.table["a"] = ref(7);
    auto& image = s.row.add<wb::Image>("a");
    auto& after = s.addAfter();
    s.ctx.update(0);
    // The arguments a named image holds by itself still end the name.
    image.setTexture(wb::TextureId::Invalid, {});
    CHECK(image.textureName().empty());
    s.ctx.update(0);
    CHECK(after.bounds().x == 0);
    image.setTexture(wb::TextureId{5}, {10, 10});
    s.names.table["a"] = ref(8, {32, 32});
    s.ctx.refreshTextureNames();
    s.ctx.update(0);
    CHECK(image.texture() == wb::TextureId{5});
    CHECK(after.bounds().x == doctest::Approx(10));
}

TEST_CASE("a hidden named image has the new size when it is shown") {
    Scene s;
    s.names.table["a"] = ref(7);
    auto& image = s.row.add<wb::Image>("a");
    auto& after = s.addAfter();
    s.ctx.update(0);
    image.setVisible(false, wb::Transition::Immediate);
    s.ctx.update(0);
    s.names.table["a"] = ref(7, {32, 32});
    s.ctx.refreshTextureName("a");
    s.ctx.update(0);
    CHECK(after.bounds().x == 0);
    image.setVisible(true, wb::Transition::Immediate);
    s.ctx.update(0);
    CHECK(after.bounds().x == doctest::Approx(32));
}

TEST_CASE("named images can be destroyed and added by the resolver") {
    Scene s;
    wb::Image* doomed = &s.row.add<wb::Image>("a");
    auto& kept = s.row.add<wb::Image>("a");
    bool added = false;
    s.ctx.setTextureResolver([&](std::string_view name) -> std::optional<wb::TextureRef> {
        if (doomed) std::exchange(doomed, nullptr)->remove(wb::Transition::Immediate);
        if (name == "a" && !std::exchange(added, true)) s.row.add<wb::Image>("b");
        return ref(name == "a" ? 7u : 8u);
    });
    s.ctx.resolveTextureName("a");  // outside update(): the removal is immediate
    s.ctx.update(0);
    REQUIRE(s.row.children().size() == 2);
    CHECK(kept.texture() == wb::TextureId{7});
    CHECK(s.row.children()[1]->bounds().w == doctest::Approx(16));

    doomed = &kept;
    s.ctx.refreshTextureNames();
    s.ctx.update(0);  // inside update(): the removal waits
    CHECK(s.row.children().size() == 1);
    s.ctx.setTextureResolver({});
}

TEST_CASE("an image added after the names were resolved asks for another frame") {
    Scene s;
    s.names.table["late"] = ref(7);
    auto& first = s.addAfter();
    const auto conn = first.resized.connect([&](wb::Size) { s.row.add<wb::Image>("late"); });
    s.ctx.update(0);
    s.ctx.render();
    REQUIRE(s.row.children().size() == 2);
    CHECK(s.ctx.needsRedraw());
    s.ctx.update(0);
    CHECK(s.row.children()[1]->bounds().w == doctest::Approx(16));
    s.ctx.render();
    CHECK_FALSE(s.ctx.needsRedraw());
}

TEST_CASE("a hidden named image whose size changes asks for no layout") {
    for (const bool parent : {false, true}) {
        CAPTURE(parent);
        Scene s;
        s.names.table["a"] = ref(7);
        auto& holder = s.row.add<wb::Row>();
        auto& image = holder.add<wb::Image>("a");
        auto& after = s.addAfter();
        s.ctx.update(0);
        wb::Widget& hidden = parent ? static_cast<wb::Widget&>(holder) : image;
        hidden.setVisible(false, wb::Transition::Immediate);
        s.ctx.update(0);
        s.names.table["a"] = ref(7, {32, 32});
        s.ctx.refreshTextureName("a");
        const auto measures = wb::detail::measureCalls();
        s.ctx.update(0);
        CHECK(wb::detail::measureCalls() == measures);
        hidden.setVisible(true, wb::Transition::Immediate);
        s.ctx.update(0);
        CHECK(after.bounds().x == doctest::Approx(32));
    }
}

TEST_CASE("a named image follows the name it has now, through changes, a clear and a Context") {
    Scene s;
    s.names.table["a"] = ref(7);
    s.names.table["b"] = ref(8, {20, 20});
    auto& image = s.row.add<wb::Image>("a");
    auto& after = s.addAfter();
    s.ctx.update(0);
    image.setTextureName("b");
    s.ctx.update(0);
    s.names.table["b"] = ref(8, {40, 40});
    s.ctx.refreshTextureName("b");
    s.ctx.update(0);
    CHECK(after.bounds().x == doctest::Approx(40));
    // The old name's size is nothing to it.
    s.names.table["a"] = ref(7, {64, 64});
    s.ctx.refreshTextureName("a");
    const auto measures = wb::detail::measureCalls();
    s.ctx.update(0);
    CHECK(wb::detail::measureCalls() == measures);
    image.setTextureName("");
    s.ctx.update(0);
    image.setTextureName("a");
    s.ctx.update(0);
    CHECK(after.bounds().x == doctest::Approx(64));
    s.names.table["a"] = ref(7, {10, 10});
    s.ctx.refreshTextureName("a");
    s.ctx.update(0);
    CHECK(after.bounds().x == doctest::Approx(10));
}
