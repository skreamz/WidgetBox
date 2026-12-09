#include <algorithm>
#include <cstddef>

#include <doctest/doctest.h>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/widgets.hpp"

TEST_CASE("Label measures through the font provider") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    auto& row = w.root().add<wb::Row>();
    auto& l = row.add<wb::Label>("Hello");
    ctx.update(0);
    CHECK(l.bounds().w == doctest::Approx(5 * 0.6f * 14));
}
TEST_CASE("Label paints glyphs with atlas texture in foreground color") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    auto& l = w.root().add<wb::Label>("Hi");
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    auto it = std::ranges::find_if(dl.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    REQUIRE(it != dl.commands.end());
    CHECK(it->indexCount == 2 * 6);
    CHECK(dl.vertices.front().color == l.style().foreground.packABGR());
}
TEST_CASE("Label glyphs are placed in the padded content box, vertically centered") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    w.root().add<wb::Label>("A");
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    // Label fills the window (100 tall); glyph is 16.8 tall, centered.
    float minY = 1e9f; for (auto& v : dl.vertices) minY = std::min(minY, v.pos.y);
    CHECK(minY == 42);  // 41.6 snapped
}
TEST_CASE("Panel paints an opaque background") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,200}});
    w.root().add<wb::Panel>();
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    CHECK_FALSE(dl.commands.empty());
    CHECK(std::ranges::any_of(dl.vertices, [](auto& v){ return (v.color >> 24) == 0xFF; }));
}
TEST_CASE("paint scales by dpi times user scale") {
    wb::Context ctx; ctx.setUserScale(1.5f);
    auto& w = ctx.createWindow({.size{100,100}, .dpiScale = 2.0f});
    w.root().add<wb::Panel>();
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    float maxX = 0; for (auto& v : dl.vertices) maxX = std::max(maxX, v.pos.x);
    // The panel fills the layout space (100 / 1.5), painted at 2 * 1.5: the window's 200 pixels.
    CHECK(maxX == doctest::Approx(200).epsilon(0.01));
}
TEST_CASE("hidden subtree emits nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    w.root().add<wb::Panel>().setVisible(false);
    ctx.update(0);
    CHECK(ctx.paintWindow(w).vertices.empty());
}
TEST_CASE("plain containers and transparent colors emit nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    w.root().add<wb::Row>().add<wb::Column>();
    w.root().add<wb::Canvas>();
    w.root().add<wb::Widget>();
    ctx.update(0);
    CHECK(ctx.paintWindow(w).vertices.empty());
}
TEST_CASE("zero-sized window paints nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{0,0}});
    w.root().add<wb::Panel>().add<wb::Label>("x");
    ctx.update(0);
    CHECK(ctx.paintWindow(w).vertices.empty());
}
TEST_CASE("clear background fills the window when enabled") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{50,50}});
    ctx.update(0);
    CHECK(ctx.paintWindow(w).vertices.empty());
    w.setClearBackground(true);
    CHECK_FALSE(ctx.paintWindow(w).vertices.empty());
}
TEST_CASE("clearBackground uses the root's scoped theme") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{50,50}});
    ctx.setTheme(wb::themes::dark());
    w.root().setTheme(wb::themes::light());
    w.setClearBackground(true);
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    REQUIRE_FALSE(dl.vertices.empty());
    auto light = wb::themes::light()->tokens().palette.background.packABGR();
    CHECK(dl.vertices[0].color == light);
    CHECK(light != wb::themes::dark()->tokens().palette.background.packABGR());
}
TEST_CASE("Panel lays out children as a Column inside its padding and clips them") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,200}});
    auto& p = w.root().add<wb::Panel>();
    auto& a = p.add<wb::Label>("a");
    auto& b = p.add<wb::Label>("b");
    ctx.update(0);
    auto pad = p.style().padding;
    CHECK(a.bounds().x == doctest::Approx(pad.left));
    CHECK(a.bounds().y == doctest::Approx(pad.top));
    CHECK(b.bounds().y == doctest::Approx(a.bounds().y + a.bounds().h));
}
TEST_CASE("paintWindow reuses the window's list") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    w.root().add<wb::Panel>();
    ctx.update(0);
    auto n = ctx.paintWindow(w).vertices.size();
    CHECK(ctx.paintWindow(w).vertices.size() == n);
}
TEST_CASE("setFontProvider swaps the font") {
    struct Wide : wb::FontProvider {
        wb::FontMetrics metrics(std::string_view, float, float) override { return {8, 2, 10}; }
        wb::Size measure(std::string_view, std::string_view, float, float, const wb::TextOptions&) override { return {99, 10}; }
        wb::GlyphRun shape(std::string_view, std::string_view, float, float, const wb::TextOptions&) override { return {}; }
        std::vector<wb::CaretStop> caretStops(std::string_view s, std::string_view, float, float) override {
            return {{0, 0}, {static_cast<std::uint32_t>(s.size()), 99}};
        }
    };
    wb::Context ctx; ctx.setFontProvider(std::make_unique<Wide>());
    auto& w = ctx.createWindow({.size{400,100}});
    auto& l = w.root().add<wb::Row>().add<wb::Label>("x");
    ctx.update(0);
    CHECK(l.bounds().w == doctest::Approx(99));
}
TEST_CASE("setFontProvider after layout re-lays out every window") {
    struct Wide : wb::FontProvider {
        wb::FontMetrics metrics(std::string_view, float, float) override { return {8, 2, 10}; }
        wb::Size measure(std::string_view, std::string_view, float, float, const wb::TextOptions&) override { return {99, 10}; }
        wb::GlyphRun shape(std::string_view, std::string_view, float, float, const wb::TextOptions&) override { return {}; }
        std::vector<wb::CaretStop> caretStops(std::string_view s, std::string_view, float, float) override {
            return {{0, 0}, {static_cast<std::uint32_t>(s.size()), 99}};
        }
    };
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size{400,100}});
    auto& w2 = ctx.createWindow({.size{400,100}});
    auto& a = w1.root().add<wb::Row>().add<wb::Label>("x");
    auto& b = w2.root().add<wb::Row>().add<wb::Label>("x");
    ctx.update(0);
    REQUIRE(a.bounds().w != doctest::Approx(99));
    wb::test::clearRedraw(ctx);
    ctx.setFontProvider(std::make_unique<Wide>());
    CHECK(ctx.needsRedraw());
    ctx.update(0);
    CHECK(a.bounds().w == doctest::Approx(99));
    CHECK(b.bounds().w == doctest::Approx(99));
    ctx.setFontProvider(nullptr);  // back to MonoTestFont: laid out again
    ctx.update(0);
    CHECK(a.bounds().w == doctest::Approx(0.6 * a.style().fontSize));
}

namespace {
struct Marker : wb::Widget {
    wb::Color color{1, 2, 3, 255};
    std::string_view typeName() const override { return "Marker"; }
    void paintContent(wb::Painter& p) override { if (color.a) p.fillRect(bounds(), color); }
};
struct SelfRemover : wb::Widget {
    bool target_parent = false;
    int painted = 0;
    void paintContent(wb::Painter&) override {
        ++painted;
        if (target_parent) parent()->remove(); else remove();
    }
};
struct LayoutCounter : wb::Widget {
    int measures = 0, arranges = 0;
    wb::Size measure(wb::Size) override { ++measures; return {10, 10}; }
    void arrange(wb::Rect r) override { ++arranges; Widget::arrange(r); }
};
std::shared_ptr<wb::Theme> markerTheme(bool opaque) {
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    wb::Color a = opaque ? wb::Color{255, 0, 0, 255} : wb::Color{255, 0, 0, 0};
    t->rule({"Marker"}, {.background = wb::Color{0, 255, 0, 255}, .border = a, .borderWidth = 2.f,
                         .shadow = wb::Shadow{{0, 2}, 6.f, a}});
    return t;
}
}  // namespace

TEST_CASE("paint order is shadow, background, border, content") {
    wb::Context ctx; ctx.setTheme(markerTheme(true));
    auto& w = ctx.createWindow({.size{100,100}});
    w.root().add<Marker>();
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    REQUIRE(dl.commands.size() == 2);  // the shadow, then one merged solid command
    CHECK(dl.commands[0].effect == wb::Effect::Shadow);
    CHECK(dl.commands[1].effect == wb::Effect::Solid);
    // Index order within the solid command: green background, red border, then the content.
    std::vector<std::uint32_t> seq;
    for (auto i = dl.commands[1].indexOffset; i < dl.commands[1].indexOffset + dl.commands[1].indexCount; ++i) {
        auto c = dl.vertices[dl.indices[i]].color;
        if ((c >> 24) == 0xFF && (seq.empty() || seq.back() != c)) seq.push_back(c);
    }
    std::vector<std::uint32_t> want{wb::Color{0, 255, 0, 255}.packABGR(), wb::Color{255, 0, 0, 255}.packABGR(),
                                    wb::Color{1, 2, 3, 255}.packABGR()};
    // Anti-aliased shapes interleave fringe vertices, so compare the first appearance of each color.
    std::vector<std::uint32_t> firsts;
    for (auto c : seq) if (std::ranges::find(firsts, c) == firsts.end()) firsts.push_back(c);
    CHECK(firsts == want);
}
TEST_CASE("transparent border and shadow emit nothing") {
    wb::Context ctx; ctx.setTheme(markerTheme(false));
    auto& w = ctx.createWindow({.size{100,100}});
    w.root().add<Marker>();
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    CHECK(dl.commands.size() == 1);  // background + content only
    CHECK(std::ranges::none_of(dl.commands, [](auto& c){ return c.effect == wb::Effect::Shadow; }));
    CHECK(std::ranges::none_of(dl.vertices, [](auto& v){ return (v.color & 0xFFFFFF) == 0x0000FF; }));
}
TEST_CASE("a skin paints through nineSlice with its texture") {
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t->rule({"Marker"}, {.skin = wb::NineSlice{wb::TextureId{7}, wb::Insets::all(4), {32, 32}}});
    wb::Context ctx; ctx.setTheme(t);
    auto& w = ctx.createWindow({.size{100,100}});
    auto& m = w.root().add<Marker>();
    m.color.a = 0;
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    REQUIRE(dl.commands.size() == 1);
    CHECK(dl.commands[0].texture == wb::TextureId{7});
}
TEST_CASE("Panel clips children to its bounds, children paint after the parent in order") {
    wb::Context ctx; ctx.setUserScale(2.0f);
    auto& w = ctx.createWindow({.size{300,300}});
    auto& row = w.root().add<wb::Row>();
    auto& p = row.add<wb::Panel>();
    p.layout().preferred = wb::Size{100, 100};
    p.layout().crossAlign = wb::Align::Start;
    auto& m1 = p.add<Marker>();
    auto& m2 = p.add<Marker>();
    m1.color = {10, 0, 0, 255}; m2.color = {20, 0, 0, 255};
    m1.layout().preferred = wb::Size{20, 20}; m2.layout().preferred = wb::Size{20, 20};
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    REQUIRE(dl.commands.size() == 2);
    auto firstColor = [&](const wb::DrawCmd& c) { return dl.vertices[dl.indices[c.indexOffset]].color; };
    // The Panel background comes first (unclipped), then the children, in child order.
    CHECK(firstColor(dl.commands[0]) == p.style().background.packABGR());
    auto& c1 = dl.commands[1];
    CHECK(firstColor(c1) == wb::Color{10, 0, 0, 255}.packABGR());
    CHECK(dl.vertices[dl.indices[c1.indexOffset + c1.indexCount - 1]].color ==
          wb::Color{20, 0, 0, 255}.packABGR());
    wb::Rect b = p.bounds();
    CHECK(c1.clip.x == doctest::Approx(b.x * 2));
    CHECK(c1.clip.y == doctest::Approx(b.y * 2));
    CHECK(c1.clip.w == doctest::Approx(b.w * 2));
    CHECK(c1.clip.h == doctest::Approx(b.h * 2));
}
TEST_CASE("painting does not lay out") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& c = w.root().add<wb::Row>().add<LayoutCounter>();
    ctx.update(0);
    int m = c.measures, a = c.arranges;
    ctx.paintWindow(w);
    CHECK(c.measures == m);
    CHECK(c.arranges == a);
}
TEST_CASE("a widget removing itself or its parent during paint is safe and deferred") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    w.root().add<SelfRemover>();
    auto& p = w.root().add<wb::Panel>();
    auto& child = p.add<SelfRemover>();
    child.target_parent = true;
    child.layout().preferred = wb::Size{10, 10};
    p.add<wb::Label>("sibling");
    ctx.update(0);
    ctx.paintWindow(w);
    CHECK(w.root().children().size() == 0);
}
TEST_CASE("Label measure is the border box and paints inside its padding") {
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t->rule({"Label"}, {.padding = wb::Insets{3, 5, 7, 9}});
    wb::Context ctx; ctx.setTheme(t);
    auto& w = ctx.createWindow({.size{400,100}});
    auto& l = w.root().add<wb::Row>().add<wb::Label>("AB");
    l.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(l.bounds().w == doctest::Approx(2 * 0.6f * 14 + 10));
    CHECK(l.bounds().h == doctest::Approx(1.2f * 14 + 14));
    auto& dl = ctx.paintWindow(w);
    float minX = 1e9f; for (auto& v : dl.vertices) minX = std::min(minX, v.pos.x);
    CHECK(minX == doctest::Approx(l.bounds().x + 3));
}
TEST_CASE("a state change that alters padding re-lays out") {
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t->rule({"Label"}, {.padding = wb::Insets::all(2)});
    t->rule({"Label", "", wb::WidgetState::Hovered}, {.padding = wb::Insets::all(10)});
    wb::Context ctx; ctx.setTheme(t);
    auto& w = ctx.createWindow({.size{400,100}});
    auto& l = w.root().add<wb::Row>().add<wb::Label>("A");
    ctx.update(0);
    float before = l.bounds().w;
    wb::test::setState(l, wb::WidgetState::Hovered);
    ctx.update(0);
    CHECK(l.bounds().w == doctest::Approx(before + 16));
}

TEST_CASE("an eliding Label measures and paints within its width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{50,100}});
    auto& l = w.root().add<wb::Label>("Hello world"); l.setElide(true);
    CHECK(l.measure({50, 100}).w <= 50);
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    auto it = std::ranges::find_if(dl.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    REQUIRE(it != dl.commands.end());
    CHECK(it->indexCount == 5 * 6);  // "Hell" + U+2026 (ellipsis)
}

TEST_CASE("an overflowing Label clips to its bounds, a fitting one adds no clip") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    auto& row = w.root().add<wb::Row>();
    auto& l = row.add<wb::Label>("Hello world"); l.layout().maxSize = {50, 100};
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    auto it = std::ranges::find_if(dl.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    REQUIRE(it != dl.commands.end());
    CHECK(it->clip.w == doctest::Approx(50));
    l.setText("Hi"); ctx.update(0);
    auto& dl2 = ctx.paintWindow(w);
    auto it2 = std::ranges::find_if(dl2.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    CHECK(it2->clip.w == doctest::Approx(400));
}

TEST_CASE("wrap paints multiple lines and wins over elide") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{50,100}});
    auto& l = w.root().add<wb::Label>("aaa bbb ccc"); l.setWrap(true); l.setElide(true);
    CHECK(l.measure({50, 100}).h == doctest::Approx(50.4));  // three lines, not elided
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    auto it = std::ranges::find_if(dl.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    REQUIRE(it != dl.commands.end());
    CHECK(it->indexCount == 9 * 6);  // all nine letters, no ellipsis
    float y0 = dl.vertices[dl.indices[it->indexOffset]].pos.y, y1 = y0;
    for (unsigned i = 0; i < it->indexCount; ++i) y1 = std::max(y1, dl.vertices[dl.indices[it->indexOffset + i]].pos.y);
    CHECK(y1 - y0 > 10);
}

TEST_CASE("setWrap and setElide invalidate layout") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{50,100}});
    auto& row = w.root().add<wb::Row>();
    auto& l = row.add<wb::Label>("aaa bbb ccc");
    l.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(l.bounds().h == doctest::Approx(16.8));
    l.setWrap(true); ctx.update(0);
    CHECK(l.bounds().h == doctest::Approx(50.4));
    l.setWrap(false); ctx.update(0);
    CHECK(l.bounds().h == doctest::Approx(16.8));
    l.setElide(true); ctx.update(0);
    CHECK(l.elide());
    CHECK(l.bounds().w <= 50 + 1e-3f);
    auto& dl = ctx.paintWindow(w);
    auto it = std::ranges::find_if(dl.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    REQUIRE(it != dl.commands.end());
    CHECK(it->indexCount > 0);
    CHECK(it->indexCount < 9 * 6);  // elided: fewer glyphs than the nine letters
}

TEST_CASE("vertical overflow pushes a clip") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    auto& row = w.root().add<wb::Row>();
    auto& l = row.add<wb::Label>("Hello"); l.layout().maxSize = {400, 10};
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    auto it = std::ranges::find_if(dl.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    REQUIRE(it != dl.commands.end());
    CHECK(it->clip.h == doctest::Approx(10));
}

TEST_CASE("elide shapes an elided non-empty run") {
    wb::Context ctx; ctx.createWindow({.size{50,100}});
    wb::GlyphRun r = ctx.fonts().shape("Hello world", "Inter", 14, 1.f, {.maxWidth = 50, .wrap = false, .elide = true});
    CHECK(r.elided);
    CHECK_FALSE(r.dst.empty());
    CHECK(r.size.w <= 50 + 1e-3f);
}

namespace {
// Vertices drawn in `ring`'s RGB (the anti-aliasing fringe keeps the RGB), as an outer extent.
struct RingExtent { int count = 0; float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; };
RingExtent ringExtentOf(const wb::DrawList& dl, wb::Color ring) {
    RingExtent e;
    for (auto& v : dl.vertices) {
        if ((v.color & 0xFFFFFF) != (ring.packABGR() & 0xFFFFFF)) continue;
        ++e.count;
        e.x0 = std::min(e.x0, v.pos.x); e.y0 = std::min(e.y0, v.pos.y);
        e.x1 = std::max(e.x1, v.pos.x); e.y1 = std::max(e.y1, v.pos.y);
    }
    return e;
}
void tabTo(wb::Context& ctx, wb::Window& w) {
    ctx.queueEvent(w.id(), wb::KeyEvent{wb::Key::Tab, true, false, {}});
    ctx.update(1.0);
}
}  // namespace

TEST_CASE("the focus ring comes from the style") {
    constexpr wb::Color red{255, 0, 0, 255};
    constexpr float scale = 2.0f;
    {   // Default: 2 units outside the bounds on each side, as before.
        wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}, .dpiScale = scale});
        auto& b = w.root().add<wb::Button>("x"); ctx.update(0);
        tabTo(ctx, w);
        REQUIRE(b.hasFocus());
        REQUIRE(w.focusVisible());
        CHECK(b.style().focusRing == wb::FocusRing{ctx.theme().tokens().palette.focusRing, 2, 0});
        auto e = ringExtentOf(ctx.paintWindow(w), ctx.theme().tokens().palette.focusRing);
        wb::Rect r = b.bounds();
        REQUIRE(e.count > 0);
        // Plus at most the 0.5 px anti-aliasing fringe.
        CHECK(e.x0 <= (r.x - 2) * scale); CHECK(e.x0 >= (r.x - 2) * scale - 0.5f);
        CHECK(e.y0 <= (r.y - 2) * scale); CHECK(e.y0 >= (r.y - 2) * scale - 0.5f);
        CHECK(e.x1 >= (r.x + r.w + 2) * scale); CHECK(e.x1 <= (r.x + r.w + 2) * scale + 0.5f);
        CHECK(e.y1 >= (r.y + r.h + 2) * scale); CHECK(e.y1 <= (r.y + r.h + 2) * scale + 0.5f);
    }
    {   // width 3, offset 1: the outer edge is 4 units out.
        wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}, .dpiScale = scale});
        auto t = wb::themes::fromTokens(wb::themes::darkTokens());
        t->rule({"Button"}, {.focusRing = wb::FocusRing{red, 3, 1}});
        ctx.setTheme(t);
        auto& b = w.root().add<wb::Button>("x"); ctx.update(0);
        auto& unfocused = ctx.paintWindow(w);
        CHECK(ringExtentOf(unfocused, red).count == 0);
        tabTo(ctx, w);
        REQUIRE(b.hasFocus());
        auto e = ringExtentOf(ctx.paintWindow(w), red);
        wb::Rect r = b.bounds();
        REQUIRE(e.count > 0);
        // The outermost vertex is the transparent fringe, kFringe (0.5 px) past the stroke's edge.
        CHECK(e.x1 == doctest::Approx((r.x + r.w + 4) * scale + 0.5f));
        CHECK(e.x0 == doctest::Approx((r.x - 4) * scale - 0.5f));
    }
    {   // A transparent ring emits nothing.
        wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}, .dpiScale = scale});
        auto t = wb::themes::fromTokens(wb::themes::darkTokens());
        t->rule({"Button"}, {.focusRing = wb::FocusRing{}});
        ctx.setTheme(t);
        auto& b = w.root().add<wb::Button>("x"); ctx.update(0);
        auto before = ctx.paintWindow(w).vertices.size();
        tabTo(ctx, w);
        REQUIRE(b.hasFocus());
        REQUIRE(w.focusVisible());
        CHECK(ctx.paintWindow(w).vertices.size() == before);
    }
}

namespace {
// A widget placed by a Canvas at (x, y) with a fixed size.
template <class T, class... A>
T& placeAt(wb::Window& w, float x, float y, wb::Size size, A&&... args) {
    auto& t = w.root().add<wb::Canvas>().add<T>(std::forward<A>(args)...);
    t.layout().offsets = {x, y, 0, 0};
    t.layout().preferred = size;
    return t;
}
// Panels cast an upward shadow; Buttons cast none, so only their focus ring overflows.
std::shared_ptr<wb::Theme> inkTheme() {
    auto t = wb::themes::fromTokens(wb::themes::darkTokens());
    t->rule({"Panel"}, {.shadow = wb::Shadow{{0, -8}, 4.f, wb::Color{0, 0, 0, 128}}});
    t->rule({"Button"}, {.clearShadow = true});
    return t;
}
std::ptrdiff_t shadowCount(const wb::DrawList& dl) {
    return std::ranges::count_if(dl.commands, [](auto& c) { return c.effect == wb::Effect::Shadow; });
}
}  // namespace

TEST_CASE("a shadow reaching into the clip is painted though the bounds are outside") {
    wb::Context ctx; ctx.setTheme(inkTheme());
    auto& w = ctx.createWindow({.size{100, 100}});
    auto& p = placeAt<wb::Panel>(w, 10, 100 + 2, {50, 20});
    ctx.update(0);
    REQUIRE(p.bounds().y == 102);
    REQUIRE(p.style().shadow);
    // The shadow quad starts at 102 - 8 - 1.5 * 4 = 88.
    CHECK(shadowCount(ctx.paintWindow(w)) == 1);
}

TEST_CASE("a focus ring reaching into the clip is painted") {
    wb::Context ctx; ctx.setTheme(inkTheme());
    auto& w = ctx.createWindow({.size{100, 100}});
    auto& b = placeAt<wb::Button>(w, 10, 100 + 1, {50, 20}, "x");
    ctx.update(0);
    REQUIRE_FALSE(b.style().shadow);
    tabTo(ctx, w);
    REQUIRE(b.hasFocus());
    REQUIRE(w.focusVisible());
    // The default ring is 2 wide and starts at the bounds: its top edge is at 99.
    auto e = ringExtentOf(ctx.paintWindow(w), ctx.theme().tokens().palette.focusRing);
    CHECK(e.count > 0);
    CHECK(e.y0 <= 99); CHECK(e.y0 >= 99 - 0.5f);
}

TEST_CASE("ink outside the clip is still culled") {
    wb::Context ctx; ctx.setTheme(inkTheme());
    auto& w = ctx.createWindow({.size{100, 100}});
    placeAt<wb::Panel>(w, 10, 100 + 15, {50, 20});  // shadow quad from 115 - 8 - 6 = 101
    auto& b = placeAt<wb::Button>(w, 10, 100 + 3, {50, 20}, "x");  // ring from 101
    ctx.update(0);
    tabTo(ctx, w);
    REQUIRE(b.hasFocus());
    REQUIRE(w.focusVisible());
    CHECK(ctx.paintWindow(w).commands.empty());
}
