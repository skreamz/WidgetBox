// The containers and the splitter in a right-to-left layout: Row, Column, Grid, FlowGrid, WrapRow, Panel, Canvas
// and Splitter. Random trees are compared with the left-to-right layout; the other cases have literal
// numbers. tests/core/test_mirror.cpp has a scenario for each of them too.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "layout_detail.hpp"
#include "shape_raster.hpp"
#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using wb::Align;
using wb::LayoutDirection;
using wb::MainAlign;
using wb::PointerAction;
using wb::Rect;
using wb::Size;
using wb::Vec2;
using wb::test::CountingLeaf;
using Cursor = wb::PlatformBackend::Cursor;
constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

// Wraps as a text does: narrower than `size`, it is higher; never narrower than `word`.
struct Wrapping : wb::Widget {
    Size size{40, 10};
    float word = 10;
    WB_TEST_NOINLINE Size measure(Size available) override {
        if (!(available.w < size.w)) return size;
        const float w = std::max(available.w, word);
        return {w, size.h * std::ceil(size.w / w)};
    }
};

// --- random trees ---

enum class Kind { Leaf, Row, Column, Panel, Grid, Flow, Wrap };

struct Node {
    Kind kind = Kind::Leaf;
    bool visible = true;
    wb::LayoutParams layout;
    std::optional<LayoutDirection> direction;
    Size size;  // a leaf's
    float spacing = 0;
    wb::Insets padding;
    MainAlign mainAlign = MainAlign::Start;
    std::vector<float> columns, rows;  // Grid
    float minColumn = 0;               // FlowGrid
    bool stretchColumns = true;
    Align contentAlign = Align::Start;
    std::vector<Node> children;
};

class Maker {
public:
    // With `directions`, some widgets have a direction of their own. What is centred starts on a whole
    // unit of the window, which is another place in a widget that stands elsewhere, so those trees
    // centre nothing.
    Maker(unsigned seed, bool directions) : random_(seed), directions_(directions) {}

    Node make(int depth) {
        Node n;
        n.kind = depth == 0 ? Kind::Leaf : static_cast<Kind>(1 + below(6));
        n.visible = !chance(10);
        if (directions_ && chance(30)) n.direction = chance(50) ? kLtr : kRtl;
        place(n.layout);
        n.size = {length(5, 120), length(5, 40)};
        n.spacing = chance(50) ? length(0, 12) : 0;
        if (chance(50)) n.padding = sides(15);
        n.mainAlign = static_cast<MainAlign>(below(4));
        n.stretchColumns = chance(50);
        n.contentAlign = static_cast<Align>(below(4));
        if (directions_) {
            if (n.mainAlign != MainAlign::End) n.mainAlign = MainAlign::Start;
            n.contentAlign = Align::Start;
        }
        n.minColumn = chance(20) ? 0 : length(20, 90);
        for (int i = below(4); i > 0; --i) n.columns.push_back(static_cast<float>(below(3)));
        for (int i = below(3); i > 0; --i) n.rows.push_back(static_cast<float>(below(2)));
        if (n.kind != Kind::Leaf)
            for (int i = 1 + below(4); i > 0; --i) n.children.push_back(make(below(depth)));
        return n;
    }

private:
    int below(int n) { return static_cast<int>(random_() % static_cast<unsigned>(n)); }
    bool chance(int percent) { return below(100) < percent; }
    // Quarters: such sums are exact.
    float length(int from, int to) { return static_cast<float>(from * 4 + below((to - from) * 4 + 1)) * 0.25f; }
    wb::Insets sides(int most) { return {length(0, most), length(0, most), length(0, most), length(0, most)}; }
    void place(wb::LayoutParams& lp) {
        if (chance(40)) lp.margin = sides(12);
        if (chance(30)) lp.stretch = length(1, 3);
        lp.crossAlign = static_cast<Align>(below(4));
        if (chance(20)) lp.minSize = {length(0, 60), length(0, 20)};
        if (chance(20)) lp.maxSize = {length(60, 150), length(20, 90)};
        if (chance(20)) lp.preferred.w = length(5, 200);
        if (chance(15)) lp.aspectRatio = length(1, 3);
        lp.minContent = chance(20);
        lp.gridColumn = below(4);
        lp.gridRow = below(3);
        lp.gridColumnSpan = 1 + below(3);
        lp.gridRowSpan = 1 + below(2);
    }
    std::mt19937 random_;
    bool directions_;
};

void build(wb::Widget& parent, const Node& n) {
    wb::Widget* made = nullptr;
    switch (n.kind) {
    case Kind::Leaf: {
        auto& w = parent.add<Wrapping>();
        w.size = n.size;
        made = &w;
        break;
    }
    case Kind::Row: made = &parent.add<wb::Row>().setSpacing(n.spacing).setPadding(n.padding).setMainAlign(n.mainAlign); break;
    case Kind::Column:
        made = &parent.add<wb::Column>().setSpacing(n.spacing).setPadding(n.padding).setMainAlign(n.mainAlign);
        break;
    case Kind::Panel:
        made = &parent.add<wb::Panel>().setSpacing(n.spacing).setMainAlign(n.mainAlign);
        made->setStylePatch(wb::StylePatch{.padding = n.padding});
        break;
    case Kind::Grid:
        made = &parent.add<wb::Grid>().setColumns(n.columns).setRows(n.rows).setSpacing({n.spacing, n.spacing});
        break;
    case Kind::Flow:
        made = &parent.add<wb::FlowGrid>()
                    .setMinColumnWidth(n.minColumn)
                    .setStretchColumns(n.stretchColumns)
                    .setContentAlign(n.contentAlign)
                    .setSpacing(n.spacing);
        break;
    case Kind::Wrap:
        made = &parent.add<wb::WrapRow>().setSpacing(n.spacing).setPadding(n.padding).setMainAlign(n.mainAlign);
        break;
    }
    made->layout() = n.layout;
    if (n.direction) made->setLayoutDirection(n.direction);
    if (!n.visible) made->setVisible(false, wb::Transition::Immediate);
    for (const Node& c : n.children) build(*made, c);
}

// How far the visible widgets under `rtl` are from their places: each keeps its distance to its
// parent's starting side, which is the right one where the parent's direction is right to left.
void compare(const wb::Widget& ltr, const wb::Widget& rtl, float& worst, int& compared) {
    REQUIRE(ltr.children().size() == rtl.children().size());
    const Rect p = ltr.bounds(), q = rtl.bounds();
    for (std::size_t i = 0; i < ltr.children().size(); ++i) {
        const wb::Widget &a = *ltr.children()[i], &b = *rtl.children()[i];
        if (!a.visible()) continue;
        const Rect from = a.bounds(), got = b.bounds();
        const float in = from.x - p.x;
        const float x = rtl.layoutDirection() == kRtl ? q.x + q.w - in - from.w : q.x + in;
        worst = std::max({worst, std::abs(got.x - x), std::abs(got.y - from.y), std::abs(got.w - from.w),
                          std::abs(got.h - from.h)});
        ++compared;
        compare(a, b, worst, compared);
    }
}

// --- one window ---

struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    explicit Fixture(Size size = {300, 100}, LayoutDirection d = kRtl) : win(ctx.createWindow({.size = size})) {
        ctx.setPlatform(&platform);
        ctx.setLayoutDirection(d);
    }
    ~Fixture() { ctx.setPlatform(nullptr); }
    void pointer(PointerAction a, Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0});
        ctx.update(0);
    }
    void key(wb::Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.update(0);
    }
};

using Sizes = std::vector<float>;

}  // namespace

TEST_CASE("layout mirror: random trees are the left to right layout from the right") {
    for (const bool directions : {false, true}) {
        CAPTURE(directions);
        int compared = 0;
        for (unsigned seed = 0; seed < 500; ++seed) {
            const Node tree = Maker(seed, directions).make(3);
            const Size size{320.f + static_cast<float>(seed % 7), 240};
            Fixture ltr(size, kLtr), rtl(size, kRtl);
            // The first one's own directions are taken out: it is left to right all through.
            const std::function<Node(Node)> plain = [&](Node n) {
                n.direction.reset();
                for (Node& c : n.children) c = plain(std::move(c));
                return n;
            };
            build(ltr.win.root(), plain(tree));
            build(rtl.win.root(), tree);
            ltr.ctx.update(0);
            rtl.ctx.update(0);
            float worst = 0;
            compare(ltr.win.root(), rtl.win.root(), worst, compared);
            if (worst > 0.002f) FAIL_CHECK("seed " << seed << ": off by " << worst);
        }
        CHECK(compared > 1500);
    }
}

TEST_CASE("layout mirror: a row starts at the right, with its margins and padding") {
    Fixture f;
    auto& row = f.win.root().add<wb::Row>().setSpacing(10).setPadding({20, 0, 5, 0});
    auto& a = row.add<CountingLeaf>(Size{40, 10});
    auto& b = row.add<CountingLeaf>(Size{60, 10});
    a.layout().margin = {3, 0, 7, 0};
    f.ctx.update(0);
    CHECK(a.bounds() == Rect{237, 0, 40, 100});  // 300 - 20 - 3 - 40
    CHECK(b.bounds() == Rect{160, 0, 60, 100});  // 237 - 7 - 10 - 60
    row.setMainAlign(MainAlign::End);
    f.ctx.update(0);
    CHECK(b.bounds().x == 5);
    CHECK(a.bounds().x == 82);
    b.layout().stretch = 1;
    f.ctx.update(0);
    CHECK(a.bounds().x == 237);
    CHECK(b.bounds() == Rect{5, 0, 215, 100});
}

TEST_CASE("layout mirror: a column aligns from the right") {
    Fixture f;
    auto& col = f.win.root().add<wb::Column>().setPadding({20, 4, 0, 0});
    auto& a = col.add<CountingLeaf>(Size{40, 10});
    auto& b = col.add<CountingLeaf>(Size{40, 10});
    a.layout().crossAlign = Align::Start;
    b.layout().crossAlign = Align::End;
    b.layout().margin.right = 6;
    f.ctx.update(0);
    CHECK(a.bounds() == Rect{240, 4, 40, 10});
    CHECK(b.bounds() == Rect{6, 14, 40, 10});
}

TEST_CASE("layout mirror: a grid's first column is at the right") {
    Fixture f;
    auto& grid = f.win.root().add<wb::Grid>().setColumns({1, 2}).setSpacing({30, 0});
    auto& a = grid.add<CountingLeaf>();
    auto& b = grid.add<CountingLeaf>();
    b.layout().gridColumn = 1;
    f.ctx.update(0);
    CHECK(a.bounds().x == 210);
    CHECK(a.bounds().w == 90);
    CHECK(b.bounds().x == 0);
    CHECK(b.bounds().w == 180);
}

TEST_CASE("layout mirror: a flow grid fills its rows from the right") {
    Fixture f;
    auto& flow = f.win.root().add<wb::FlowGrid>().setMinColumnWidth(100).setSpacing(0).setStretchColumns(false);
    std::vector<CountingLeaf*> kids;
    for (int i = 0; i < 4; ++i) kids.push_back(&flow.add<CountingLeaf>());
    f.ctx.update(0);
    CHECK(kids[0]->bounds().x == 200);
    CHECK(kids[1]->bounds().x == 100);
    CHECK(kids[2]->bounds().x == 0);
    CHECK(kids[3]->bounds().x == 200);
    CHECK(kids[3]->bounds().y == 10);
}

TEST_CASE("layout mirror: a part of the other direction starts at its own side") {
    Fixture f;
    auto& row = f.win.root().add<wb::Row>();
    auto& inner = row.add<wb::Row>();
    inner.setLayoutDirection(kLtr);
    inner.layout().preferred.w = 200.f;
    auto& a = inner.add<CountingLeaf>(Size{40, 10});
    auto& mid = row.add<wb::Row>().setMainAlign(MainAlign::Center);
    mid.layout().preferred.w = 81.f;
    auto& c = mid.add<CountingLeaf>(Size{40, 10});
    f.ctx.update(0);
    CHECK(inner.bounds().x == 100);
    CHECK(a.bounds().x == 100);
    CHECK(mid.bounds().x == 19);
    CHECK(c.bounds().x == 40);  // the group's right edge is on a whole unit: 100 - 20
    f.ctx.setLayoutDirection(kLtr);
    f.ctx.update(0);
    CHECK(inner.bounds().x == 0);
    CHECK(c.bounds().x == 220);
}

TEST_CASE("layout mirror: what is centred starts on a whole unit, also in a box on a fraction") {
    // Left to right the group's left edge is whole; right to left its right edge.
    Fixture f({300.75f, 100});
    auto& row = f.win.root().add<wb::Row>().setMainAlign(MainAlign::Center).setPadding({10.5f, 0, 0, 0});
    auto& a = row.add<CountingLeaf>(Size{40.25f, 10});
    auto& flow = f.win.overlay().add<wb::FlowGrid>().setMinColumnWidth(40.25f).setColumnLimits(1, 1).setStretchColumns(false);
    flow.setContentAlign(Align::Center);
    flow.layout().anchors = {0, 0, 1, 1};
    auto& b = flow.add<CountingLeaf>(Size{40, 10});
    f.ctx.update(0);
    CHECK(a.bounds().x + a.bounds().w == 166);  // 290.25 - 125 = 165.25, and no nearer to the start than that
    CHECK(b.bounds().x + b.bounds().w == 171);  // 300.75 - 130.25 = 170.5
}

TEST_CASE("layout mirror: what does not fit is lost at the end") {
    Fixture f({200, 100});
    auto& row = f.win.root().add<wb::Row>().setSpacing(10);
    std::vector<CountingLeaf*> kids;
    for (int i = 0; i < 3; ++i) {
        kids.push_back(&row.add<CountingLeaf>(Size{100, 10}));
        kids.back()->layout().minSize = {100, 0};
    }
    for (const auto align : {MainAlign::Start, MainAlign::Center, MainAlign::End, MainAlign::SpaceBetween}) {
        CAPTURE(static_cast<int>(align));
        row.setMainAlign(align);
        f.ctx.update(0);
        CHECK(kids[0]->bounds().x == 100);
        CHECK(kids[1]->bounds().x == -10);
        CHECK(kids[2]->bounds().x == -120);
    }
    // Padding wider than the box: the content still begins `left` from the right edge.
    row.setPadding({250, 0, 30, 0});
    f.ctx.update(0);
    CHECK(kids[0]->bounds().x == -150);
}

TEST_CASE("layout mirror: a box without an end is laid out as left to right") {
    Fixture f;
    auto& row = f.win.root().add<wb::Row>();
    auto& a = row.add<CountingLeaf>(Size{40, 10});
    f.ctx.update(0);
    wb::detail::arrangeBoxChildren(row, false, {5, 0, std::numeric_limits<float>::infinity(), 20}, 0);
    CHECK(a.bounds().x == 5);
}

TEST_CASE("layout mirror: a canvas keeps its places") {
    Fixture f({400, 200});
    auto& canvas = f.win.root().add<wb::Canvas>();
    CHECK_FALSE(canvas.mirrorsPlaces());
    auto& corner = canvas.add<CountingLeaf>(Size{40, 10});  // 15 from the left
    corner.layout().offsets = {15, 5, 0, 0};
    auto& band = canvas.add<wb::Row>();  // from a quarter to three quarters, 10 and 20 in
    band.layout().anchors = {0.25f, 0.5f, 0.75f, 1};
    band.layout().offsets = {10, 0, -20, 0};
    auto& inBand = band.add<CountingLeaf>(Size{30, 10});
    auto& square = canvas.add<CountingLeaf>();
    square.layout().anchors = {0, 0, 1, 0.5f};
    square.layout().aspectRatio = 1;
    square.layout().crossAlign = Align::Start;

    f.ctx.update(0);
    CHECK(corner.bounds() == Rect{15, 5, 40, 10});
    CHECK(band.bounds() == Rect{110, 100, 170, 100});
    CHECK(inBand.bounds().x == 250);  // what is inside its children still mirrors
    CHECK(square.bounds() == Rect{0, 0, 100, 100});

    canvas.setMirrored(true);
    CHECK(canvas.mirrorsPlaces());
    f.ctx.update(0);
    CHECK(corner.bounds() == Rect{345, 5, 40, 10});
    CHECK(band.bounds() == Rect{120, 100, 170, 100});
    CHECK(inBand.bounds().x == 260);
    CHECK(square.bounds() == Rect{300, 0, 100, 100});

    // The safe area is the screen's: its wider side stays at the left.
    f.win.setRespectSafeArea(false);
    f.win.setSafeInsets({50, 0, 10, 0});
    canvas.setSafeArea(true);
    f.ctx.update(0);
    CHECK(corner.bounds().x == 335);        // 400 - 10 - 15 - 40
    CHECK(square.bounds().x == 290);
    canvas.setMirrored(false);
    f.ctx.update(0);
    CHECK(corner.bounds().x == 65);
    CHECK(square.bounds().x == 50);

    canvas.setMirrored(true);
    f.ctx.setLayoutDirection(kLtr);
    f.ctx.update(0);
    CHECK(corner.bounds().x == 65);
}

TEST_CASE("layout mirror: touch controls keep their places") {
    Fixture f({400, 200});
    auto& controls = f.win.root().add<wb::TouchControls>().setAlwaysVisible(true);
    controls.setMirrored(true);  // real thumbs: it has no effect here
    auto& a = controls.add<CountingLeaf>(Size{40, 40});
    a.layout().offsets = {15, 5, 0, 0};
    f.ctx.update(0);
    CHECK(a.bounds() == Rect{15, 5, 40, 40});
}

TEST_CASE("layout mirror: lines stay sharp") {
    // A window has a whole number of pixels, so its width in units is a fraction at 1.25 and 1.5.
    for (const float scale : {1.f, 1.25f, 1.5f})
        for (int pixels = 640; pixels <= 643; ++pixels) {
            CAPTURE(scale);
            CAPTURE(pixels);
            // The coverage and the number of fills of each pixel of a line through the row.
            const auto line = [&](LayoutDirection d, bool borders) {
                Fixture f({static_cast<float>(pixels) / scale, 40 / scale}, d);
                f.win.setDpiScale(scale);
                f.win.setClearBackground(false);
                auto& row = f.win.root().add<wb::Row>().setPadding({10, 0, 0, 0});
                for (const float w : {50.f, 61.f, 40.5f, 77.f}) {
                    auto& panel = row.add<wb::Panel>();
                    panel.layout().preferred.w = w;
                    const wb::Color none{0, 0, 0, 0}, ink{255, 255, 255, 255};
                    panel.setStylePatch(wb::StylePatch{.background = borders ? none : ink, .border = borders ? ink : none,
                                                       .borderWidth = borders ? 1.f : 0.f, .radius = 0.f, .clearShadow = true});
                }
                f.ctx.update(0);
                const wb::test::ShapeRaster raster(f.ctx.paintWindow(f.win), pixels, 40);
                std::vector<wb::test::ShapeRaster::Pixel> out;
                for (int x = 0; x < pixels; ++x) out.push_back(raster.at(x, 20));
                return out;
            };
            const auto ltr = line(kLtr, true), rtl = line(kRtl, true);
            double worst = 0, drawn = 0;
            for (std::size_t x = 0; x < ltr.size(); ++x) {
                worst = std::max(worst, std::abs(ltr[x].coverage - rtl[ltr.size() - 1 - x].coverage));
                drawn += rtl[x].coverage;
            }
            CHECK(worst < 0.01);
            CHECK(drawn > 7);  // eight lines
            for (const LayoutDirection d : {kLtr, kRtl}) {
                CAPTURE(static_cast<int>(d));
                const auto fills = line(d, false);
                const auto filled = [](const auto& p) { return p.solids > 0; };
                const auto first = std::ranges::find_if(fills, filled);
                const auto last = std::ranges::find_if(fills.rbegin(), fills.rend(), filled).base();
                REQUIRE(first != fills.end());
                CHECK(std::abs(static_cast<float>(last - first) - 228.5f * scale) <= 1);
                CHECK(std::all_of(first, last, [](const auto& p) { return p.solids == 1; }));  // no gap, no overlap
            }
        }
}

TEST_CASE("layout mirror: a splitter mirrors") {
    Fixture f({306, 100});
    auto& sp = f.win.root().add<wb::Splitter>();
    std::vector<CountingLeaf*> p;
    for (int i = 0; i < 2; ++i) p.push_back(&sp.add<CountingLeaf>());
    sp.setSizes({100, 200});
    f.ctx.update(0);
    CHECK(sp.sizes() == Sizes{100, 200});
    CHECK(p[0]->bounds() == Rect{206, 0, 100, 100});
    CHECK(p[1]->bounds() == Rect{0, 0, 200, 100});  // the handle is at 200 to 206

    SUBCASE("the pointer") {
        f.pointer(PointerAction::Move, {203, 50});
        CHECK(f.platform.cursor == Cursor::ResizeH);
        f.pointer(PointerAction::Move, {103, 50});  // where it is left to right
        CHECK(f.platform.cursor == Cursor::Arrow);
        for (const float x : {200.f, 205.f}) {  // its first and last pixel
            f.pointer(PointerAction::Move, {x, 50});
            CHECK(f.platform.cursor == Cursor::ResizeH);
        }
        f.pointer(PointerAction::Move, {206, 50});
        CHECK(f.platform.cursor == Cursor::Arrow);

        f.pointer(PointerAction::Down, {203, 50});
        f.pointer(PointerAction::Move, {173, 50});
        CHECK(sp.sizes() == Sizes{130, 170});
        CHECK(p[0]->bounds().x == 176);
        f.pointer(PointerAction::Move, {223, 50});
        CHECK(sp.sizes() == Sizes{80, 220});
        f.pointer(PointerAction::Up, {223, 50});
        CHECK(f.platform.cursor == Cursor::ResizeH);
    }
    SUBCASE("a drag to the limits") {
        p[0]->layout().minSize.w = 50;
        p[1]->layout().minSize.w = 80;
        f.ctx.update(0);
        f.pointer(PointerAction::Down, {203, 50});
        f.pointer(PointerAction::Move, {500, 50});
        CHECK(sp.sizes() == Sizes{50, 250});
        f.pointer(PointerAction::Move, {-100, 50});
        CHECK(sp.sizes() == Sizes{220, 80});
        f.pointer(PointerAction::Up, {-100, 50});
    }
    SUBCASE("a drag goes on when the window's width or the direction changes") {
        p[1]->layout().stretch = 1;
        f.ctx.update(0);
        f.pointer(PointerAction::Down, {203, 50});
        f.pointer(PointerAction::Move, {193, 50});
        CHECK(sp.sizes() == Sizes{110, 190});
        f.win.resize({406, 100});
        f.ctx.update(0);
        CHECK(sp.sizes() == Sizes{110, 290});
        f.pointer(PointerAction::Move, {183, 50});
        CHECK(sp.sizes() == Sizes{220, 180});  // the handle comes back under the pointer
        CHECK(p[1]->bounds().w == 180);
        f.ctx.setLayoutDirection(kLtr);
        f.ctx.update(0);
        CHECK(sp.sizes() == Sizes{220, 180});
        f.pointer(PointerAction::Move, {193, 50});
        CHECK(sp.sizes() == Sizes{230, 170});
        f.ctx.setLayoutDirection(kRtl);
        f.pointer(PointerAction::Move, {173, 50});  // the events come before the layout
        f.pointer(PointerAction::Move, {163, 50});
        CHECK(sp.sizes() == Sizes{220, 180});
        f.pointer(PointerAction::Up, {163, 50});
    }
    SUBCASE("a held limit stays held when the direction changes") {
        p[0]->layout().minSize.w = 50;
        f.ctx.update(0);
        f.pointer(PointerAction::Down, {203, 50});
        f.pointer(PointerAction::Move, {273, 50});  // 20 past the limit
        CHECK(sp.sizes() == Sizes{50, 250});
        f.ctx.setLayoutDirection(kLtr);
        f.ctx.update(0);
        f.pointer(PointerAction::Move, {288, 50});
        CHECK(sp.sizes() == Sizes{50, 250});
        f.pointer(PointerAction::Move, {303, 50});
        CHECK(sp.sizes() == Sizes{60, 240});
        f.pointer(PointerAction::Up, {303, 50});
    }
    SUBCASE("the keys go the way they point") {
        sp.setTabStop(true);
        REQUIRE(sp.focusHandle(0));
        f.key(wb::Key::Left);
        CHECK(sp.sizes() == Sizes{108, 192});
        f.key(wb::Key::Right);
        f.key(wb::Key::Right);
        CHECK(sp.sizes() == Sizes{92, 208});
        f.key(wb::Key::PageDown);  // grows the pane before the handle, at the right
        CHECK(sp.sizes() == Sizes{156, 144});
        f.key(wb::Key::Home);
        CHECK(sp.sizes() == Sizes{0, 300});
        f.key(wb::Key::End);
        CHECK(sp.sizes() == Sizes{300, 0});
    }
    SUBCASE("a hidden pane gives its room, and takes it back") {
        p[0]->setVisible(false, wb::Transition::Immediate);
        f.ctx.update(0);
        CHECK(p[1]->bounds() == Rect{0, 0, 306, 100});
        p[0]->setVisible(true, wb::Transition::Immediate);
        f.ctx.update(0);
        CHECK(p[0]->bounds() == Rect{206, 0, 100, 100});
    }
    SUBCASE("a double click changes nothing, as left to right") {
        for (int i = 0; i < 2; ++i) {
            f.pointer(PointerAction::Down, {203, 50});
            f.pointer(PointerAction::Up, {203, 50});
        }
        CHECK(sp.sizes() == Sizes{100, 200});
    }
    SUBCASE("a saved position loads in the other direction as the same sizes") {
        const Sizes saved = sp.sizes();
        Fixture g({306, 100}, kLtr);
        auto& other = g.win.root().add<wb::Splitter>();
        auto& first = other.add<CountingLeaf>();
        other.add<CountingLeaf>();
        other.setSizes(saved);
        g.ctx.update(0);
        CHECK(other.sizes() == saved);
        CHECK(first.bounds() == Rect{0, 0, 100, 100});
    }
}

TEST_CASE("layout mirror: a splitter's held handle stays under the pointer when the window is resized") {
    for (const LayoutDirection d : {kLtr, kRtl})
        for (const bool scaled : {false, true}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(scaled);
            Fixture f({306, 100}, d);
            auto& sp = f.win.root().add<wb::Splitter>();
            auto& first = sp.add<CountingLeaf>();
            sp.add<CountingLeaf>().layout().stretch = scaled ? 0.f : 1.f;  // else both panes grow with the window
            sp.setSizes({100, 200});
            f.ctx.update(0);
            const auto handle = [&] { return d == kLtr ? first.bounds().w + 3 : f.win.layoutSize().w - first.bounds().w - 3; };
            float at = handle();
            f.pointer(PointerAction::Down, {at, 50});
            for (const float width : {406.f, 356.f, 306.f}) {
                CAPTURE(width);
                const float before = sp.sizes()[0], off = handle() - at;
                f.win.resize({width, 100});
                f.ctx.update(0);
                // A pane that grew took its handle along: that much it is off, on the same side of the pane.
                const float grew = sp.sizes()[0] - before;
                at += 2;
                f.pointer(PointerAction::Move, {at, 50});
                CHECK(std::abs(handle() - at - off - (d == kLtr ? grew : -grew)) < 0.01f);
                if (!scaled) CHECK(std::abs(handle() - at) < 0.01f);
            }
            f.pointer(PointerAction::Up, {at, 50});
        }
}

TEST_CASE("layout mirror: a splitter turned under a resting pointer lights no handle") {
    for (const LayoutDirection d : {kLtr, kRtl}) {
        CAPTURE(static_cast<int>(d));
        Fixture f({306, 100}, d);
        auto& sp = f.win.root().add<wb::Splitter>();
        sp.add<wb::Column>();  // takes no pointer itself, so the splitter stays under it
        sp.add<wb::Column>();
        sp.setSizes({100, 200});
        f.ctx.update(0);
        const float x = d == kLtr ? 103.f : 203.f;
        f.pointer(PointerAction::Move, {x, 50});
        REQUIRE(sp.cursor() == Cursor::ResizeH);
        f.ctx.setLayoutDirection(d == kLtr ? kRtl : kLtr);
        f.ctx.update(0);
        CHECK(sp.cursor() == Cursor::Arrow);
        CHECK(f.platform.cursor == Cursor::Arrow);
        f.pointer(PointerAction::Move, {306 - x, 50});
        CHECK(f.platform.cursor == Cursor::ResizeH);
        // Held, the handle stays lit.
        f.pointer(PointerAction::Down, {306 - x, 50});
        f.ctx.setLayoutDirection(d);
        f.ctx.update(0);
        CHECK(f.platform.cursor == Cursor::ResizeH);
        f.pointer(PointerAction::Up, {306 - x, 50});
    }
}

TEST_CASE("layout mirror: a vertical splitter keeps its order and keys") {
    Fixture f({100, 306});
    auto& sp = f.win.root().add<wb::Splitter>(wb::Orientation::Vertical);
    auto& top = sp.add<wb::Row>();
    auto& a = top.add<CountingLeaf>(Size{30, 10});
    sp.add<CountingLeaf>();
    sp.setSizes({100, 200});
    f.ctx.update(0);
    CHECK(top.bounds() == Rect{0, 0, 100, 100});
    CHECK(a.bounds().x == 70);
    sp.setTabStop(true);
    REQUIRE(sp.focusHandle(0));
    f.key(wb::Key::Down);
    CHECK(sp.sizes() == Sizes{108, 192});
    f.pointer(PointerAction::Down, {10, 111});
    f.pointer(PointerAction::Move, {30, 131});
    CHECK(sp.sizes() == Sizes{128, 172});
    f.pointer(PointerAction::Up, {30, 131});
}
