#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {
struct Fixed : wb::Widget {
    wb::Size s;
    explicit Fixed(wb::Size size) : s(size) {}
    wb::Size measure(wb::Size) override { return s; }
};
bool sane(wb::Rect r) {
    return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.w) && std::isfinite(r.h) && r.w >= 0 && r.h >= 0;
}
}  // namespace

TEST_CASE("Row distributes free space by stretch") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,100}});
    auto& row = w.root().add<wb::Row>(); row.setSpacing(10).setPadding(wb::Insets::all(5));
    auto& a = row.add<Fixed>(wb::Size{50,20});
    auto& b = row.add<Fixed>(wb::Size{50,20}); b.layout().stretch = 1;
    auto& c = row.add<Fixed>(wb::Size{50,20}); c.layout().stretch = 3;
    ctx.update(0);
    // inner 290, fixed 150 + spacing 20 => free 120 => b +30, c +90
    CHECK(a.bounds().w == 50); CHECK(b.bounds().w == 80); CHECK(c.bounds().w == 140);
    CHECK(b.bounds().x == doctest::Approx(65));
    CHECK(a.bounds().h == 90);   // crossAlign Fill, inner height
}
TEST_CASE("Column shrinks toward min and never goes negative") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,30}});
    auto& col = w.root().add<wb::Column>();
    auto& a = col.add<Fixed>(wb::Size{10,40}); a.layout().minSize = {0,10};
    auto& b = col.add<Fixed>(wb::Size{10,40}); b.layout().minSize = {0,30};
    ctx.update(0);
    CHECK(a.bounds().h >= 10); CHECK(b.bounds().h >= 30);
    w.resize({0, 0}); ctx.update(0);
    for (auto* x : {&a, &b}) { CHECK(x->bounds().w >= 0); CHECK_FALSE(std::isnan(x->bounds().h)); }
}
TEST_CASE("hidden children take no space") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<Fixed>(wb::Size{30,10}); a.setVisible(false);
    auto& b = row.add<Fixed>(wb::Size{30,10});
    ctx.update(0); CHECK(b.bounds().x == 0);
}
TEST_CASE("Canvas anchors: full-width bottom bar and centered box") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,300}});
    auto& cv = w.root().add<wb::Canvas>();
    auto& bar = cv.add<Fixed>(wb::Size{0,40});
    bar.layout().anchors = {0,1,1,1}; bar.layout().offsets = {0,-40,0,0};
    auto& box = cv.add<Fixed>(wb::Size{100,50});
    box.layout().anchors = {.5f,.5f,.5f,.5f}; box.layout().offsets = {-50,-25,50,25};
    ctx.update(0);
    CHECK(bar.bounds().y == 260); CHECK(bar.bounds().w == 400); CHECK(bar.bounds().h == 40);
    CHECK(box.bounds().x == 150); CHECK(box.bounds().y == 125);
}
TEST_CASE("Grid places by column with stretch weights") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,100}});
    auto& g = w.root().add<wb::Grid>(); g.setColumns({1, 2});
    auto& a = g.add<Fixed>(wb::Size{10,20}); a.layout().gridColumn = 0;
    auto& b = g.add<Fixed>(wb::Size{10,30}); b.layout().gridColumn = 1;
    ctx.update(0);
    CHECK(a.bounds().w == 100); CHECK(b.bounds().w == 200); CHECK(b.bounds().x == 100);
}
TEST_CASE("layout only re-runs when dirty") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    struct Counting : Fixed { int n = 0; using Fixed::Fixed; void arrange(wb::Rect r) override { ++n; Fixed::arrange(r); } };
    auto& c = w.root().add<Counting>(wb::Size{10,10});
    ctx.update(0); ctx.update(0);
    CHECK(c.n == 1);
    c.invalidateLayout(); ctx.update(0); CHECK(c.n == 2);
}
TEST_CASE("layout is re-run by resize, dpi change, add, remove and visibility") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    struct Counting : Fixed { int n = 0; using Fixed::Fixed; void arrange(wb::Rect r) override { ++n; Fixed::arrange(r); } };
    auto& c = w.root().add<Counting>(wb::Size{10,10});
    ctx.update(0); CHECK(c.n == 1);
    w.resize({50, 60}); ctx.update(0); CHECK(c.n == 2); CHECK(c.bounds().w == 50);
    w.setDpiScale(2); ctx.update(0); CHECK(c.n == 3);
    // A sibling added or removed is laid out; c keeps its rect and is not arranged again.
    auto& added = w.root().add<Counting>(wb::Size{1,1}); ctx.update(0); CHECK(c.n == 3);
    CHECK(added.n == 1); CHECK(added.bounds().w == 50);
    c.setVisible(false); c.setVisible(true); ctx.update(0); CHECK(c.n == 4);
    auto& col = w.root().add<wb::Column>();
    auto& other = col.add<Fixed>(wb::Size{1,5});
    auto& o2 = col.add<Fixed>(wb::Size{1,5});
    auto& after = col.add<Fixed>(wb::Size{1,5});
    ctx.update(0); CHECK(other.bounds().h == 5); CHECK(o2.bounds().y == 5); CHECK(after.bounds().y == 10);
    // An immediate removal re-arranges the parent: the siblings after it move up.
    other.remove(); ctx.update(0); CHECK(o2.bounds().y == 0); CHECK(after.bounds().y == 5);
    // removal deferred from a posted job is laid out in the same update
    ctx.post([&] { o2.remove(); }); ctx.update(0); CHECK(after.bounds().y == 0);
    CHECK(c.n == 4);
}
TEST_CASE("max size caps stretch and overflow goes to other stretchers") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,50}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<Fixed>(wb::Size{0,10}); a.layout().stretch = 1; a.layout().maxSize = {50, 1000};
    auto& b = row.add<Fixed>(wb::Size{0,10}); b.layout().stretch = 1;
    ctx.update(0);
    CHECK(a.bounds().w == 50); CHECK(b.bounds().w == 250);
}
TEST_CASE("Column alignment, margins and spacing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& col = w.root().add<wb::Column>(); col.setSpacing(4);
    auto& a = col.add<Fixed>(wb::Size{20,10}); a.layout().crossAlign = wb::Align::Center; a.layout().margin = {0,2,0,3};
    auto& b = col.add<Fixed>(wb::Size{20,10}); b.layout().crossAlign = wb::Align::End;
    ctx.update(0);
    CHECK(a.bounds().x == 40); CHECK(a.bounds().y == 2); CHECK(a.bounds().w == 20);
    CHECK(b.bounds().x == 80); CHECK(b.bounds().y == doctest::Approx(2 + 10 + 3 + 4));
}
TEST_CASE("Grid rows size to content, spans and spacing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{110,100}});
    auto& g = w.root().add<wb::Grid>(); g.setColumns({0, 1}); g.setSpacing({10, 5});
    auto& a = g.add<Fixed>(wb::Size{30,20});
    auto& b = g.add<Fixed>(wb::Size{5,10}); b.layout().gridColumn = 1;
    auto& c = g.add<Fixed>(wb::Size{5,10}); c.layout().gridRow = 1; c.layout().gridColumnSpan = 2;
    ctx.update(0);
    CHECK(a.bounds().w == 30); CHECK(b.bounds().x == 40); CHECK(b.bounds().w == 70);
    CHECK(c.bounds().y == 25); CHECK(c.bounds().w == 110);
}
TEST_CASE("hostile sizes never produce negative or NaN bounds") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& row = w.root().add<wb::Row>(); row.setSpacing(nan).setPadding({nan, -5, 1e9f, -inf});
    auto& col = w.root().add<wb::Column>(); col.setSpacing(-3);
    auto& g = w.root().add<wb::Grid>(); g.setColumns({nan, -1, inf}); g.setSpacing({nan, -2});
    auto& cv = w.root().add<wb::Canvas>();
    std::vector<wb::Widget*> kids;
    for (wb::Widget* p : {static_cast<wb::Widget*>(&row), static_cast<wb::Widget*>(&col), static_cast<wb::Widget*>(&g), static_cast<wb::Widget*>(&cv)}) {
        auto& a = p->add<Fixed>(wb::Size{nan, -10}); a.layout().stretch = nan;
        auto& b = p->add<Fixed>(wb::Size{-inf, inf}); b.layout().stretch = -1; b.layout().minSize = {nan, -4};
        b.layout().maxSize = {nan, -1}; b.layout().margin = {nan, -inf, 1e9f, 5};
        auto& c = p->add<Fixed>(wb::Size{40, 40}); c.layout().stretch = inf; c.layout().minSize = {500, 500};
        c.layout().anchors = {nan, inf, -1, 2}; c.layout().offsets = {nan, inf, -inf, 1e9f};
        c.layout().gridColumn = -3; c.layout().gridColumnSpan = 0; c.layout().gridRowSpan = -9;
        kids.insert(kids.end(), {&a, &b, &c});
    }
    for (auto sz : {wb::Size{100,100}, wb::Size{0,0}, wb::Size{-5, nan}, wb::Size{nan, inf}}) {
        w.resize(sz); ctx.update(0);
        for (auto* k : kids) CHECK(sane(k->bounds()));
        for (auto* k : {static_cast<wb::Widget*>(&row), static_cast<wb::Widget*>(&col), static_cast<wb::Widget*>(&g), static_cast<wb::Widget*>(&cv)})
            CHECK(sane(k->bounds()));
    }
}
TEST_CASE("changing layout params after an update takes effect on the next update") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<Fixed>(wb::Size{10,10});
    ctx.update(0);
    CHECK(a.bounds().w == 10);
    a.layout().minSize = {50, 0};
    ctx.update(0);
    CHECK(a.bounds().w == 50);
    const wb::Widget& ca = a;
    CHECK(ca.layout().minSize.w == 50);  // const read access
}
TEST_CASE("Canvas point anchors size children at their measured size") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,300}});
    auto& cv = w.root().add<wb::Canvas>();
    auto& b = cv.add<wb::Button>("Play");
    auto& box = cv.add<Fixed>(wb::Size{100,50});
    box.layout().anchors = {.5f,.5f,.5f,.5f};
    ctx.update(0);
    CHECK(b.bounds().w > 0); CHECK(b.bounds().h > 0);
    CHECK(b.bounds().x == 0); CHECK(b.bounds().y == 0);
    CHECK(box.bounds().x == 200); CHECK(box.bounds().y == 150);
    CHECK(box.bounds().w == 100); CHECK(box.bounds().h == 50);
}
TEST_CASE("Canvas with huge finite offsets gives finite, non-negative rects") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,300}});
    auto& cv = w.root().add<wb::Canvas>();
    std::vector<wb::Widget*> kids;
    for (float big : {1e30f, 3e38f}) {
        auto& a = cv.add<Fixed>(wb::Size{10,10}); a.layout().offsets = {big, big, big, big};
        auto& b = cv.add<Fixed>(wb::Size{10,10}); b.layout().offsets = {-big, -big, big, big};
        auto& c = cv.add<Fixed>(wb::Size{10,10}); c.layout().offsets = {-big, -big, -big, -big};
        auto& d = cv.add<Fixed>(wb::Size{10,10}); d.layout().anchors = {0, 0, 1e30f, 1e30f};
        d.layout().offsets = {-big, -big, big, big};
        kids.insert(kids.end(), {&a, &b, &c, &d});
    }
    ctx.update(0);
    for (auto* k : kids) CHECK(sane(k->bounds()));
}

TEST_CASE("BoxLayout measures children within its padding") {
    struct Probe : wb::Widget { wb::Size seen; wb::Size measure(wb::Size a) override { seen = a; return {}; } };
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,400}});
    auto& col = w.root().add<wb::Column>(); col.setPadding({10, 5, 10, 5});
    auto& p = col.add<Probe>();
    col.measure({110, 100});
    CHECK(p.seen.w == doctest::Approx(90)); CHECK(p.seen.h == doctest::Approx(90));
}

TEST_CASE("a wrapping Label in a padded Column wraps at the inner width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,400}});
    auto& col = w.root().add<wb::Column>(); col.setPadding({10, 0, 10, 0});
    auto& l = col.add<wb::Label>("aaa bbb ccc"); l.setWrap(true);
    CHECK(col.measure({110, 1000}).h == doctest::Approx(33.6));  // 92.4 > 90: two lines
    CHECK(l.measure({1000, 1000}).h == doctest::Approx(16.8));
}

TEST_CASE("a Row of wrapping Labels measures height at the arranged widths") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,200}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<wb::Label>("aaa bbb ccc ddd"); a.setWrap(true); a.layout().crossAlign = wb::Align::Start;
    auto& b = row.add<wb::Label>("eee fff ggg hhh"); b.setWrap(true); b.layout().crossAlign = wb::Align::Start;
    CHECK(row.measure({100, 1000}).h == doctest::Approx(67.2));  // four lines at 50 wide
    ctx.update(0);
    CHECK(a.bounds().w == doctest::Approx(50));
    CHECK(a.bounds().h >= a.measure({a.bounds().w, 1000}).h - 1e-3f);
    CHECK(b.bounds().h >= b.measure({b.bounds().w, 1000}).h - 1e-3f);
    CHECK(a.bounds().h == doctest::Approx(67.2));
    auto& dl = ctx.paintWindow(w);
    int texts = 0;
    for (auto& c : dl.commands)
        if (c.texture == wb::TextureId{1}) { ++texts; CHECK(c.clip.w == doctest::Approx(100)); }
    CHECK(texts >= 1);
}

TEST_CASE("a wrapping Label wraps at its maxSize width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,200}});
    auto& col = w.root().add<wb::Column>();
    auto& l = col.add<wb::Label>("aaa bbb ccc ddd"); l.setWrap(true); l.layout().maxSize = {60, 1000};
    CHECK(col.measure({400, 1000}).h == doctest::Approx(33.6));  // "aaa bbb" = 58.8 fits: 2 lines
    ctx.update(0);
    CHECK(l.bounds().w <= 60 + 1e-3f);
    CHECK(l.bounds().h == doctest::Approx(33.6));
}

TEST_CASE("wrapping Labels in Grid and Canvas and under NaN available wrap sanely") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,200}});
    auto& g = w.root().add<wb::Grid>();
    auto& gl = g.add<wb::Label>("aaa bbb ccc"); gl.setWrap(true);
    auto& cv = w.root().add<wb::Canvas>();
    auto& cl = cv.add<wb::Label>("aaa bbb ccc"); cl.setWrap(true);
    CHECK(g.measure({400, 200}).h == doctest::Approx(16.8));
    CHECK(g.measure({-inf, nan}).h == doctest::Approx(16.8));
    CHECK(cv.measure({400, 200}).h == doctest::Approx(16.8));
    CHECK(cv.measure({nan, inf}).h == doctest::Approx(16.8));
    CHECK(gl.measure({nan, 100}).h == doctest::Approx(16.8));
    auto& col = w.root().add<wb::Column>();
    auto& l = col.add<wb::Label>("aaa bbb ccc"); l.setWrap(true);
    CHECK(col.measure({nan, nan}).h == doctest::Approx(16.8));
    CHECK(col.measure({-inf, inf}).h == doctest::Approx(16.8));
}

TEST_CASE("a wrapping Label with horizontal margins in a Column measures at the reduced width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,200}});
    auto& col = w.root().add<wb::Column>();
    auto& l = col.add<wb::Label>("aaa bbb ccc ddd"); l.setWrap(true);
    l.layout().margin = {25, 0, 25, 0};
    CHECK(col.measure({100, 1000}).h == doctest::Approx(67.2));  // four lines at 50 wide
    ctx.update(0);
    CHECK(l.bounds().w == doctest::Approx(50));
    CHECK(l.bounds().h >= 67.2f - 1e-3f);
    auto& dl = ctx.paintWindow(w);
    for (auto& c : dl.commands)
        if (c.texture == wb::TextureId{1}) CHECK(c.clip.w == doctest::Approx(100));
}

TEST_CASE("userScale and dpiScale ignore denormal and out-of-range values") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 50}});
    for (float bad : {1e-40f, 0.01f, 100.f}) {
        ctx.setUserScale(bad); CHECK(ctx.userScale() == 1.0f);
        w.setDpiScale(bad); CHECK(w.dpiScale() == 1.0f);
        CHECK(std::isfinite(w.layoutSize().w)); CHECK(std::isfinite(w.layoutSize().h));
    }
    ctx.setUserScale(1.0f / 64); CHECK(ctx.userScale() == 1.0f / 64);
    CHECK(std::isfinite(w.layoutSize().w));
    ctx.setUserScale(64); CHECK(ctx.userScale() == 64);
    w.setDpiScale(1.0f / 64); CHECK(w.dpiScale() == 1.0f / 64);
    w.setDpiScale(64); CHECK(w.dpiScale() == 64);
    CHECK(std::isfinite(w.layoutSize().w));
}

TEST_CASE("preferred width alone measures height for that width") {
    const float inf = std::numeric_limits<float>::infinity();
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,400}});
    auto& col = w.root().add<wb::Column>();
    auto& l = col.add<wb::Label>("The quick brown fox jumps over");  // 30 characters, 252 wide
    l.setWrap(true);
    l.layout().preferred.w = 100;
    l.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(l.bounds().w == 100);
    CHECK(l.bounds().h == doctest::Approx(l.measure({100, inf}).h));
    CHECK(l.bounds().h > 16.8f * 2);  // wrapped at 100, not 300
    // Preferred is a preference, not a cap: under the default Align::Fill the width is the column's.
    l.layout().crossAlign = wb::Align::Fill;
    ctx.update(0);
    CHECK(l.bounds().w == 300);
}

TEST_CASE("preferred height alone keeps the measured width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,400}});
    auto& col = w.root().add<wb::Column>();
    auto& l = col.add<wb::Label>("Hello");
    l.layout().preferred.h = 50;
    l.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(l.bounds().w == doctest::Approx(l.measure({300, 50}).w));
    CHECK(l.bounds().w == doctest::Approx(5 * 8.4f));
    CHECK(l.bounds().h == 50);
}

TEST_CASE("preferred from a Size still sets both axes") {
    struct Counter : wb::Widget {
        int measures = 0;
        wb::Size measure(wb::Size) override { ++measures; return {7, 7}; }
    };
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,400}});
    auto& col = w.root().add<wb::Column>();
    auto& c = col.add<Counter>();
    c.layout().preferred = wb::Size{30, 40};
    c.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(c.bounds().w == 30);
    CHECK(c.bounds().h == 40);
    CHECK(c.measures == 0);  // both axes set: never measured
    c.layout().preferred = {};
    ctx.update(0);
    CHECK(c.bounds().w == 7);
}

TEST_CASE("a Row measures a preferred-width child's height at its arranged width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,400}});
    auto& row = w.root().add<wb::Row>();
    auto& l = row.add<wb::Label>("The quick brown fox jumps over");
    l.setWrap(true);
    l.layout().preferred.w = 100;
    l.layout().stretch = 1;
    l.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(l.bounds().w == 300);
    CHECK(l.bounds().h == doctest::Approx(16.8));  // one line at 300, not three at 100
}

TEST_CASE("a Grid row honours a preferred height alone and measures the other axis") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{300,300}});
    auto& g = w.root().add<wb::Grid>();
    g.setColumns({1});
    auto& a = g.add<Fixed>(wb::Size{10, 20});
    a.layout().preferred.h = 40;  // the row is 40 high
    auto& b = g.add<Fixed>(wb::Size{10, 25});
    b.layout().gridRow = 1;
    b.layout().preferred.w = 77;  // the height is still measured: 25
    auto& c = g.add<Fixed>(wb::Size{10, 10});
    c.layout().gridRow = 2;
    ctx.update(0);
    CHECK(a.bounds().h == 40);
    CHECK(b.bounds().y == 40);
    CHECK(b.bounds().h == 25);
    CHECK(c.bounds().y == 65);
}

TEST_CASE("Grid row weights share the leftover height") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& g = w.root().add<wb::Grid>(); g.setSpacing({0, 0});
    CHECK(&g.setRows({0, 1}) == &g);
    auto& a = g.add<Fixed>(wb::Size{10,10});
    auto& b = g.add<Fixed>(wb::Size{10,10}); b.layout().gridRow = 1;
    ctx.update(0);
    CHECK(a.bounds().h == 10);
    CHECK(b.bounds().y == 10);
    CHECK(b.bounds().h == 90);

    // Weights split the leftover by weight, after spacing.
    g.setRows({1, 3}); g.setSpacing({0, 20});
    ctx.update(0);
    CHECK(a.bounds().h == doctest::Approx(20));
    CHECK(b.bounds().y == doctest::Approx(40));
    CHECK(b.bounds().h == doctest::Approx(60));
}

TEST_CASE("Grid rows without weights size to content") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    auto& g = w.root().add<wb::Grid>();
    auto& a = g.add<Fixed>(wb::Size{10,10});
    auto& b = g.add<Fixed>(wb::Size{10,15}); b.layout().gridRow = 1;
    ctx.update(0);
    CHECK(a.bounds().h == 10);
    CHECK(b.bounds().y == 10);
    CHECK(b.bounds().h == 15);
    g.setRows({0, 0});
    ctx.update(0);
    CHECK(b.bounds().h == 15);
}
