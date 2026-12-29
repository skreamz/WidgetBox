#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

constexpr wb::TextureId kGlyphAtlas{1};
constexpr wb::TextureId kPhoto{77};

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, p});
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, p});
    c.update(0);
}

// A fixed-size widget that records the pointer actions it receives.
struct Probe : wb::Widget {
    wb::Size size;
    std::vector<wb::PointerAction> got;
    explicit Probe(wb::Size s = {16, 16}) : size(s) {}
    wb::Size measure(wb::Size) override { return size; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* p = std::get_if<wb::PointerEvent>(&e)) got.push_back(p->action);
        return false;
    }
};

int glyphCount(const wb::DrawList& dl) {
    int n = 0;
    for (auto& c : dl.commands)
        if (c.texture == kGlyphAtlas) n += static_cast<int>(c.indexCount / 6);
    return n;
}

float firstGlyphX(const wb::DrawList& dl) {
    float x = 1e9f;
    for (auto& c : dl.commands)
        if (c.texture == kGlyphAtlas)
            for (unsigned i = 0; i < c.indexCount; ++i)
                x = std::min(x, dl.vertices[dl.indices[c.indexOffset + i]].pos.x);
    return x;
}

// The glyph quads grouped into rows by their top y (rounded to 0.5), top to bottom: each row's
// (minX, maxX).
std::vector<std::pair<float, float>> glyphRows(const wb::DrawList& dl) {
    std::vector<std::pair<float, std::pair<float, float>>> rows;  // (top, (minX, maxX))
    for (auto& c : dl.commands) {
        if (c.texture != kGlyphAtlas) continue;
        for (unsigned q = 0; q + 6 <= c.indexCount; q += 6) {
            float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f;
            for (unsigned i = q; i < q + 6; ++i) {
                const wb::Vertex& v = dl.vertices[dl.indices[c.indexOffset + i]];
                x0 = std::min(x0, v.pos.x); x1 = std::max(x1, v.pos.x); y0 = std::min(y0, v.pos.y);
            }
            const float top = std::round(y0 * 2.f) / 2.f;
            auto it = std::find_if(rows.begin(), rows.end(), [&](const auto& r) { return r.first == top; });
            if (it == rows.end()) rows.push_back({top, {x0, x1}});
            else it->second = {std::min(it->second.first, x0), std::max(it->second.second, x1)};
        }
    }
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::pair<float, float>> out;
    for (auto& r : rows) out.push_back(r.second);
    return out;
}

// The destination and uv rects of the single quad drawn with `tex`.
struct Quad { wb::Rect dst, uv; std::uint32_t color = 0; bool found = false; };
Quad quadOf(const wb::DrawList& dl, wb::TextureId tex) {
    Quad q;
    for (auto& c : dl.commands) {
        if (c.texture != tex || c.indexCount == 0) continue;
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
        for (unsigned i = 0; i < c.indexCount; ++i) {
            const wb::Vertex& v = dl.vertices[dl.indices[c.indexOffset + i]];
            x0 = std::min(x0, v.pos.x); y0 = std::min(y0, v.pos.y);
            x1 = std::max(x1, v.pos.x); y1 = std::max(y1, v.pos.y);
            u0 = std::min(u0, v.uv.x); v0 = std::min(v0, v.uv.y);
            u1 = std::max(u1, v.uv.x); v1 = std::max(v1, v.uv.y);
            q.color = v.color;
        }
        q.dst = {x0, y0, x1 - x0, y1 - y0};
        q.uv = {u0, v0, u1 - u0, v1 - v0};
        q.found = true;
    }
    return q;
}

float right(wb::Rect r) { return r.x + r.w; }

void checkRect(wb::Rect a, wb::Rect b) {
    CHECK(a.x == doctest::Approx(b.x));
    CHECK(a.y == doctest::Approx(b.y));
    CHECK(a.w == doctest::Approx(b.w));
    CHECK(a.h == doctest::Approx(b.h));
}

}  // namespace

// ---- Button ----

TEST_CASE("a Button has no children until the user adds some, and removing them is safe") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<wb::Button>("Hello");
    CHECK(b.children().empty());
    ctx.update(0);
    const int before = glyphCount(ctx.paintWindow(w));
    CHECK(before == 5);
    auto& icon = b.add<Probe>(wb::Size{16, 16});
    ctx.update(0);
    icon.remove();
    ctx.update(0);
    CHECK(b.children().empty());
    CHECK(glyphCount(ctx.paintWindow(w)) == before);
}

TEST_CASE("Button lays out added children before its text") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<wb::Button>("Hi");
    b.layout().crossAlign = wb::Align::Start;
    auto& icon = b.add<Probe>(wb::Size{16, 16});
    auto& icon2 = b.add<Probe>(wb::Size{10, 20});
    ctx.update(0);
    REQUIRE(b.style().padding.left == 12);
    // Width: 16 + 6 + 10 + 6 + text + padding. Height: max(20, 16.8) + 12.
    CHECK(b.bounds().w == doctest::Approx(16 + 6 + 10 + 6 + 2 * 0.6f * 14 + 24));
    CHECK(b.bounds().h == doctest::Approx(20 + 12));
    CHECK(icon.bounds().x == doctest::Approx(b.bounds().x + 12));
    CHECK(icon.bounds().w == doctest::Approx(16));
    CHECK(icon.bounds().h == doctest::Approx(16));
    // Vertically centred in the content box.
    CHECK(icon.bounds().y == doctest::Approx(b.bounds().y + 6 + (20 - 16) / 2.f));
    CHECK(icon2.bounds().x == doctest::Approx(right(icon.bounds()) + 6));
    CHECK(icon2.bounds().y == doctest::Approx(b.bounds().y + 6));
    CHECK_FALSE(icon.hitTestVisible());
    CHECK_FALSE(icon2.hitTestVisible());
    // The text starts exactly one gap after the last icon (whole pixels at scale 1).
    CHECK(firstGlyphX(ctx.paintWindow(w)) == doctest::Approx(right(icon2.bounds()) + 6));
}

TEST_CASE("a Button with empty text and two icons has no trailing gap and draws no glyph") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<wb::Button>("");
    b.layout().crossAlign = wb::Align::Start;
    auto& icon = b.add<Probe>(wb::Size{16, 16});
    auto& icon2 = b.add<Probe>(wb::Size{10, 20});
    ctx.update(0);
    CHECK(b.bounds().w == doctest::Approx(16 + 6 + 10 + 24));
    CHECK(b.bounds().h == doctest::Approx(20 + 12));
    CHECK(icon.bounds().x == doctest::Approx(b.bounds().x + 12));
    CHECK(right(icon2.bounds()) == doctest::Approx(right(b.bounds()) - 12));
    CHECK(glyphCount(ctx.paintWindow(w)) == 0);
}

TEST_CASE("clicking a Button's icon clicks the Button") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<wb::Button>("Hi");
    auto& icon = b.add<Probe>(wb::Size{16, 16});
    int n = 0;
    b.onClick([&] { ++n; });
    ctx.update(0);
    click(ctx, w, icon.bounds().center());
    CHECK(icon.got.empty());
    CHECK(n == 1);
}

TEST_CASE("Button makes its icons non-hit-testable again on each arrange") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<wb::Button>("Hi");
    auto& icon = b.add<Probe>(wb::Size{16, 16});
    ctx.update(0);
    CHECK_FALSE(icon.hitTestVisible());
    // A user who re-enables hit-testing on an icon gets it back on the next arrange.
    icon.setHitTestVisible(true);
    b.invalidateLayout();
    ctx.update(0);
    CHECK_FALSE(icon.hitTestVisible());
}

TEST_CASE("Button text is drawn in its content box and setText re-lays out") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<wb::Button>("Hi");
    ctx.update(0);
    CHECK(glyphCount(ctx.paintWindow(w)) == 2);
    const float before = b.bounds().w;
    b.setText("Hello");
    ctx.update(0);
    CHECK(b.bounds().w == doctest::Approx(before + 3 * 0.6f * 14));
    CHECK(glyphCount(ctx.paintWindow(w)) == 5);
    CHECK(firstGlyphX(ctx.paintWindow(w)) == doctest::Approx(b.bounds().x + 12));
}

// ---- Spacer ----

TEST_CASE("Spacer with no size stretches in a Row") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<Probe>(wb::Size{50, 10});
    auto& s = row.add<wb::Spacer>();
    auto& b = row.add<Probe>(wb::Size{30, 10});
    ctx.update(0);
    CHECK(s.typeName() == "Spacer");
    CHECK_FALSE(s.hitTestVisible());
    CHECK(s.layout().stretch == 1);
    CHECK(s.measure({400, 100}).w == 0);
    CHECK(s.measure({400, 100}).h == 0);
    CHECK(a.bounds().x == 0);
    CHECK(s.bounds().w == doctest::Approx(320));
    CHECK(right(b.bounds()) == doctest::Approx(400));
}

TEST_CASE("Spacer with no size stretches in a Column") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 300}});
    auto& col = w.root().add<wb::Column>();
    auto& a = col.add<Probe>(wb::Size{10, 50});
    auto& s = col.add<wb::Spacer>();
    auto& b = col.add<Probe>(wb::Size{10, 30});
    ctx.update(0);
    CHECK(a.bounds().y == 0);
    CHECK(s.bounds().y == doctest::Approx(50));
    CHECK(s.bounds().h == doctest::Approx(220));
    CHECK(b.bounds().y == doctest::Approx(270));
    CHECK(b.bounds().y + b.bounds().h == doctest::Approx(300));
}

TEST_CASE("Spacer(8) measures 8 by 8") {
    wb::Spacer s(8);
    CHECK(s.measure({400, 100}).w == 8);
    CHECK(s.measure({400, 100}).h == 8);
    CHECK(s.layout().stretch == 0);
    CHECK_FALSE(s.hitTestVisible());
}

// ---- Separator ----

TEST_CASE("Separator paints a border-coloured line one unit thick across its width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200, 100}});
    auto& col = w.root().add<wb::Column>();
    auto& sep = col.add<wb::Separator>();
    ctx.update(0);
    CHECK(sep.typeName() == "Separator");
    CHECK(sep.role() == wb::Role::Separator);
    CHECK_FALSE(sep.hitTestVisible());
    CHECK(sep.style().borderWidth == 1);
    CHECK(sep.style().border.packABGR() == ctx.theme().tokens().palette.border.packABGR());
    CHECK(sep.bounds().w == doctest::Approx(200));
    CHECK(sep.bounds().h == doctest::Approx(1));
    auto& dl = ctx.paintWindow(w);
    const std::uint32_t c = sep.style().border.packABGR();
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    int n = 0;
    for (auto& v : dl.vertices) {
        if (v.color != c) continue;
        ++n;
        x0 = std::min(x0, v.pos.x); y0 = std::min(y0, v.pos.y);
        x1 = std::max(x1, v.pos.x); y1 = std::max(y1, v.pos.y);
    }
    REQUIRE(n > 0);
    CHECK(n == static_cast<int>(dl.vertices.size()));  // nothing but the line
    CHECK(x0 == doctest::Approx(0));
    CHECK(x1 == doctest::Approx(200));
    CHECK(y1 - y0 == doctest::Approx(1));
}

TEST_CASE("a vertical Separator measures its thickness by 0") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200, 100}});
    auto& sep = w.root().add<wb::Row>().add<wb::Separator>(wb::Orientation::Vertical);
    ctx.update(0);
    CHECK(sep.measure({200, 100}).w == 1);
    CHECK(sep.measure({200, 100}).h == 0);
    CHECK(sep.bounds().w == doctest::Approx(1));
    CHECK(sep.bounds().h == doctest::Approx(100));
}

// ---- Image ----

TEST_CASE("Image Contain letterboxes and centres") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}});
    auto& img = w.root().add<wb::Image>(kPhoto, wb::Size{100, 50});
    ctx.update(0);
    CHECK(img.typeName() == "Image");
    CHECK(img.role() == wb::Role::Image);
    CHECK(img.measure({100, 100}).w == 100);
    CHECK(img.measure({100, 100}).h == 50);
    Quad q = quadOf(ctx.paintWindow(w), kPhoto);
    REQUIRE(q.found);
    checkRect(q.dst, {0, 25, 100, 50});
    checkRect(q.uv, {0, 0, 1, 1});
    CHECK(q.color == wb::Color(255, 255, 255, 255).packABGR());
    img.setTint({255, 0, 0, 128});
    ctx.update(0);
    CHECK(quadOf(ctx.paintWindow(w), kPhoto).color == wb::Color(255, 0, 0, 128).packABGR());
}

TEST_CASE("Image Cover crops the uv") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}});
    auto& img = w.root().add<wb::Image>(kPhoto, wb::Size{100, 50});
    img.setFit(wb::ImageFit::Cover);
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    Quad q = quadOf(dl, kPhoto);
    REQUIRE(q.found);
    checkRect(q.dst, {0, 0, 100, 100});
    checkRect(q.uv, {0.25f, 0, 0.5f, 1});
    // A crop, never a clip: the quad is the only command and keeps the window's clip.
    for (auto& c : dl.commands)
        if (c.texture == kPhoto) CHECK(c.clip.w == doctest::Approx(100));
}

TEST_CASE("Image Natural (CSS none) keeps the natural size, cropping the uv when larger") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{60, 100}});
    // A sub-rect uv is cropped within itself.
    auto& img = w.root().add<wb::Image>(kPhoto, wb::Size{100, 50}, wb::Rect{0, 0, 0.5f, 1});
    img.setFit(wb::ImageFit::Natural);
    ctx.update(0);
    Quad q = quadOf(ctx.paintWindow(w), kPhoto);
    REQUIRE(q.found);
    checkRect(q.dst, {0, 25, 60, 50});
    checkRect(q.uv, {0.1f, 0, 0.3f, 1});
    img.setTexture(kPhoto, wb::Size{20, 10});
    ctx.update(0);
    q = quadOf(ctx.paintWindow(w), kPhoto);
    checkRect(q.dst, {20, 45, 20, 10});
    checkRect(q.uv, {0, 0, 1, 1});
}

TEST_CASE("Image Fill stretches") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}});
    auto& img = w.root().add<wb::Image>(kPhoto, wb::Size{100, 50});
    img.setFit(wb::ImageFit::Fill);
    ctx.update(0);
    Quad q = quadOf(ctx.paintWindow(w), kPhoto);
    REQUIRE(q.found);
    checkRect(q.dst, {0, 0, 100, 100});
    checkRect(q.uv, {0, 0, 1, 1});
}

// ---- Panel.frame ----

TEST_CASE("Panel.frame has a border and no background") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}});
    auto& p = w.root().add<wb::Panel>();
    p.setTag("frame");
    ctx.update(0);
    const auto& k = ctx.theme().tokens();
    CHECK(p.style().background.a == 0);
    CHECK(p.style().border.packABGR() == k.palette.border.packABGR());
    CHECK(p.style().borderWidth == k.borderWidth);
}

TEST_CASE("an Image with no texture or a fully transparent tint draws nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200, 200}});
    auto& col = w.root().add<wb::Column>();
    auto& none = col.add<wb::Image>(wb::TextureId::Invalid, wb::Size{20, 20});
    auto& clear = col.add<wb::Image>(kPhoto, wb::Size{20, 20});
    clear.setTint({255, 255, 255, 0});
    ctx.update(0);
    CHECK(none.bounds().h == doctest::Approx(20));  // it still takes its space
    const wb::DrawList& dl = ctx.paintWindow(w);
    CHECK_FALSE(quadOf(dl, kPhoto).found);
    for (auto& c : dl.commands) CHECK_FALSE((c.effect == wb::Effect::Textured && c.texture == wb::TextureId::Invalid));
    clear.setTint({255, 255, 255, 255});
    ctx.update(0);
    CHECK(quadOf(ctx.paintWindow(w), kPhoto).found);
}

// ---- Label text alignment ----

namespace {
// A Label of fixed width `width` at the top left of a Column, not stretched across it.
struct AlignedLabel {
    wb::Context ctx;
    wb::Window& w;
    wb::Label& l;
    AlignedLabel(std::string text, float width)
        : w(ctx.createWindow({.size{400, 300}})), l(w.root().add<wb::Column>().add<wb::Label>(std::move(text))) {
        l.layout().crossAlign = wb::Align::Start;
        l.layout().preferred.w = width;
    }
    wb::Rect content() const { return l.bounds().inset(l.style().padding); }
    std::vector<std::pair<float, float>> rows() {
        ctx.update(0);
        return glyphRows(ctx.paintWindow(w));
    }
};
}  // namespace

TEST_CASE("Label textAlign defaults to Start") {
    wb::Label l("Hi");
    CHECK(l.textAlign() == wb::Align::Start);
    l.setTextAlign(wb::Align::Fill);
    CHECK(l.textAlign() == wb::Align::Fill);  // stored as set
}

TEST_CASE("a centred label centres its line") {
    AlignedLabel f("Hi", 200);
    f.l.setTextAlign(wb::Align::Center);
    const auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    const wb::Rect c = f.content();
    REQUIRE(c.w > 100);
    CHECK(std::abs((rows[0].first + rows[0].second) / 2.f - (c.x + c.w / 2.f)) <= 1.f);
}

TEST_CASE("an End label ends at the content's right edge") {
    AlignedLabel f("Hi", 200);
    f.l.setTextAlign(wb::Align::End);
    const auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    const wb::Rect c = f.content();
    CHECK(std::abs(rows[0].second - (c.x + c.w)) <= 1.f);
}

TEST_CASE("Fill draws a label like Start") {
    AlignedLabel f("Hi", 200);
    const auto start = f.rows();
    f.l.setTextAlign(wb::Align::Fill);
    const auto fill = f.rows();
    REQUIRE(start.size() == 1);
    REQUIRE(fill.size() == 1);
    CHECK(fill[0].first == doctest::Approx(start[0].first));
    CHECK(start[0].first == doctest::Approx(f.content().x));
}

TEST_CASE("wrapped Center aligns each line") {
    AlignedLabel f("one two three four five six seven", 120);
    f.l.setWrap(true);
    f.l.setTextAlign(wb::Align::Center);
    const auto rows = f.rows();
    REQUIRE(rows.size() >= 2);
    const wb::Rect c = f.content();
    bool widthsDiffer = false;
    for (auto& r : rows) {
        CHECK(std::abs((r.first + r.second) / 2.f - (c.x + c.w / 2.f)) <= 1.f);
        if (std::abs((r.second - r.first) - (rows[0].second - rows[0].first)) > 1.f) widthsDiffer = true;
    }
    CHECK(widthsDiffer);  // so each line was aligned on its own, not the run as a whole
}

TEST_CASE("wrapped End alignment ignores trailing spaces") {
    AlignedLabel f("one two three four five six seven", 120);
    f.l.setWrap(true);
    f.l.setTextAlign(wb::Align::End);
    const auto rows = f.rows();
    REQUIRE(rows.size() >= 2);
    const wb::Rect c = f.content();
    for (auto& r : rows) CHECK(std::abs(r.second - (c.x + c.w)) <= 1.f);
}

TEST_CASE("an elided label is aligned like any line") {
    AlignedLabel f("a label far wider than eighty units", 80);
    f.l.setElide(true);
    f.l.setTextAlign(wb::Align::Center);
    auto rows = f.rows();
    const wb::Rect c = f.content();
    REQUIRE(rows.size() == 1);
    CHECK(std::abs((rows[0].first + rows[0].second) / 2.f - (c.x + c.w / 2.f)) <= 1.f);
    CHECK(rows[0].first >= c.x - 0.5f);
    CHECK(rows[0].second <= c.x + c.w + 0.5f);
    f.l.setTextAlign(wb::Align::End);
    rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(std::abs(rows[0].second - (c.x + c.w)) <= 1.f);
    CHECK(rows[0].first >= c.x - 0.5f);
    CHECK(rows[0].second <= c.x + c.w + 0.5f);
}

TEST_CASE("centred label follows a width change") {
    AlignedLabel f("Hi", 200);
    f.l.setTextAlign(wb::Align::Center);
    auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    f.l.layout().preferred.w = 300;
    rows = f.rows();
    REQUIRE(rows.size() == 1);
    const wb::Rect c = f.content();
    REQUIRE(f.l.bounds().w == doctest::Approx(300));
    CHECK(std::abs((rows[0].first + rows[0].second) / 2.f - (c.x + c.w / 2.f)) <= 1.f);
}

TEST_CASE("alignment does not change the measured size") {
    AlignedLabel f("one two three four five six seven", 120);
    f.l.setWrap(true);
    f.ctx.update(0);
    const wb::Size start = f.l.measure({120, 1000});
    for (wb::Align a : {wb::Align::Center, wb::Align::End}) {
        f.l.setTextAlign(a);
        const wb::Size s = f.l.measure({120, 1000});
        CHECK(s.w == doctest::Approx(start.w));
        CHECK(s.h == doctest::Approx(start.h));
    }
}

// gcc -O3 speculatively devirtualizes the plain Labels' measure in this file into the override
// below and reports a bogus -Warray-bounds on its field; noinline keeps it out (GCC only: MSVC
// rejects the attribute under /WX).
#if defined(__GNUC__) && !defined(__clang__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

TEST_CASE("Label::setText with the same text neither relayouts nor repaints") {
    struct CountingLabel : wb::Label {
        int measures = 0;
        using wb::Label::Label;
        WB_TEST_NOINLINE wb::Size measure(wb::Size available) override {
            ++measures;
            return wb::Label::measure(available);
        }
    };
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& l = w.root().add<wb::Row>().add<CountingLabel>("Hi");
    ctx.update(0);
    const int before = l.measures;
    REQUIRE(before > 0);
    wb::test::clearRedraw(ctx);
    l.setText("Hi");
    CHECK_FALSE(ctx.needsRedraw());
    ctx.update(0);
    CHECK(l.measures == before);
    l.setText("Hello");  // a new text still relayouts and repaints
    CHECK(ctx.needsRedraw());
    ctx.update(0);
    CHECK(l.measures > before);
}

TEST_CASE("Button::setText with the same text neither relayouts nor repaints") {
    struct CountingButton : wb::Button {
        int measures = 0;
        using wb::Button::Button;
        wb::Size measure(wb::Size available) override { ++measures; return wb::Button::measure(available); }
    };
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<CountingButton>("Hi");
    ctx.update(0);
    const int before = b.measures;
    REQUIRE(before > 0);
    wb::test::clearRedraw(ctx);
    b.setText("Hi");
    CHECK_FALSE(ctx.needsRedraw());
    ctx.update(0);
    CHECK(b.measures == before);
    b.setText("Hello");
    CHECK(ctx.needsRedraw());
    ctx.update(0);
    CHECK(b.measures > before);
}

TEST_CASE("Image::setTexture relayouts only for a new size and does nothing when unchanged") {
    struct CountingImage : wb::Image {
        int measures = 0;
        using wb::Image::Image;
        WB_TEST_NOINLINE wb::Size measure(wb::Size available) override {
            ++measures;
            return wb::Image::measure(available);
        }
    };
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& img = w.root().add<wb::Row>().add<CountingImage>(kPhoto, wb::Size{40, 30}, wb::Rect{0, 0, 0.5f, 0.5f});
    ctx.update(0);
    const int before = img.measures;
    REQUIRE(before > 0);
    wb::test::clearRedraw(ctx);
    img.setTexture(kPhoto, {40, 30}, {0, 0, 0.5f, 0.5f});  // all the same
    CHECK_FALSE(ctx.needsRedraw());
    ctx.update(0);
    CHECK(img.measures == before);
    img.setTexture(kPhoto, {40, 30}, {0.5f, 0, 0.5f, 0.5f});  // another region, the same size
    CHECK(ctx.needsRedraw());
    ctx.update(0);
    CHECK(img.measures == before);
    CHECK(quadOf(ctx.paintWindow(w), kPhoto).uv.x == doctest::Approx(0.5f));
    img.setTexture(kPhoto, {50, 30}, {0.5f, 0, 0.5f, 0.5f});  // a new size relayouts
    ctx.update(0);
    CHECK(img.measures > before);
    CHECK(img.bounds().w == doctest::Approx(50));
}

TEST_CASE("Image::setTint with the same colour does not repaint") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& img = w.root().add<wb::Row>().add<wb::Image>(kPhoto, wb::Size{40, 30});
    img.setTint({255, 0, 0, 255});
    ctx.update(0);
    wb::test::clearRedraw(ctx);
    img.setTint({255, 0, 0, 255});
    CHECK_FALSE(ctx.needsRedraw());
    img.setTint({0, 255, 0, 255});
    CHECK(ctx.needsRedraw());
}

TEST_CASE("Label::setReserveText measures as wide as the wider of the text and the sample") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{400, 100}});
    auto& col = w.root().add<wb::Column>();
    auto& l = col.add<wb::Label>("1:05");
    auto& sample = col.add<wb::Label>("00:00:00");
    l.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    const wb::Size inf{std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity()};
    const wb::Size plain = l.measure(inf);
    const wb::Size wide = sample.measure(inf);
    REQUIRE(wide.w > plain.w);
    CHECK(l.reserveText().empty());
    CHECK(&l.setReserveText("00:00:00") == &l);
    CHECK(l.reserveText() == "00:00:00");
    CHECK(l.measure(inf).w == doctest::Approx(wide.w));
    CHECK(l.measure(inf).h == doctest::Approx(plain.h));  // the height is the text's
    ctx.update(0);
    CHECK(l.bounds().w == doctest::Approx(wide.w));  // relaid out
    l.setText("100:00:00:00");  // a longer text wins
    sample.setText("100:00:00:00");
    CHECK(l.measure(inf).w == doctest::Approx(sample.measure(inf).w));
    CHECK(l.measure(inf).w > wide.w);
    l.setText("1:05");
    l.setReserveText("");  // clears it
    CHECK(l.measure(inf).w == doctest::Approx(plain.w));
}
