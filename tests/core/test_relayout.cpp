#include <doctest/doctest.h>

#include <array>
#include <functional>
#include <cstdint>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using Leaf = wb::test::CountingLeaf;

// A root Row holding 10 Columns of 100 Leaves (20 x 10) each, side by side, in a 400 x 1200
// window: a Column is 1000 high, so one leaf growing by 10 still fits and no Column distributes
// a deficit.
struct Grid10 {
    wb::Context ctx;
    wb::Window& win;
    wb::Row& row;
    std::array<wb::Column*, 10> cols{};
    std::array<std::array<Leaf*, 100>, 10> leaf{};

    Grid10() : win(ctx.createWindow({.size = {400, 1200}})), row(win.root().add<wb::Row>()) {
        for (int c = 0; c < 10; ++c) {
            cols[c] = &row.add<wb::Column>();
            for (int i = 0; i < 100; ++i) leaf[c][i] = &cols[c]->add<Leaf>();
        }
        ctx.update(0);
    }
    void reset() {
        for (auto& col : leaf)
            for (Leaf* l : col) l->reset();
    }
    // How many leaves other than [skipC][skipI] satisfy pred.
    template <class P>
    int count(P pred, int skipC = -1, int skipI = -1) const {
        int n = 0;
        for (int c = 0; c < 10; ++c)
            for (int i = 0; i < 100; ++i)
                if (!(c == skipC && i == skipI) && pred(*leaf[c][i])) ++n;
        return n;
    }
    int remeasured() const {
        return count([](const Leaf& l) { return l.measures >= 1; });
    }
};

// A MonoTestFont whose fontsGeneration() is settable, and which records the measured texts.
struct CountingFont : wb::MonoTestFont {
    std::uint64_t generation = 0;
    std::set<std::string> measured;
    wb::Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                     const wb::TextOptions& opts) override {
        measured.insert(std::string(utf8));
        return MonoTestFont::measure(utf8, family, size, scale, opts);
    }
    std::uint64_t fontsGeneration() const override { return generation; }
};

// Measures 10 * its window's dpiScale wide (a size that depends on the window).
struct DpiLeaf : wb::Widget {
    int measures = 0;
    wb::Size measure(wb::Size) override {
        ++measures;
        return {10 * (window() ? window()->dpiScale() : 1.f), 10};
    }
};

// A container that calls measure and arrange of its children directly (uncached).
struct DirectBox : wb::Widget {
    wb::Size measure(wb::Size available) override {
        wb::Size s{};
        for (auto& c : children()) s = c->measure(available);
        return s;
    }
    void arrange(wb::Rect r) override {
        Widget::arrange(r);
        for (auto& c : children()) c->arrange(r);
    }
};

}  // namespace

TEST_CASE("measureCached caches two available sizes and arrangeCached skips an unchanged rect") {
    Leaf l;
    CHECK(l.measureCached({100, 50}).w == 20);
    CHECK(l.measureCached({100, 50}).w == 20);
    CHECK(l.measures == 1);
    l.measureCached({30, 50});
    l.measureCached({100, 50});
    l.measureCached({30, 50});
    CHECK(l.measures == 2);
    l.measureCached({10, 10});  // evicts {100, 50}, the least recently used
    l.measureCached({30, 50});
    CHECK(l.measures == 3);
    l.measureCached({100, 50});
    CHECK(l.measures == 4);
    // NaN is a key like +inf.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    l.measureCached({nan, 5});
    l.measureCached({inf, 5});
    CHECK(l.measures == 5);
    l.set({30, 10});
    CHECK(l.measureCached({inf, 5}).w == 30);
    CHECK(l.measures == 6);

    l.arrangeCached({0, 0, 20, 10});
    l.arrangeCached({0, 0, 20, 10});
    CHECK(l.arranges == 1);
    l.arrangeCached({1, 0, 20, 10});
    CHECK(l.arranges == 2);
    l.invalidateLayout();
    l.arrangeCached({1, 0, 20, 10});
    CHECK(l.arranges == 3);
}

TEST_CASE("a leaf change re-measures only its ancestors") {
    Grid10 g;
    g.reset();
    g.leaf[3][50]->set({20, 10});  // the same size
    g.ctx.update(0);
    CHECK(g.leaf[3][50]->measures >= 1);
    CHECK(g.leaf[3][50]->measures <= 2);
    CHECK(g.count([](const Leaf& l) { return l.measures != 0; }, 3, 50) == 0);
    CHECK(g.count([](const Leaf& l) { return l.arranges != 0; }, 3, 50) == 0);
}

TEST_CASE("a leaf that grows re-arranges only the siblings after it") {
    Grid10 g;
    g.reset();
    g.leaf[3][50]->set({20, 20});
    g.ctx.update(0);
    int before = 0, after = 0, others = 0;
    for (int i = 0; i < 50; ++i) before += g.leaf[3][i]->arranges;
    for (int i = 51; i < 100; ++i) after += g.leaf[3][i]->arranges == 1;
    for (int c = 0; c < 10; ++c)
        if (c != 3)
            for (Leaf* l : g.leaf[c]) others += l->arranges;
    CHECK(before == 0);
    CHECK(after == 49);
    CHECK(others == 0);
    CHECK(g.leaf[3][50]->bounds().h == 20);
    CHECK(g.leaf[3][51]->bounds().y == doctest::Approx(g.leaf[3][50]->bounds().y + 20));
}

TEST_CASE("setDpiScale, setUserScale, setTheme and setFontProvider re-measure every widget") {
    Grid10 g;
    g.reset();
    g.win.setDpiScale(2);
    g.ctx.update(0);
    CHECK(g.remeasured() == 1000);

    g.reset();
    g.ctx.setUserScale(1.5f);
    g.ctx.update(0);
    CHECK(g.remeasured() == 1000);

    g.reset();
    g.ctx.setTheme(wb::themes::light());
    g.ctx.update(0);
    CHECK(g.remeasured() == 1000);

    g.reset();
    g.ctx.setFontProvider(std::make_unique<wb::MonoTestFont>());
    g.ctx.update(0);
    CHECK(g.remeasured() == 1000);

    // Nothing changed: nothing is measured.
    g.reset();
    g.ctx.update(0);
    CHECK(g.remeasured() == 0);
}

TEST_CASE("a fonts generation change re-lays out on the next update") {
    wb::Context ctx;
    auto fontOwner = std::make_unique<CountingFont>();
    CountingFont& font = *fontOwner;
    ctx.setFontProvider(std::move(fontOwner));
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& col = win.root().add<wb::Column>();
    std::vector<std::string> texts{"alpha", "beta", "gamma", "delta"};
    for (auto& t : texts) col.add<wb::Label>(t);
    ctx.update(0);
    font.measured.clear();
    wb::test::clearRedraw(ctx);
    ctx.update(0);
    CHECK_FALSE(ctx.needsRedraw());
    CHECK(font.measured.empty());

    font.generation = 7;
    ctx.update(0);
    CHECK(ctx.needsRedraw());
    for (auto& t : texts) CHECK(font.measured.count(t) == 1);

    // Seen once: the next update does not re-measure.
    font.measured.clear();
    ctx.update(0);
    CHECK(font.measured.empty());
}

TEST_CASE("a scoped setTheme re-measures its subtree only") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& row = win.root().add<wb::Row>();
    auto& a = row.add<wb::Column>();
    auto& b = row.add<wb::Column>();
    std::vector<Leaf*> la, lb;
    for (int i = 0; i < 5; ++i) {
        la.push_back(&a.add<Leaf>());
        lb.push_back(&b.add<Leaf>());
    }
    ctx.update(0);
    for (Leaf* l : la) l->reset();
    for (Leaf* l : lb) l->reset();
    a.setTheme(wb::themes::light());
    ctx.update(0);
    for (Leaf* l : la) CHECK(l->measures >= 1);
    for (Leaf* l : lb) CHECK(l->measures == 0);
    for (Leaf* l : lb) CHECK(l->arranges == 0);
}

TEST_CASE("showing a widget under a hidden parent lays it out") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& col = win.root().add<wb::Column>();
    col.add<Leaf>();
    auto& inner = col.add<wb::Column>();
    auto& leaf = inner.add<Leaf>();
    ctx.update(0);
    inner.setVisible(false);
    ctx.update(0);
    leaf.set({30, 15});
    ctx.update(0);
    leaf.set({30, 25});
    ctx.update(0);
    inner.setVisible(true);
    ctx.update(0);
    CHECK(leaf.bounds().h == 25);
    CHECK(inner.bounds().h == 25);
    CHECK(leaf.bounds().y == 10);
}

TEST_CASE("a scrolled ScrollArea's children are not re-arranged by an unrelated change") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& row = win.root().add<wb::Row>();
    auto& outside = row.add<Leaf>();
    auto& area = row.add<wb::ScrollArea>();
    area.layout().stretch = 1;
    std::vector<Leaf*> in;
    for (int i = 0; i < 100; ++i) in.push_back(&area.add<Leaf>());
    ctx.update(0);
    for (Leaf* l : in) l->reset();
    area.setScrollOffset({0, 40});
    outside.set({20, 10});
    ctx.update(0);
    int arranges = 0;
    for (Leaf* l : in) arranges += l->arranges;
    CHECK(arranges == 0);
    CHECK(area.scrollOffset().y == 40);
    CHECK(in[0]->bounds().y == doctest::Approx(area.bounds().y - 40));

    // Another unrelated change after the scroll settled.
    outside.set({20, 12});
    ctx.update(0);
    arranges = 0;
    for (Leaf* l : in) arranges += l->arranges;
    CHECK(arranges == 0);
    CHECK(in[0]->bounds().y == doctest::Approx(area.bounds().y - 40));
}

TEST_CASE("a widget moved to a window with another dpiScale is re-measured") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size = {400, 300}});
    auto& w2 = ctx.createWindow({.size = {400, 300}, .dpiScale = 2});
    auto& c1 = w1.root().add<wb::Column>();
    auto& c2 = w2.root().add<wb::Column>();
    c1.layout().crossAlign = wb::Align::Start;
    c2.layout().crossAlign = wb::Align::Start;
    auto& leaf = c1.add<DpiLeaf>();
    leaf.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(leaf.bounds().w == 10);
    leaf.measures = 0;
    REQUIRE(leaf.moveTo(c2));
    ctx.update(0);
    CHECK(leaf.measures >= 1);
    CHECK(leaf.bounds().w == 20);

    // A Label measures in layout units the same at any scale, but is still measured again.
    auto fontOwner = std::make_unique<CountingFont>();
    CountingFont& font = *fontOwner;
    ctx.setFontProvider(std::move(fontOwner));
    auto& label = c1.add<wb::Label>("moving");
    ctx.update(0);
    font.measured.clear();
    REQUIRE(label.moveTo(c2));
    ctx.update(0);
    CHECK(font.measured.count("moving") == 1);
}

TEST_CASE("a container that calls arrange directly still lays out its children") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& box = win.root().add<DirectBox>();
    auto& col = box.add<wb::Column>();
    auto& leaf = col.add<Leaf>();
    auto& next = col.add<Leaf>();
    ctx.update(0);
    CHECK(next.bounds().y == 10);
    leaf.set({20, 30});
    ctx.update(0);
    CHECK(leaf.bounds().h == 30);
    CHECK(next.bounds().y == 30);
}

TEST_CASE("a state change to a Separator's border width relayouts it") {
    wb::Context ctx;
    auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    theme->rule({"Separator", "", wb::WidgetState::Hovered}, {.borderWidth = 5.f, .transitionSeconds = 0.f});
    ctx.setTheme(theme);
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& sep = col.add<wb::Separator>();
    auto& below = col.add<Leaf>();
    ctx.update(0);
    REQUIRE(sep.bounds().h != 5);
    wb::test::setState(sep, wb::WidgetState::Hovered);
    ctx.update(0);
    CHECK(sep.bounds().h == 5);
    CHECK(below.bounds().y == 5);
}

// Requests afterLayout() from its first arrange; that afterLayout() grows it.
struct BindProbe : wb::Widget {
    wb::Size size{20, 10};
    int arranges = 0, hooks = 0;
    bool rerequest = false;  // re-request from every afterLayout() instead
    wb::Size measure(wb::Size) override { return size; }
    void arrange(wb::Rect r) override {
        ++arranges;
        Widget::arrange(r);
        if (arranges == 1) requestAfterLayout();
    }
    void afterLayout() override {
        ++hooks;
        if (rerequest) {
            requestAfterLayout();
            return;
        }
        size = {20, 30};
        invalidateLayout();
    }
};

TEST_CASE("a widget invalidated from afterLayout is laid out again in the same update") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {200, 200}});
    auto& col = win.root().add<wb::Column>();
    auto& probe = col.add<BindProbe>();
    probe.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(probe.hooks == 1);
    CHECK(probe.arranges == 2);
    CHECK(probe.bounds().h == doctest::Approx(30));
    ctx.update(0);
    CHECK(probe.hooks == 1);
    CHECK(probe.arranges == 2);
}

TEST_CASE("afterLayout requests made in the second round wait for the next update") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {200, 200}});
    auto& probe = win.root().add<BindProbe>();
    probe.rerequest = true;
    ctx.update(0);
    CHECK(probe.hooks == 2);
    ctx.update(0);
    CHECK(probe.hooks == 4);
    ctx.update(0);
    CHECK(probe.hooks == 6);
}

TEST_CASE("a second round re-lays out only the invalidated path") {
    Grid10 g;
    Leaf& l = *g.leaf[3][50];
    l.after = [](Leaf& self) { self.set({20, 20}); };
    g.reset();
    l.ask();
    g.ctx.update(0);
    CHECK(l.arranges == 1);
    CHECK(l.bounds().h == doctest::Approx(20));
    int before = 0, after = 0, others = 0, measuredElsewhere = 0;
    for (int i = 0; i < 50; ++i) before += g.leaf[3][i]->arranges;
    for (int i = 51; i < 100; ++i) after += g.leaf[3][i]->arranges == 1;
    for (int c = 0; c < 10; ++c)
        if (c != 3)
            for (Leaf* x : g.leaf[c]) {
                others += x->arranges;
                measuredElsewhere += x->measures;
            }
    CHECK(before == 0);
    CHECK(after == 49);
    CHECK(others == 0);
    CHECK(measuredElsewhere == 0);
}

TEST_CASE("a throwing afterLayout propagates and its window is laid out on the next update") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {200, 200}});
    auto& col = win.root().add<wb::Column>();
    Leaf& l = col.add<Leaf>();
    ctx.update(0);
    bool thrown = false;
    l.after = [&](Leaf& self) {
        self.set({20, 40});
        if (!thrown) {
            thrown = true;
            throw std::runtime_error("hook");
        }
    };
    l.reset();
    l.ask();
    CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
    CHECK(l.arranges == 0);  // no second round after the throw
    ctx.update(0);
    CHECK(l.arranges == 1);
    CHECK(l.bounds().h == doctest::Approx(40));
}

TEST_CASE("a window destroyed from afterLayout is not laid out in the second round") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {200, 200}});
    Leaf& l = win.root().add<Leaf>();
    ctx.update(0);
    int arranged = 0;
    l.arrangeLog = &arranged;
    l.after = [&](Leaf& self) {
        self.set({20, 40});  // would be laid out in round 2
        ctx.destroyWindow(win);
    };
    l.ask();
    ctx.update(0);
    CHECK(ctx.windows().empty());
    CHECK(arranged == 0);
}

TEST_CASE("a window created from afterLayout is laid out in the same update") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {200, 200}});
    Leaf& l = win.root().add<Leaf>();
    ctx.update(0);
    Leaf* inNew = nullptr;
    l.after = [&](Leaf&) {
        wb::Window& w2 = ctx.createWindow({.size = {100, 100}});
        inNew = &w2.root().add<Leaf>(wb::Size{30, 15});
    };
    l.ask();
    ctx.update(0);
    REQUIRE(inNew != nullptr);
    CHECK(inNew->arranges == 1);
    CHECK(inNew->bounds().w > 0);
}

TEST_CASE("a fonts generation change made in afterLayout re-lays out in the same update") {
    wb::Context ctx;
    auto fontOwner = std::make_unique<CountingFont>();
    CountingFont& font = *fontOwner;
    ctx.setFontProvider(std::move(fontOwner));
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& col = win.root().add<wb::Column>();
    col.add<wb::Label>("alpha");
    Leaf& l = col.add<Leaf>();
    ctx.update(0);
    font.measured.clear();
    l.after = [&](Leaf&) { font.generation = 9; };
    l.ask();
    ctx.update(0);
    CHECK(font.measured.count("alpha") == 1);
    font.measured.clear();
    ctx.update(0);
    CHECK(font.measured.empty());
}

// Sets Checked from afterLayout and invalidates (as a view binding a selected row), and measures
// its style's padding.
struct CheckProbe : wb::Widget {
    bool invalidates = true;
    void ask() { requestAfterLayout(); }
    wb::Size measure(wb::Size) override {
        return {20 + style().padding.left + style().padding.right, 10};
    }
    void afterLayout() override {
        setCheckedState(true);
        if (invalidates) invalidateLayout();
    }
};

TEST_CASE("a state set from afterLayout is styled before the second round and the paint") {
    wb::Context ctx;
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t->rule({"Widget"}, {.background = wb::Color{10, 0, 0, 255}});
    t->rule({"Widget", "", wb::WidgetState::Checked}, {.background = wb::Color{200, 0, 0, 255}, .padding = wb::Insets{8, 0, 8, 0}});
    ctx.setTheme(t);
    wb::Window& win = ctx.createWindow({.size = {200, 200}});
    auto& col = win.root().add<wb::Column>();
    auto& probe = col.add<CheckProbe>();
    probe.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(probe.style().background.r == 10);
    probe.ask();
    ctx.update(0);
    CHECK(probe.style().background.r == 200);
    CHECK(probe.bounds().w == doctest::Approx(36));  // round 2 measured the checked padding
}

TEST_CASE("a transition started from afterLayout runs as one started on the next frame") {
    wb::Context ctx;
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t->rule({"Widget"}, {.background = wb::Color{0, 0, 0, 255}, .transitionSeconds = 1.0f});
    t->rule({"Widget", "", wb::WidgetState::Checked}, {.background = wb::Color{200, 0, 0, 255}});
    ctx.setTheme(t);
    wb::Window& win = ctx.createWindow({.size = {200, 200}});
    auto& probe = win.root().add<CheckProbe>();
    ctx.update(0);
    probe.ask();
    ctx.update(0);
    CHECK(probe.style().background.r == 0);  // no time has passed: the transition starts
    wb::test::clearRedraw(ctx);
    ctx.update(0.5);
    CHECK(probe.style().background.r == 100);
    CHECK(ctx.needsRedraw());
    ctx.update(0.6);
    CHECK(probe.style().background.r == 200);
}

TEST_CASE("a state set from afterLayout without an invalidation is styled in the same update") {
    wb::Context ctx;
    auto t = std::make_shared<wb::Theme>(wb::themes::dark()->tokens());
    t->rule({"Widget"}, {.background = wb::Color{10, 0, 0, 255}});
    t->rule({"Widget", "", wb::WidgetState::Checked}, {.background = wb::Color{200, 0, 0, 255}});
    ctx.setTheme(t);
    wb::Window& win = ctx.createWindow({.size = {200, 200}});
    auto& probe = win.root().add<CheckProbe>();
    probe.invalidates = false;  // a recycled row whose size does not change
    ctx.update(0);
    CHECK(probe.style().background.r == 10);
    probe.ask();
    ctx.update(0);
    CHECK(probe.style().background.r == 200);
}

TEST_CASE("the hooks after one that throws run on the next update") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {200, 200}});
    wb::Window& other = ctx.createWindow({.size = {200, 200}});
    auto& col = win.root().add<wb::Column>();
    Leaf* l[4];
    for (Leaf*& x : l) x = &col.add<Leaf>();
    Leaf& far = other.root().add<Leaf>();
    ctx.update(0);
    std::vector<int> ran;
    std::function<void()> first;
    for (int i = 0; i < 4; ++i) {
        l[i]->after = [&, i](Leaf&) {
            ran.push_back(i);
            if (i == 1 && std::exchange(first, nullptr)) throw std::runtime_error("hook");
        };
    }
    far.after = [&](Leaf&) { ran.push_back(9); };
    const auto ask = [&] {
        first = [] {};
        for (Leaf* x : l) x->ask();
        far.ask();
    };
    SUBCASE("each once, in order") {
        ask();
        CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
        CHECK(ran == std::vector<int>{0, 1});
        ctx.update(0);
        CHECK(ran == std::vector<int>{0, 1, 2, 3, 9});
        ctx.update(0);
        CHECK(ran.size() == 5);
    }
    SUBCASE("asked again meanwhile") {
        ask();
        CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
        l[3]->ask();
        l[0]->ask();
        ctx.update(0);
        CHECK(ran == std::vector<int>{0, 1, 2, 3, 0, 9});
    }
    SUBCASE("one destroyed meanwhile") {
        ask();
        CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
        l[2]->remove(wb::Transition::Immediate);
        ctx.update(0);
        CHECK(ran == std::vector<int>{0, 1, 3, 9});
    }
    SUBCASE("one removed by the hook that throws") {
        l[1]->after = [&](Leaf&) {
            ran.push_back(1);
            if (!std::exchange(first, nullptr)) return;
            l[2]->remove(wb::Transition::Immediate);
            throw std::runtime_error("hook");
        };
        ask();
        CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
        ctx.update(0);
        CHECK(ran == std::vector<int>{0, 1, 3, 9});
    }
    SUBCASE("one moved to another window by the hook that throws") {
        l[1]->after = [&](Leaf&) {
            ran.push_back(1);
            if (!std::exchange(first, nullptr)) return;
            l[3]->moveTo(other.root());
            throw std::runtime_error("hook");
        };
        ask();
        CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
        ctx.update(0);
        CHECK(ran == std::vector<int>{0, 1, 2, 9, 3});
    }
}

TEST_CASE("one list that throws while it binds does not leave another showing old rows") {
    for (const bool swap : {false, true}) {
        CAPTURE(swap);
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size = {300, 200}});
        auto& row = win.root().add<wb::Row>();
        const auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>(50, "x"));
        auto& a = row.add<wb::ListView>();
        auto& b = row.add<wb::ListView>();
        for (wb::ListView* v : {&a, &b}) {
            v->layout().stretch = 1;
            v->setRowHeight(20);
        }
        bool boom = false;
        a.setDelegate({[](wb::ViewItem& i) -> wb::Widget& { return i.add<Leaf>(); },
                       [&](wb::ViewItem&, wb::Widget&) {
                           if (std::exchange(boom, false)) throw std::runtime_error("app");
                       }});
        (swap ? b : a).setModel(model);
        (swap ? a : b).setModel(model);
        ctx.update(0);
        boom = true;
        model->commitEdit(0, 0, "new");
        CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
        ctx.update(0);
        REQUIRE(b.itemAt(0));
        CHECK(b.itemAt(0)->text() == "new");
    }
}
