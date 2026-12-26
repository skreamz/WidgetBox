// Rows as high as their content (setRowSizing): measured once they are bound, with what the user
// looks at staying in place while guesses are corrected.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/tree_view.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::ItemKey;
using wb::Key;

constexpr float kInf = std::numeric_limits<float>::infinity();

struct Random {
    std::uint32_t state;
    std::size_t operator()(std::size_t n) {
        state = state * 1664525u + 1013904223u;
        return n == 0 ? std::size_t{0} : static_cast<std::size_t>(state >> 8) % n;
    }
};

bool near(double a, double b) { return std::abs(a - b) < 0.02; }

// A content whose height the test decides, from the width it gets.
struct Block : wb::Widget {
    std::function<float(float)> height = [](float) { return 20.f; };
    int measures = 0;
    wb::Size measure(wb::Size a) override {
        ++measures;
        return {std::isfinite(a.w) ? a.w : 10.f, height(a.w)};
    }
};

// Rows with an id, whose content is `size` units of area high: size / width, or `size` with fixed.
struct SizeModel : wb::ListModel {
    struct Row {
        int id;
        float size;
    };
    std::vector<Row> rows;
    int next = 0;
    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t) const override { return std::to_string(1000 + rows.at(row).id); }
    bool canEdit(std::size_t, std::size_t) const override { return true; }
    std::optional<std::string> commitEdit(std::size_t, std::size_t, std::string) override { return std::nullopt; }
    void insert(std::size_t first, const std::vector<float>& sizes) {
        for (std::size_t i = 0; i < sizes.size(); ++i)
            rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(first + i), Row{next++, sizes[i]});
        rowsInserted.emit(first, sizes.size());
    }
    void remove(std::size_t first, std::size_t n) {
        const auto a = rows.begin() + static_cast<std::ptrdiff_t>(first);
        rows.erase(a, a + static_cast<std::ptrdiff_t>(n));
        rowsRemoved.emit(first, n);
    }
    void move(std::size_t first, std::size_t n, std::size_t to) {
        const auto a = rows.begin() + static_cast<std::ptrdiff_t>(first);
        const std::vector<Row> block(a, a + static_cast<std::ptrdiff_t>(n));
        rows.erase(a, a + static_cast<std::ptrdiff_t>(n));
        rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(to), block.begin(), block.end());
        rowsMoved.emit(first, n, to);
    }
    void resize(std::size_t row, float size) {
        rows.at(row).size = size;
        rowsChanged.emit(row, 1);
    }
};

// Heights in turn, none of them the estimate.
std::vector<float> sizes(std::size_t n, std::vector<float> cycle = {37, 61, 18, 90, 45}) {
    std::vector<float> out;
    for (std::size_t i = 0; i < n; ++i) out.push_back(cycle[i % cycle.size()]);
    return out;
}

// A 300 x 200 window filled by a list whose rows hold Blocks. The row's padding is the theme's.
struct Rig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ListView& list = win.root().add<wb::ListView>();
    std::shared_ptr<SizeModel> model = std::make_shared<SizeModel>();
    float reference = 0;  // the width at which a size is a height, or 0: at any

    explicit Rig(std::size_t n = 200, std::vector<float> cycle = {37, 61, 18, 90, 45}) {
        ctx.setAppleModifiers(false);
        model->insert(0, sizes(n, std::move(cycle)));
        list.setRowHeight(24);
        list.setModel(model);
        list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                          [this](wb::ViewItem& it, wb::Widget& w) {
                              const float size = model->rows.at(it.index()).size, ref = reference;
                              auto& b = static_cast<Block&>(w);
                              b.height = [size, ref](float width) { return ref > 0 ? size * ref / width : size; };
                              b.invalidateLayout();
                          }});
        list.setRowSizing(wb::RowSizing::Measured);
        ctx.update(0);
    }
    void wheel(float units) {  // down is positive
        ctx.queueEvent(win.id(), wb::ScrollEvent{{10, 10}, {0, -units / wb::ScrollArea::kWheelStep}});
        ctx.update(0);
    }
    void scroll(float y) {
        list.setScrollOffset({0, y});
        ctx.update(0);
    }
    void key(Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.update(0);
    }
    float y() const { return list.scrollOffset().y; }
    float end() const { return std::max(0.f, list.contentSize().h - list.contentViewportSize().h); }
    std::size_t rowOf(int id) const {
        return static_cast<std::size_t>(std::find_if(model->rows.begin(), model->rows.end(),
                                                     [&](const SizeModel::Row& r) { return r.id == id; }) -
                                        model->rows.begin());
    }
    float topOf(int id) const { return list.itemRect(rowOf(id)).y; }
    // The tops of the rows that show, by id.
    std::map<int, float> shown() const {
        std::map<int, float> out;
        for (std::size_t i = 0; i < list.count(); ++i) {
            const wb::ViewItem* it = list.itemAt(i);
            const wb::Rect r = list.itemRect(i);
            if (it && it->visible() && r.y + r.h > 0.02f && r.y < list.bounds().h - 0.02f) out[model->rows[i].id] = r.y;
        }
        return out;
    }
    // Every row in the view is bound, as high as its content and where the view says.
    void check() {
        const wb::Rect view = list.bounds();
        std::size_t rows = 0;
        for (std::size_t i = 0; i < list.count(); ++i) {
            const wb::Rect r = list.itemRect(i);
            if (r.y + r.h <= view.y || r.y >= view.y + view.h) continue;
            CAPTURE(i);
            wb::ViewItem* it = list.itemAt(i);
            REQUIRE(it);
            REQUIRE(it->content());
            ++rows;
            CHECK(it->bounds() == r);
            const wb::Insets pad = it->style().padding;
            const float h = it->content()->measure({r.w - pad.left - pad.right, kInf}).h;
            CHECK(near(r.h, h + pad.top + pad.bottom));
            CHECK(near(it->content()->bounds().h, h));
            CHECK(it->text() == model->text(i, 0));
        }
        CHECK((rows > 0 || list.count() == 0));
    }
};

template <class View>
concept Measures = requires(View& v) { v.setRowSizing(wb::RowSizing::Measured).rowSizing(); };
static_assert(Measures<wb::ListView>);
static_assert(Measures<wb::TreeView>);
static_assert(Measures<wb::TableView>);
static_assert(Measures<wb::TableBody>);
static_assert(!Measures<wb::GridView>);

std::string words(std::size_t n) {
    std::string s = "word";
    for (std::size_t i = 1; i < n; ++i) s += " word";
    return s;
}

// A list of wrapping labels, row i with a length of its own.
wb::ItemDelegate wrapping(const std::shared_ptr<wb::StringListModel>& model) {
    return {[](wb::ViewItem& it) -> wb::Widget& { return it.add<wb::Label>("").setWrap(true); },
            [model](wb::ViewItem& it, wb::Widget& w) { static_cast<wb::Label&>(w).setText(model->text(it.index(), 0)); }};
}

}  // namespace

TEST_CASE("measured rows fit their content") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    std::vector<std::string> texts;
    for (std::size_t i = 0; i < 100; ++i) texts.push_back(words(1 + i * 7 % 40));
    auto model = std::make_shared<wb::StringListModel>(std::move(texts));
    wb::ListView& list = win.root().add<wb::ListView>();
    list.setModel(model).setDelegate(wrapping(model));
    CHECK(list.rowSizing() == wb::RowSizing::Uniform);
    ctx.update(0);
    const float uniform = list.rowHeight();
    list.setRowSizing(wb::RowSizing::Measured);
    CHECK(list.rowSizing() == wb::RowSizing::Measured);
    const auto fits = [&] {
        std::size_t several = 0;
        float bottom = 0;
        for (std::size_t i = 0; i < 100 && bottom < 200; ++i) {
            CAPTURE(i);
            const wb::Rect r = list.itemRect(i);
            const wb::ViewItem* it = list.itemAt(i);
            REQUIRE(it);
            const wb::Insets pad = it->style().padding;
            const float text = it->content()->measure({r.w - pad.left - pad.right, kInf}).h;
            CHECK(near(r.h, text + pad.top + pad.bottom));
            CHECK(it->bounds() == r);
            CHECK(near(r.y, bottom));
            bottom = r.y + r.h;
            if (r.h > 1.5f * uniform) ++several;
        }
        return several;
    };
    ctx.update(0);
    const std::size_t wide = fits();
    CHECK(wide > 0);
    CHECK(list.itemRect(99).h == uniform);  // not seen yet
    const float before = list.itemRect(1).h;
    win.resize({160, 200});
    ctx.update(0);
    fits();
    CHECK(list.itemRect(1).h > before);
    // Another font size, theme or scale measures again.
    float last = list.itemRect(1).h;
    ctx.setTextScaleSettings({.followSystem = true});
    ctx.setSystemTextScale(1.5f);
    ctx.update(0);
    fits();
    CHECK(list.itemRect(1).h > last);
    last = list.itemRect(1).h;
    ctx.setSystemTextScale(1);
    ctx.setTheme(wb::themes::editorDark());
    ctx.update(0);
    fits();
    CHECK(list.itemRect(1).h < last);
    last = list.itemRect(1).h;
    ctx.setUserScale(1.5f);  // a narrower window in layout units
    ctx.update(0);
    REQUIRE(list.bounds().w < 110);
    fits();
    CHECK(list.itemRect(1).h > last);
    ctx.setUserScale(1);
    ctx.setTheme(wb::themes::dark());
    ctx.update(0);
    // Uniform again.
    list.setRowSizing(wb::RowSizing::Uniform);
    CHECK(list.rowSizing() == wb::RowSizing::Uniform);
    ctx.update(0);
    CHECK(list.itemRect(5) == wb::Rect{0, 5 * list.rowHeight(), 160, list.rowHeight()});
}

TEST_CASE("measured rows without content or with a bad height have rowHeight") {
    SUBCASE("no delegate") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        wb::ListView& list = win.root().add<wb::ListView>();
        list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>(50, "row")));
        list.setRowHeight(24).setRowSizing(wb::RowSizing::Measured);
        list.scrollToIndex(30, wb::RevealAlign::Start);
        ctx.update(0);
        CHECK(list.contentSize().h == 50 * 24);
        CHECK(list.itemRect(30) == wb::Rect{0, 0, 300, 24});
    }
    SUBCASE("bad heights") {
        Rig f(9, {kInf, -kInf, std::numeric_limits<float>::quiet_NaN(), 1e9f, -500, 40});
        for (std::size_t i = 0; i < 9; ++i) {
            CAPTURE(i);
            CHECK((f.list.itemRect(i).h == 24) == (i != 5));
        }
        CHECK(f.list.itemRect(8).y > 0);
        // They follow a later row height.
        f.list.setRowHeight(30);
        f.ctx.update(0);
        CHECK(f.list.itemRect(0).h == 30);
        CHECK(f.list.itemRect(5).h != 30);
    }
    SUBCASE("hidden content") {
        Rig f(5);
        f.list.itemAt(1)->content()->setVisible(false, wb::Transition::Immediate);
        f.ctx.update(0);
        CHECK(f.list.itemRect(1).h == 24);
    }
}

TEST_CASE("a narrower view measures again") {
    Rig f;
    f.reference = 300;
    f.list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                        [&](wb::ViewItem& it, wb::Widget& w) {
                            const float size = f.model->rows.at(it.index()).size;
                            static_cast<Block&>(w).height = [size](float width) { return size * 300 / width; };
                            w.invalidateLayout();
                        }});
    f.ctx.update(0);
    f.scroll(2000);
    f.check();
    const auto shown = f.shown();
    const int first = std::min_element(shown.begin(), shown.end(), [](auto& a, auto& b) { return a.second < b.second; })->first;
    const float height = f.list.itemRect(f.rowOf(first)).h;
    f.win.resize({150, 200});
    f.ctx.update(0);
    f.check();
    CHECK(f.list.itemRect(f.rowOf(first)).h > 1.5f * height);
    CHECK(near(f.topOf(first), shown.at(first)));
    f.win.resize({300, 200});
    f.ctx.update(0);
    f.check();
    CHECK(near(f.topOf(first), shown.at(first)));
}

TEST_CASE("scrolling up into unmeasured rows does not jump") {
    Rig f(400);
    f.list.scrollToIndex(200, wb::RevealAlign::Start);
    f.ctx.update(0);
    bool byCode = false;
    float step = 30;
    SUBCASE("the wheel") {}
    SUBCASE("setScrollOffset") { byCode = true; }
    SUBCASE("a fast wheel") { step = 170; }
    for (int i = 0; i < 60; ++i) {
        CAPTURE(i);
        const auto before = f.shown();
        if (byCode) f.scroll(f.y() - step);
        else f.wheel(-step);
        const auto after = f.shown();
        int both = 0;
        for (const auto& [id, top] : before) {
            const auto it = after.find(id);
            if (it == after.end()) continue;
            CAPTURE(id);
            ++both;
            CHECK(near(it->second, top + step));
        }
        CHECK(both > 0);
        f.check();
    }
    CHECK(f.y() > 0);
}

TEST_CASE("a scroll up and a new width in one update keep the rows that show") {
    // Corrections in several rounds: rows remembered high from the narrow view are lower in the
    // wide one, so more of them come in, and those are lower than thought too.
    for (std::size_t row = 40; row < 160; row += 7) {
        CAPTURE(row);
        Rig f(200, {30, 14, 22, 9, 17, 11, 26});
        f.reference = 290;
        f.win.resize({70, 200});
        for (std::size_t i = 0; i < 200; i += 2) {
            f.list.scrollToIndex(i, wb::RevealAlign::Start);
            f.ctx.update(0);
        }
        f.list.scrollToIndex(row, wb::RevealAlign::Start);
        f.ctx.update(0);
        f.win.resize({300, 200});
        f.wheel(-190);
        f.check();
        CHECK(near(f.list.itemRect(row).y, 190));
    }
}

TEST_CASE("scrolling to the top and the bottom of measured rows arrives") {
    Rig f(60);
    f.list.scrollToIndex(30, wb::RevealAlign::Start);
    f.ctx.update(0);
    f.scroll(0);  // asked for by the app: the top is the top
    CHECK(f.y() == 0);
    f.check();
    for (int i = 0; i < 100; ++i) f.wheel(150);
    CHECK(f.y() == f.end());
    CHECK(near(f.list.itemRect(59).y + f.list.itemRect(59).h, 200));
    f.check();
    f.scroll(0);
    f.scroll(1e9f);
    CHECK(near(f.list.itemRect(59).y + f.list.itemRect(59).h, 200));
    f.list.scrollToIndex(25, wb::RevealAlign::Start);
    f.ctx.update(0);
    for (int i = 0; i < 40; ++i) f.wheel(-150);
    CHECK(f.y() == 0);
    f.check();
}

TEST_CASE("an offset the app asks for stays while unmeasured rows around it are measured") {
    Rig f(400);
    f.scroll(5000);  // far from every row that showed
    CHECK(f.y() == 5000);
    f.check();
    // The top is the top, although a row that showed is in the view there too.
    f.list.scrollToIndex(5, wb::RevealAlign::Start);
    f.ctx.update(0);
    f.list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                        [](wb::ViewItem& it, wb::Widget& w) {
                            const float h = it.index() < 4 ? 60.f : 20.f;
                            static_cast<Block&>(w).height = [h](float) { return h; };
                            w.invalidateLayout();
                        }});
    f.scroll(0);
    CHECK(f.y() == 0);
    f.check();
}

TEST_CASE("rows much lower than their estimate fill the view in one update") {
    Rig f(400, {10, 12, 8});
    f.win.resize({300, 500});
    f.list.setRowHeight(200);
    f.list.setRowSizing(wb::RowSizing::Uniform).setRowSizing(wb::RowSizing::Measured);
    f.ctx.update(0);
    f.check();
    f.list.scrollToIndex(200, wb::RevealAlign::Center);
    f.ctx.update(0);
    f.check();
    CHECK(near(f.list.itemRect(200).y + f.list.itemRect(200).h / 2, 250));
}

TEST_CASE("a reveal that takes several updates to settle keeps its row where it was asked") {
    // More rows come in than one update binds.
    Rig f(1000, {10, 12, 8});
    f.win.resize({300, 4000});
    f.list.setRowHeight(4000);
    f.list.setRowSizing(wb::RowSizing::Uniform).setRowSizing(wb::RowSizing::Measured);
    f.list.scrollToIndex(500, wb::RevealAlign::Center);
    f.ctx.update(0);
    CHECK(f.ctx.needsRedraw());
    for (int i = 0; i < 30; ++i) f.ctx.update(0);
    f.check();
    CHECK(near(f.list.itemRect(500).y + f.list.itemRect(500).h / 2, 2000));
}

TEST_CASE("the end of a list never seen is reached at once") {
    Rig f(5000);
    SUBCASE("setScrollOffset past it") { f.scroll(1e9f); }
    SUBCASE("End") {
        f.list.focus();
        f.key(Key::End);
    }
    CHECK(near(f.list.itemRect(4999).y + f.list.itemRect(4999).h, 200));
    CHECK(f.y() == f.end());
    f.check();
}

TEST_CASE("scrollToIndex lands on an unmeasured row") {
    Rig f(10000);
    const auto top = [&](std::size_t i) { return f.list.itemRect(i).y; };
    const auto bottom = [&](std::size_t i) { return f.list.itemRect(i).y + f.list.itemRect(i).h; };
    const auto go = [&](std::size_t i, wb::RevealAlign a) {
        f.list.scrollToIndex(i, a);
        f.ctx.update(0);
        f.check();
    };
    for (int round = 0; round < 2; ++round) {
        go(5001, wb::RevealAlign::Start);
        CHECK(near(top(5001), 0));
        go(7003, wb::RevealAlign::Center);
        CHECK(near((top(7003) + bottom(7003)) / 2, 100));
        go(3000, wb::RevealAlign::End);
        CHECK(near(bottom(3000), 200));
        go(8002, wb::RevealAlign::Nearest);  // from above: its end at the view's
        CHECK(near(bottom(8002), 200));
        go(1004, wb::RevealAlign::Nearest);
        CHECK(near(top(1004), 0));
        go(9999, wb::RevealAlign::Start);
        CHECK(near(bottom(9999), 200));
        go(0, wb::RevealAlign::End);
        CHECK(near(top(0), 0));
        // A row that shows whole already stays where it is.
        go(5, wb::RevealAlign::Start);
        f.wheel(-30);
        const auto shown = f.shown();
        go(5, wb::RevealAlign::Nearest);
        CHECK(f.shown() == shown);
        f.list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                            [&](wb::ViewItem& it, wb::Widget& w) {
                                const float h = f.model->rows.at(it.index()).size * 2;
                                static_cast<Block&>(w).height = [h](float) { return h; };
                                w.invalidateLayout();
                            }});
        f.ctx.update(0);
    }
    // It is done: a later change of the rows above does not bring it back.
    go(5001, wb::RevealAlign::Start);
    f.wheel(60);
    f.model->resize(5002, 77);
    f.ctx.update(0);
    CHECK(near(top(5001), -60));
}

TEST_CASE("scrollToIndex keeps its target through an update that could not measure the row") {
    // The delegate throws in the update of the reveal, so that rows stay unmeasured in it.
    Rig f(400);
    f.reference = 280;
    std::size_t bad = 400;
    f.list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                        [&](wb::ViewItem& it, wb::Widget& w) {
                            if (it.index() == bad) {
                                bad = 400;
                                throw std::runtime_error("app");
                            }
                            const float size = f.model->rows.at(it.index()).size;
                            static_cast<Block&>(w).height = [size](float width) { return size * 280 / width; };
                            w.invalidateLayout();
                        }});
    f.ctx.update(0);
    SUBCASE("the row itself") { bad = 201; }
    SUBCASE("a row that shows with it") { bad = 199; }
    SUBCASE("a row measured at another width") {
        f.list.scrollToIndex(201);
        f.ctx.update(0);
        f.scroll(0);
        f.win.resize({150, 200});
        bad = 201;
    }
    f.list.scrollToIndex(201, wb::RevealAlign::End);
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    f.ctx.update(0);
    f.check();
    CHECK(near(f.list.itemRect(201).y + f.list.itemRect(201).h, 200));
}

TEST_CASE("scrollToIndex under smooth scrolling lands on an unmeasured row") {
    Rig f(3000);
    f.list.setSmoothScrolling(true);
    std::size_t row = 60;
    SUBCASE("near") {}
    SUBCASE("far") { row = 2500; }
    f.list.scrollToIndex(row, wb::RevealAlign::Start);
    f.ctx.update(0);
    REQUIRE(f.list.scrollAnimating());
    float last = f.y();
    int updates = 0;
    while (f.list.scrollAnimating() && updates < 200) {
        f.ctx.update(0.01);
        CHECK(f.y() >= last - 0.01f);  // never back
        last = f.y();
        ++updates;
        f.check();
    }
    CHECK(updates < 40);  // corrections do not start it again
    f.ctx.update(0.01);
    CHECK_FALSE(f.list.scrollAnimating());
    CHECK(near(f.list.itemRect(row).y, 0));
}

TEST_CASE("a user scroll drops a pending reveal") {
    Rig f(3000);
    f.list.setSmoothScrolling(true);
    f.list.scrollToIndex(2500, wb::RevealAlign::Start);
    f.ctx.update(0);
    f.ctx.update(0.03);
    REQUIRE(f.list.scrollAnimating());
    f.wheel(10);
    CHECK_FALSE(f.list.scrollAnimating());
    const auto shown = f.shown();
    for (int i = 0; i < 20; ++i) f.ctx.update(0.05);
    CHECK(f.shown() == shown);
    // Also one asked for in the same update as the wheel turn.
    f.list.scrollToIndex(2500, wb::RevealAlign::Start);
    f.wheel(10);
    for (int i = 0; i < 20; ++i) f.ctx.update(0.05);
    CHECK(f.list.itemRect(2500).y > 1000);
}

TEST_CASE("content that grows later resizes its row") {
    Rig f;
    f.scroll(1500);
    const auto before = f.shown();
    const std::size_t i = f.list.indexAt({10, 90}).value();
    const int id = f.model->rows[i].id;
    REQUIRE(before.contains(id));
    const float was = f.list.itemRect(i).h, next = f.list.itemRect(i + 1).y;
    auto& block = static_cast<Block&>(*f.list.itemAt(i)->content());
    const auto grow = [&](float h) {
        block.height = [h](float) { return h; };
        block.invalidateLayout();
        f.ctx.update(0);
    };
    grow(130);
    const float grown = f.list.itemRect(i).h;
    CHECK(grown != was);
    CHECK(near(f.topOf(id), before.at(id)));  // in place: only what is below moves
    CHECK(near(f.list.itemRect(i + 1).y, next + grown - was));
    // An overscan row above the view: nothing on screen moves.
    const auto shown = f.shown();
    const std::size_t first = f.list.indexAt({10, 0.1f}).value();
    REQUIRE(f.list.itemAt(first - 1));
    auto& above = static_cast<Block&>(*f.list.itemAt(first - 1)->content());
    above.height = [](float) { return 222.f; };
    above.invalidateLayout();
    f.ctx.update(0);
    CHECK(f.list.itemRect(first - 1).h > 200);
    for (const auto& [other, top] : shown) CHECK(near(f.topOf(other), top));
}

TEST_CASE("a view at the bottom stays at the bottom") {
    Rig f(100);
    f.scroll(1e9f);
    REQUIRE(f.y() == f.end());
    const auto last = [&] { return f.list.itemRect(f.list.count() - 1); };
    const auto atEnd = [&] {
        CHECK(near(last().y + last().h, 200));
        CHECK(f.y() == f.end());
        f.check();
    };
    SUBCASE("a row that shows grows") {
        auto& b = static_cast<Block&>(*f.list.itemAt(98)->content());
        b.height = [](float) { return 111.f; };
        b.invalidateLayout();
        f.ctx.update(0);
        atEnd();
    }
    SUBCASE("a row changes") {
        f.model->resize(99, 140);
        f.ctx.update(0);
        atEnd();
        f.model->resize(99, 12);
        f.ctx.update(0);
        atEnd();
    }
    SUBCASE("a narrower view") {
        f.list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                            [&](wb::ViewItem& it, wb::Widget& w) {
                                const float size = f.model->rows.at(it.index()).size;
                                static_cast<Block&>(w).height = [size](float width) { return size * 300 / width; };
                                w.invalidateLayout();
                            }});
        f.ctx.update(0);
        for (const float w : {200.f, 120.f, 260.f}) {
            f.win.resize({w, 200});
            f.ctx.update(0);
            atEnd();
        }
    }
    SUBCASE("rows appended with scrollToIndex") {
        for (int i = 0; i < 20; ++i) {
            f.model->insert(f.model->rows.size(), {33.f + static_cast<float>(i * 9 % 70)});
            f.list.scrollToIndex(f.model->rows.size() - 1);
            f.ctx.update(0);
            atEnd();
        }
    }
    SUBCASE("rows appended without it stay below") {
        const auto shown = f.shown();
        f.model->insert(100, {70, 80});
        f.ctx.update(0);
        for (const auto& [id, top] : shown) CHECK(near(f.topOf(id), top));
        CHECK(f.y() < f.end());
    }
    SUBCASE("a wheel turn up ends it") {
        f.wheel(-20);
        const auto shown = f.shown();
        const int first = std::min_element(shown.begin(), shown.end(), [](auto& a, auto& b) { return a.second < b.second; })->first;
        f.model->resize(99, 140);
        f.ctx.update(0);
        CHECK(near(f.topOf(first), shown.at(first)));
        CHECK(f.y() < f.end());
        // In the same update too.
        f.scroll(1e9f);
        f.model->resize(99, 200);
        const float y = f.y();
        f.wheel(-20);
        CHECK(near(f.y(), y - 20));
    }
    SUBCASE("content that fits is not at the bottom") {
        f.model->remove(3, 97);
        f.ctx.update(0);
        REQUIRE(f.end() == 0);
        f.model->resize(2, 400);
        f.ctx.update(0);
        CHECK(f.y() == 0);
    }
}

TEST_CASE("content that never settles does not loop") {
    Rig f(30);
    int measures = 0;
    f.list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                        [&](wb::ViewItem&, wb::Widget& w) {
                            auto& b = static_cast<Block&>(w);
                            b.height = [&measures, &b](float) {
                                b.invalidateLayout();
                                return 20.f + static_cast<float>(++measures % 7) * 5;
                            };
                            b.invalidateLayout();
                        }});
    for (int i = 0; i < 5; ++i) {
        measures = 0;
        f.ctx.update(0);
        CHECK(measures > 0);
        CHECK(measures < 1000);
        CHECK(f.ctx.needsRedraw());
    }
}

TEST_CASE("measured rows ask for no further update once they are settled") {
    Rig f(100);
    f.scroll(700);
    for (int i = 0; i < 3; ++i) f.ctx.update(0);
    int measures = 0;
    for (std::size_t i = 0; i < 100; ++i)
        if (auto* it = f.list.itemAt(i)) measures -= static_cast<Block&>(*it->content()).measures;
    int scrolls = 0;
    f.list.scrolled.connect([&](wb::Vec2) { ++scrolls; });
    for (int i = 0; i < 3; ++i) f.ctx.update(0.1);
    f.list.invalidateLayout();
    f.ctx.update(0);
    for (std::size_t i = 0; i < 100; ++i)
        if (auto* it = f.list.itemAt(i)) measures += static_cast<Block&>(*it->content()).measures;
    CHECK(measures == 0);
    CHECK(scrolls == 0);
    // Nothing is asked for once the frame is drawn.
    f.ctx.render();
    f.ctx.update(0.1);
    CHECK_FALSE(f.ctx.needsRedraw());
}

TEST_CASE("an Auto gutter settles when content gets shorter with the room taken") {
    // At the full width the rows need more than the view, in the narrower room less.
    Rig f(4, {48});
    f.list.setScrollbarGutter(wb::ScrollbarGutter::Auto);
    const float pad = f.list.itemRect(0).h - 48;
    f.list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                        [&](wb::ViewItem& it, wb::Widget& w) {
                            // 51 high at 300, 49 with the gutter's room taken.
                            const float left = it.style().padding.left + it.style().padding.right;
                            static_cast<Block&>(w).height = [pad, left](float width) {
                                return width + left > 299 ? 51 - pad : 49 - pad;
                            };
                            w.invalidateLayout();
                        }});
    f.ctx.update(0);
    f.ctx.update(0);
    const float w = f.list.contentViewportSize().w;
    CHECK(w < 300);
    for (int i = 0; i < 4; ++i) {
        f.list.invalidateLayout();
        f.ctx.update(0);
        CHECK(f.list.contentViewportSize().w == w);
        CHECK(f.list.itemRect(3).w == w);
        CHECK(near(f.list.itemRect(3).h, 49));
    }
    // Rows that go give it back.
    f.model->remove(1, 2);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.list.contentViewportSize().w == 300);
    CHECK(near(f.list.itemRect(1).h, 51));
}

TEST_CASE("setRowHeights and Measured exclude each other") {
    Rig f(200);
    f.scroll(1000);
    const auto shown = f.shown();
    const int first = std::min_element(shown.begin(), shown.end(), [](auto& a, auto& b) { return a.second < b.second; })->first;
    f.list.setRowHeights([](ItemKey) { return 55.f; });
    CHECK(f.list.rowSizing() == wb::RowSizing::Uniform);
    f.ctx.update(0);
    CHECK(f.list.contentSize().h == 200 * 55);
    CHECK(near(f.topOf(first), shown.at(first)));
    f.list.setRowSizing(wb::RowSizing::Uniform);  // measuring is off already: the function stays
    f.ctx.update(0);
    CHECK(f.list.contentSize().h == 200 * 55);
    f.list.setRowSizing(wb::RowSizing::Measured);
    CHECK(f.list.rowSizing() == wb::RowSizing::Measured);
    f.ctx.update(0);
    f.check();
    f.list.setRowHeights({});
    CHECK(f.list.rowSizing() == wb::RowSizing::Uniform);
    f.ctx.update(0);
    CHECK(f.list.contentSize().h == 200 * 24);
}

// ---- Tables and trees ----

namespace {

// A table of a text column and two of Blocks: `size` / width high, and `size` / 2 high.
struct TableRig {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 260}});
    wb::TableView& table = win.root().add<wb::TableView>();
    std::shared_ptr<SizeModel> model = std::make_shared<SizeModel>();
    explicit TableRig(std::size_t n = 100) {
        ctx.setAppleModifiers(false);
        model->insert(0, sizes(n));
        table.layout().stretch = 1;
        const auto cell = [this](bool byWidth) {
            return wb::ItemDelegate{[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                                    [this, byWidth](wb::ViewItem& it, wb::Widget& w) {
                                        const float size = model->rows.at(static_cast<std::size_t>(it.key())).size;
                                        static_cast<Block&>(w).height = [size, byWidth](float width) {
                                            return byWidth ? size * 100 / width : size / 2;
                                        };
                                        w.invalidateLayout();
                                    }};
        };
        table.setColumns({{.title = "Name", .width = 100},
                          {.title = "A", .width = 120, .delegate = cell(true)},
                          {.title = "B", .width = 100, .delegate = cell(false)}});
        table.setStretchLastColumn(false);
        table.body().setRowHeight(24);
        table.setModel(model);
        table.setRowSizing(wb::RowSizing::Measured);
        ctx.update(0);
    }
    wb::TableBody& body() { return table.body(); }
    std::size_t viewRow(int id) {
        for (std::size_t i = 0; i < body().count(); ++i)
            if (model->rows[static_cast<std::size_t>(*body().keyOfIndex(i))].id == id) return i;
        return wb::Widget::npos;
    }
    void check() {
        const wb::Rect view = body().bounds();
        int rows = 0;
        for (std::size_t i = 0; i < body().count(); ++i) {
            const wb::Rect r = body().itemRect(i);
            if (r.y + r.h <= view.y || r.y >= view.y + view.h) continue;
            CAPTURE(i);
            wb::ViewItem* it = body().itemAt(i);
            REQUIRE(it);
            ++rows;
            const wb::Insets pad = it->style().padding;
            float h = 0;
            for (const auto& c : it->cells())
                if (c.widget && c.widget->visible()) h = std::max(h, c.widget->measure({c.w - pad.left - pad.right, kInf}).h);
            CHECK(near(r.h, h + pad.top + pad.bottom));
            CHECK(it->bounds() == r);
        }
        CHECK(rows > 0);
    }
};

}  // namespace

TEST_CASE("a table row takes its tallest cell") {
    TableRig f;
    f.check();
    const float wide = f.body().itemRect(1).h;
    // Cells are measured at their column's width.
    f.table.setColumnWidth(1, 60);
    f.ctx.update(0);
    f.check();
    CHECK(f.body().itemRect(1).h > wide);
    // Without that column the other one's cells count, and without any the row is uniform.
    f.table.setColumnVisible(1, false);
    f.ctx.update(0);
    f.check();
    CHECK(f.body().itemRect(1).h < wide);
    f.table.setColumnVisible(2, false);
    f.ctx.update(0);
    CHECK(f.body().itemRect(1).h == 24);
    f.table.setColumnVisible(1, true);
    f.ctx.update(0);
    f.check();
}

TEST_CASE("rows keep their measured height through a sort, a move and a tree collapse") {
    SUBCASE("table") {
        TableRig f(100);
        f.body().scrollToIndex(0);
        f.ctx.update(0);
        const float h = f.body().itemRect(3).h;
        REQUIRE(h != 24);
        const float unseen = f.body().itemRect(90).h;
        CHECK(unseen == 24);
        f.table.setSort(0, wb::SortOrder::Descending);  // row 3 goes near the end, out of view
        f.ctx.update(0);
        REQUIRE(f.viewRow(3) == 96);
        CHECK_FALSE(f.body().itemAt(96));
        CHECK(near(f.body().itemRect(96).h, h));
        f.check();
        f.model->move(3, 1, 50);
        f.ctx.update(0);
        CHECK(near(f.body().itemRect(f.viewRow(3)).h, h));
        f.check();
    }
    SUBCASE("list move") {
        Rig f(100);
        const float h = f.list.itemRect(1).h;
        f.model->move(1, 1, 80);
        f.ctx.update(0);
        CHECK(near(f.list.itemRect(80).h, h));
        CHECK(f.list.itemRect(79).h == 24);
        f.check();
    }
    SUBCASE("tree") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 100}});
        auto store = std::make_shared<wb::TreeStore>();
        const ItemKey a = store->add(wb::kRootItem, "a"), a1 = store->add(a, "a1"), a2 = store->add(a, "a2");
        for (int i = 0; i < 20; ++i) store->add(wb::kRootItem, "x");
        wb::TreeView& v = win.root().add<wb::TreeView>();
        std::map<ItemKey, float> heights{{a, 20.f}, {a1, 44.f}, {a2, 31.f}};
        v.setRowHeight(24).setModel(store);
        v.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                       [&](wb::ViewItem& it, wb::Widget& w) {
                           const float h = heights.contains(it.key()) ? heights[it.key()] : 27.f;
                           static_cast<Block&>(w).height = [h](float) { return h; };
                           w.invalidateLayout();
                       }});
        v.setRowSizing(wb::RowSizing::Measured);
        v.expand(a);
        ctx.update(0);
        const float h1 = v.itemRect(1).h, h2 = v.itemRect(2).h;
        CHECK(near(h1 - h2, 13));
        v.collapse(a);
        ctx.update(0);
        v.scrollToIndex(20, wb::RevealAlign::Start);
        ctx.update(0);
        const float top = v.itemRect(20).y;
        v.expand(a);  // above the view, and not bound
        ctx.update(0);
        CHECK(near(v.itemRect(1).h, h1));
        CHECK(near(v.itemRect(2).h, h2));
        CHECK(near(v.itemRect(22).y, top));
    }
}

TEST_CASE("an editor in a measured row") {
    TableRig f(100);
    f.table.setEditable(true);
    f.body().scrollToIndex(40, wb::RevealAlign::Start);
    f.ctx.update(0);
    REQUIRE(f.table.beginEdit(42, 0));
    f.ctx.update(0);
    const auto onRow = [&](std::size_t row) {
        const wb::Widget* field = f.win.focusedWidget();
        REQUIRE(field);
        REQUIRE(f.body().editing());
        const wb::Rect r = f.body().itemRect(row), b = field->bounds();
        CHECK(b.y >= r.y - 0.01f);
        CHECK(b.y + b.h <= r.y + r.h + 0.01f);
        CHECK(b.x < 100);
    };
    onRow(42);
    f.model->resize(41, 130);
    f.ctx.update(0);
    f.check();
    onRow(42);
    f.body().setScrollOffset({0, f.body().scrollOffset().y - 200});  // out of view, the edit stays
    f.ctx.update(0);
    f.body().setScrollOffset({0, f.body().scrollOffset().y - 300});
    f.ctx.update(0);
    REQUIRE(f.body().editing());
    f.body().scrollToIndex(42, wb::RevealAlign::Center);
    f.ctx.update(0);
    onRow(42);
    f.model->insert(0, {70, 80});
    f.ctx.update(0);
    onRow(44);
    f.check();
}

// ---- Under the pointer ----

namespace {
wb::PointerEvent pointer(wb::PointerAction a, wb::Vec2 at, wb::PointerType type = wb::PointerType::Mouse) {
    wb::PointerEvent p;
    p.action = a;
    p.pos = at;
    p.type = type;
    p.pointerId = type == wb::PointerType::Touch ? 1u : 0u;
    p.button = 0;
    return p;
}
}  // namespace

TEST_CASE("a touch pan over unmeasured rows moves them with the finger") {
    Rig f(400);
    f.list.scrollToIndex(200, wb::RevealAlign::Start);
    f.ctx.update(0);
    const auto touch = [&](wb::PointerAction a, float y) {
        f.ctx.queueEvent(f.win.id(), pointer(a, {50, y}, wb::PointerType::Touch));
        f.ctx.update(0.01);
    };
    touch(wb::PointerAction::Down, 10);
    float finger = 10;
    for (int i = 0; i < 18; ++i) {
        const auto before = f.shown();
        finger += 10;
        touch(wb::PointerAction::Move, finger);
        for (const auto& [id, top] : f.shown())
            if (before.contains(id)) CHECK(near(top, before.at(id) + 10));
    }
    touch(wb::PointerAction::Up, finger);
    REQUIRE(f.list.flinging());
    // The momentum goes on, always the same way, without a jump.
    for (int i = 0; i < 200 && f.list.flinging(); ++i) {
        const auto before = f.shown();
        f.ctx.update(0.016);
        std::optional<float> moved;
        for (const auto& [id, top] : f.shown()) {
            if (!before.contains(id)) continue;
            if (moved) CHECK(near(top - before.at(id), *moved));
            moved = top - before.at(id);
        }
        if (moved) CHECK(*moved >= -0.02f);
    }
    f.check();
}

TEST_CASE("a thumb drag over unmeasured rows moves by the pointer") {
    Rig f(60);
    const auto mouse = [&](wb::PointerAction a, float y) {
        f.ctx.queueEvent(f.win.id(), pointer(a, {296, y}));
        f.ctx.update(0);
    };
    mouse(wb::PointerAction::Down, 8);
    float at = 8;
    for (int i = 0; i < 30; ++i) {
        CAPTURE(i);
        const auto before = f.shown();
        mouse(wb::PointerAction::Move, at);  // the pointer rests: so does the content
        for (const auto& [id, top] : before) CHECK(near(f.topOf(id), top));
        const float y = f.y();
        mouse(wb::PointerAction::Move, at += 3);
        CHECK(f.y() > y);
        f.check();
    }
    mouse(wb::PointerAction::Up, at);
}

TEST_CASE("a scroll animation over unmeasured rows goes on") {
    Rig f(400);
    f.list.scrollToIndex(200, wb::RevealAlign::Start);
    f.ctx.update(0);
    f.list.scrollTo({0, f.y() - 900}, {});
    float last = f.y();
    for (int i = 0; i < 100 && (i == 0 || f.list.scrollAnimating()); ++i) {
        const auto before = f.shown();
        f.ctx.update(0.01);
        std::optional<float> moved;
        for (const auto& [id, top] : f.shown()) {
            if (!before.contains(id)) continue;
            if (moved) CHECK(near(top - before.at(id), *moved));
            moved = top - before.at(id);
        }
        if (moved) CHECK(*moved >= -0.02f);
        last = f.y();
    }
    CHECK_FALSE(f.list.scrollAnimating());
    CHECK(last > 0);
    f.check();
}

// ---- The contents are user code ----

TEST_CASE("a content that throws while it is measured leaves the other rows to the next update") {
    Rig f(60);
    int throws = 0;
    bool fail = true;
    f.list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                        [&](wb::ViewItem& it, wb::Widget& w) {
                            const std::size_t i = it.index();
                            static_cast<Block&>(w).height = [&, i](float) -> float {
                                if (i == 2 && fail) {
                                    ++throws;
                                    throw std::runtime_error("app");
                                }
                                return 40;
                            };
                            w.invalidateLayout();
                        }});
    CHECK_THROWS_AS(f.ctx.update(0), std::runtime_error);
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(throws == 1);
    CHECK(f.list.itemRect(2).h == 24);
    CHECK(f.list.itemRect(1).h > 24);
    CHECK(f.list.itemRect(3).h > 24);
    fail = false;
    f.model->rowsChanged.emit(2, 1);
    f.ctx.update(0);
    f.check();
}

TEST_CASE("a content may change the model, end the measuring or remove the view while it is measured") {
    Rig f(60);
    std::function<void()> act;
    f.list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                        [&](wb::ViewItem& it, wb::Widget& w) {
                            const float size = f.model->rows.at(it.index()).size;
                            const bool third = f.model->rows.at(it.index()).id == 2;
                            static_cast<Block&>(w).height = [&, size, third](float) {
                                if (third && act) std::exchange(act, nullptr)();
                                return size;
                            };
                            w.invalidateLayout();
                        }});
    bool gone = false;
    f.list.destroyed.connect([&] { gone = true; });
    bool inLayout = false;
    const auto run = [&] {
        if (inLayout) {  // the content asks for a layout: it is measured inside the arrange
            const auto next = std::exchange(act, nullptr);
            f.ctx.update(0);
            act = next;
            f.list.itemAt(2)->content()->invalidateLayout();
        }
        f.ctx.update(0);
        CHECK_FALSE(act);
        for (int i = 0; i < 4; ++i) f.ctx.update(0);
    };
    SUBCASE("while the rows are bound") {}
    SUBCASE("in a layout") { inLayout = true; }
    SUBCASE("inserts and removes") {
        act = [&] {
            f.model->insert(0, {33, 44});
            f.model->remove(5, 2);
        };
        run();
        f.check();
    }
    SUBCASE("resets") {
        act = [&] {
            f.model->rows.resize(4);
            f.model->reset.emit();
        };
        run();
        REQUIRE(f.list.count() == 4);
        f.check();
    }
    SUBCASE("another delegate") {
        act = [&] {
            f.list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                                [](wb::ViewItem&, wb::Widget& w) {
                                    static_cast<Block&>(w).height = [](float) { return 71.f; };
                                }});
        };
        run();
        f.check();
        CHECK(f.list.itemRect(2).h > 70);
    }
    SUBCASE("uniform rows") {
        act = [&] { f.list.setRowSizing(wb::RowSizing::Uniform); };
        run();
        CHECK(f.list.contentSize().h == 60 * 24);
    }
    SUBCASE("a function") {
        act = [&] { f.list.setRowHeights([](ItemKey) { return 50.f; }); };
        run();
        CHECK(f.list.contentSize().h == 60 * 50);
    }
    SUBCASE("another model") {
        auto other = std::make_shared<SizeModel>();
        other->insert(0, sizes(20));
        act = [&, other] {
            f.model = other;
            f.list.setModel(other);
        };
        run();
        REQUIRE(f.list.count() == 20);
        f.check();
    }
    SUBCASE("removes the view") {
        act = [&] { f.list.remove(wb::Transition::Immediate); };
        if (inLayout) f.ctx.update(0);
        f.ctx.update(0);
        CHECK(gone);
        f.ctx.update(0);
    }
}

TEST_CASE("no row is measured while a view is behind its model") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto model = std::make_shared<SizeModel>();
    model->insert(0, sizes(20));
    bool inside = false;
    int early = 0;
    wb::ListView* view = nullptr;
    const wb::ScopedConnection c = model->rowsInserted.connect([&](std::size_t, std::size_t) {
        inside = true;
        view->invalidateLayout();
        ctx.update(0);
        inside = false;
    });
    wb::ListView& list = win.root().add<wb::ListView>();
    view = &list;
    list.setModel(model);
    list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                      [&](wb::ViewItem& it, wb::Widget& w) {
                          const float size = model->rows.at(it.index()).size;
                          static_cast<Block&>(w).height = [&, size](float) {
                              if (inside) ++early;
                              return size;
                          };
                          w.invalidateLayout();
                      }});
    list.setRowSizing(wb::RowSizing::Measured);
    ctx.update(0);
    const float first = list.itemRect(0).h;
    for (std::size_t i = 0; i < 20; ++i)
        if (wb::ViewItem* it = list.itemAt(i)) it->content()->invalidateLayout();
    model->insert(0, {70, 80});
    CHECK(early == 0);
    ctx.update(0);
    CHECK(near(list.itemRect(2).h, first));
    CHECK(near(list.itemRect(0).h - list.itemRect(1).h, -10));
}

// ---- A reveal that runs while rows come and go ----

namespace {

// Lets a smooth scroll run out.
template <class R>
void finish(R& f) {
    for (int i = 0; i < 40; ++i) f.ctx.update(0.05);
}

// Starts a smooth scrollToIndex and stops the clock in the middle of it.
void startReveal(Rig& f, std::size_t row, wb::RevealAlign align = wb::RevealAlign::Start) {
    f.list.setSmoothScrolling(true);
    f.list.scrollToIndex(row, align);
    f.ctx.update(0);
    f.ctx.update(0.03);
    f.ctx.update(0.03);
    REQUIRE(f.list.scrollAnimating());
}

}  // namespace

TEST_CASE("a running smooth reveal follows its row") {
    Rig f(500);
    SUBCASE("rows inserted above") {
        startReveal(f, 300);
        f.model->insert(10, sizes(20));
    }
    SUBCASE("rows removed above") {
        startReveal(f, 300);
        f.model->remove(10, 20);
    }
    SUBCASE("rows inserted right before it") {
        startReveal(f, 300);
        f.model->insert(300, sizes(3));
    }
    SUBCASE("moved itself") {
        startReveal(f, 300);
        f.model->move(300, 1, 100);
    }
    SUBCASE("another block moved past it") {
        startReveal(f, 300);
        f.model->move(350, 30, 20);
    }
    SUBCASE("changes in several updates") {
        startReveal(f, 300);
        for (int i = 0; i < 4; ++i) {
            f.model->insert(5, sizes(7));
            f.model->remove(40, 3);
            f.ctx.update(0.02);
        }
    }
    finish(f);
    CHECK_FALSE(f.list.scrollAnimating());
    CHECK(near(f.topOf(300), 0));
    f.check();
}

TEST_CASE("no reveal is left to move the view later") {
    Rig f(500);
    const auto quiet = [&](const std::map<int, float>& shown) {
        finish(f);
        CHECK(f.shown() == shown);
        f.model->insert(f.model->rows.size(), sizes(40));
        finish(f);
        CHECK(f.shown() == shown);
    };
    SUBCASE("trimmed above until its old index is past the end") {
        startReveal(f, 490);
        f.model->remove(10, 20);
        finish(f);
        CHECK(near(f.topOf(490), 0));
        quiet(f.shown());
    }
    SUBCASE("the row is removed") {
        startReveal(f, 300);
        f.model->remove(300, 1);
        f.ctx.update(0);
        CHECK_FALSE(f.list.scrollAnimating());
        quiet(f.shown());
    }
    SUBCASE("a block around the row is removed") {
        startReveal(f, 300);
        f.model->remove(290, 30);
        f.ctx.update(0);
        CHECK_FALSE(f.list.scrollAnimating());
        quiet(f.shown());
    }
    SUBCASE("a reset without the row") {
        startReveal(f, 300);
        f.model->rows.resize(250);
        f.model->reset.emit();
        f.ctx.update(0);
        CHECK_FALSE(f.list.scrollAnimating());
        quiet(f.shown());
    }
    SUBCASE("a reset that keeps the row") {
        startReveal(f, 300);
        f.model->reset.emit();
        finish(f);
        CHECK(near(f.topOf(300), 0));
        quiet(f.shown());
    }
    SUBCASE("another model") {
        startReveal(f, 300);
        f.model = std::make_shared<SizeModel>();
        f.model->insert(0, sizes(400));
        f.list.setModel(f.model);
        f.ctx.update(0);
        CHECK_FALSE(f.list.scrollAnimating());
        quiet(f.shown());
    }
    SUBCASE("a press stops the scroll") {
        startReveal(f, 300);
        wb::PointerEvent down;
        down.action = wb::PointerAction::Down;
        down.type = wb::PointerType::Touch;
        down.pointerId = 1;
        down.pos = {50, 100};
        f.ctx.queueEvent(f.win.id(), down);
        f.ctx.update(0);
        REQUIRE_FALSE(f.list.scrollAnimating());
        quiet(f.shown());
    }
    SUBCASE("it arrived at the end") {
        startReveal(f, 499);
        finish(f);
        CHECK(f.y() == f.end());
        quiet(f.shown());
    }
    SUBCASE("it arrived over rows known before") {
        for (std::size_t i = 440; i < 500; i += 2) {
            f.list.scrollToIndex(i, wb::RevealAlign::Start);
            f.ctx.update(0);
        }
        f.wheel(-700);
        startReveal(f, 499);
        finish(f);
        CHECK(f.y() == f.end());
        quiet(f.shown());
    }
}

// ---- An Auto gutter and estimates ----

TEST_CASE("an Auto gutter gives back room that only estimates took") {
    // Six rows, much lower than estimated.
    Rig f(0);
    f.list.setRowHeight(60).setScrollbarGutter(wb::ScrollbarGutter::Auto);
    const auto wide = [&] {
        f.ctx.update(0);
        f.ctx.update(0);
        REQUIRE(f.list.count() == 6);
        CHECK(f.end() == 0);
        CHECK(f.list.contentViewportSize().w == 300);
        CHECK(f.list.itemRect(0).w == 300);
        f.check();
    };
    SUBCASE("loaded into an empty list") {
        f.model->insert(0, sizes(6, {14, 18, 11}));
        wide();
    }
    SUBCASE("a long list cut short") {
        f.model->insert(0, sizes(40, {14, 18, 11}));
        f.ctx.update(0);
        CHECK(f.list.contentViewportSize().w < 300);
        f.model->remove(6, 34);
        f.model->reset.emit();
        wide();
    }
    SUBCASE("rows that do need it keep it") {
        f.model->insert(0, sizes(6, {40, 50, 60}));
        for (int i = 0; i < 4; ++i) {
            f.ctx.update(0);
            CHECK(f.list.contentViewportSize().w < 300);
        }
        f.check();
    }
}

TEST_CASE("a table's Auto gutter gives back room that only estimates took") {
    TableRig f(4);
    f.win.resize({400, 260});
    f.body().setRowHeight(120);
    f.body().setScrollbarGutter(wb::ScrollbarGutter::Auto);
    for (std::size_t i = 0; i < 4; ++i) f.model->rows[i].size = 20;
    f.model->reset.emit();
    f.ctx.update(0);
    f.ctx.update(0);
    f.check();
    CHECK(f.body().contentSize().h <= f.body().bounds().h);
    CHECK(f.body().contentViewportSize().w == f.body().bounds().w);
}

TEST_CASE("a reset with the same data shows the same rows") {
    SUBCASE("a list") {
        Rig f(500);
        // Every row above has been seen: 50 high on average, with an estimate of 24.
        for (float y = 0; y < 9000; y += 150) f.scroll(y);
        f.scroll(9100);
        f.wheel(13);
        const auto shown = f.shown();
        const float y = f.y();
        SUBCASE("a reset") { f.model->reset.emit(); }
        SUBCASE("two of them") {
            f.model->reset.emit();
            f.model->reset.emit();
        }
        SUBCASE("rows changed too") {
            f.model->rowsChanged.emit(0, 500);
            f.model->reset.emit();
        }
        SUBCASE("a wheel turn in the same update") {
            f.model->reset.emit();
            f.wheel(20);
            f.wheel(-20);
        }
        f.ctx.update(0);
        CHECK(f.shown() == shown);
        CHECK(near(f.y(), y));
        f.ctx.update(0);
        CHECK(f.shown() == shown);
        f.check();
    }
    SUBCASE("a sorted table") {
        TableRig f(500);
        f.table.setSort(0, wb::SortOrder::Descending);
        for (float y = 0; y < 9000; y += 100) {
            f.body().setScrollOffset({0, y});
            f.ctx.update(0);
        }
        const float y = f.body().scrollOffset().y;
        const std::size_t first = *f.body().indexAt({10, f.body().bounds().y + 1});
        const float top = f.body().itemRect(first).y;
        f.model->reset.emit();
        f.ctx.update(0);
        CHECK(near(f.body().scrollOffset().y, y));
        CHECK(near(f.body().itemRect(first).y, top));
        f.check();
    }
    SUBCASE("a tree") {
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        auto store = std::make_shared<wb::TreeStore>();
        for (int i = 0; i < 300; ++i) store->add(wb::kRootItem, "x");
        wb::TreeView& v = win.root().add<wb::TreeView>();
        v.setRowHeight(24).setModel(store);
        v.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                       [](wb::ViewItem& it, wb::Widget& w) {
                           const float h = 30.f + static_cast<float>(it.key() % 5) * 9;
                           static_cast<Block&>(w).height = [h](float) { return h; };
                           w.invalidateLayout();
                       }});
        v.setRowSizing(wb::RowSizing::Measured);
        for (float y = 0; y < 6000; y += 100) {
            v.setScrollOffset({0, y});
            ctx.update(0);
        }
        const std::size_t first = *v.indexAt({10, 1});
        const float top = v.itemRect(first).y;
        store->reset.emit();
        ctx.update(0);
        CHECK(*v.indexAt({10, 1}) == first);
        CHECK(near(v.itemRect(first).y, top));
    }
}

TEST_CASE("the heights kept through a reset are estimates") {
    Rig f(500);
    for (float y = 0; y < 5000; y += 150) f.scroll(y);
    const float total = f.list.contentSize().h;
    SUBCASE("rows with other data are measured when they show") {
        for (auto& r : f.model->rows) r.size += 40;
        f.model->reset.emit();
        f.ctx.update(0);
        f.check();
        f.scroll(0);
        f.check();
        // Those not shown again keep the old heights until they are.
        CHECK(near(f.list.itemRect(20).h + 40, f.model->rows[20].size + (f.list.itemRect(0).h - f.model->rows[0].size)));
        for (float y = 0; y < 12000; y += 100) {
            f.scroll(y);
            f.check();
        }
    }
    SUBCASE("those past the new end go") {
        f.model->rows.resize(60);
        f.model->reset.emit();
        f.ctx.update(0);
        f.check();
        CHECK(f.list.contentSize().h < total);
        CHECK(f.y() == f.end());
        for (int i = 0; i < 60; ++i) f.model->rows.push_back({f.model->next++, 30});
        f.model->reset.emit();
        f.ctx.update(0);
        CHECK(near(f.list.itemRect(119).h, 24));  // new ones start from the uniform height
    }
    SUBCASE("another model starts without them") {
        f.scroll(0);
        f.model = std::make_shared<SizeModel>();
        f.model->insert(0, sizes(400));
        f.list.setModel(f.model);
        f.ctx.update(0);
        CHECK(near(f.list.itemRect(300).h, 24));
        CHECK(near(f.list.itemRect(50).h, 24));
        f.check();
    }
    SUBCASE("rowHeight() still moves the rows without a height of their own") {
        f.model->reset.emit();
        f.ctx.update(0);
        CHECK(near(f.list.itemRect(490).h, 24));
        f.list.setRowHeight(31);
        f.ctx.update(0);
        CHECK(near(f.list.itemRect(490).h, 31));
        CHECK_FALSE(near(f.list.itemRect(10).h, 31));
    }
}

// ---- A thumb dragged to the ends of its track ----

namespace {

// Drags the thumb with the mouse, an update for each event, and checks that the rows that show
// before and after move as one.
struct ThumbDrag {
    Rig& f;
    float at = 0;
    explicit ThumbDrag(Rig& rig, float from) : f(rig) { send(wb::PointerAction::Down, from); }
    ~ThumbDrag() { send(wb::PointerAction::Up, at); }
    ThumbDrag(const ThumbDrag&) = delete;
    ThumbDrag& operator=(const ThumbDrag&) = delete;
    void send(wb::PointerAction a, float y) {
        at = y;
        f.ctx.queueEvent(f.win.id(), pointer(a, {f.list.bounds().w - 4, y}));
        f.ctx.update(0);
    }
    void to(float y) {
        const auto before = f.shown();
        send(wb::PointerAction::Move, y);
        const auto after = f.shown();
        std::optional<float> moved;
        for (const auto& [id, top] : after) {
            const auto it = before.find(id);
            if (it == before.end()) continue;
            if (moved) CHECK(near(top - it->second, *moved));
            moved = top - it->second;
        }
    }
    void slide(float y, float step = 1) {
        while (at != y) to(y > at ? std::min(at + step, y) : std::max(at - step, y));
    }
    void rest() {
        const auto shown = f.shown();
        const float y = f.y(), end = f.end();
        to(at);
        CAPTURE(at);
        CAPTURE(y);
        CAPTURE(end);
        CAPTURE(f.y());
        CAPTURE(f.end());
        for (const auto& [id, top] : shown) CHECK(near(f.topOf(id), top));
    }
};

}  // namespace

TEST_CASE("a thumb dragged over the whole track arrives at both ends") {
    float estimate = 24;
    std::vector<float> cycle{14};
    std::size_t rows = 60;
    SUBCASE("a little higher than estimated") {}
    SUBCASE("much higher") { cycle = {50}; }
    SUBCASE("much higher, a long list") {
        cycle = {50, 110, 20};
        rows = 300;
    }
    SUBCASE("lower") {
        estimate = 60;
        cycle = {14, 8};
        rows = 300;
    }
    float step = 1;
    SUBCASE("slowly") {}
    SUBCASE("fast") { step = 23; }
    Rig f(rows, cycle);
    f.list.setRowHeight(estimate);
    f.ctx.update(0);
    {
        ThumbDrag drag(f, 4);
        drag.slide(197, step);
        CHECK(f.y() > 0);
        CHECK(f.y() == f.end());
        f.check();
        drag.rest();
        CHECK(f.y() == f.end());
        // Back in the same drag, over rows that are known now.
        drag.slide(3, step);
        CHECK(f.y() == 0);
        drag.rest();
        f.check();
    }
    // From the end up, over rows never seen.
    f.list.setRowSizing(wb::RowSizing::Uniform).setRowSizing(wb::RowSizing::Measured);
    f.scroll(1e9f);
    f.ctx.update(0);
    REQUIRE(f.y() == f.end());
    ThumbDrag drag(f, 196);
    drag.slide(2, step);
    CHECK(f.y() == 0);
    drag.rest();
    CHECK(f.y() == 0);
    f.check();
}

TEST_CASE("a thumb drag may turn round and leave the track") {
    Rig f(300, {50, 110, 20});
    f.ctx.update(0);
    ThumbDrag drag(f, 4);
    drag.slide(90);
    const float half = f.y();
    drag.slide(60);
    CHECK(f.y() < half);
    CHECK(f.y() > 0);
    drag.rest();
    // Past the end and back: the content waits until the pointer is over the track again.
    drag.slide(260, 7);
    CHECK(f.y() == f.end());
    drag.rest();
    drag.slide(205);
    CHECK(f.y() == f.end());
    drag.slide(150);
    CHECK(f.y() < f.end());
    CHECK(f.y() > 0);
    f.check();
    // The same at the start.
    drag.slide(-40, 7);
    CHECK(f.y() == 0);
    drag.slide(1);
    CHECK(f.y() == 0);
    drag.slide(60);
    CHECK(f.y() > 0);
    f.check();
}

TEST_CASE("one long move of the thumb arrives at an end that lies further than thought") {
    // Every row that comes in is higher than its estimate, and none of them was bound.
    Rig f(300, {50, 110, 20});
    f.ctx.update(0);
    ThumbDrag drag(f, 4);
    drag.to(198);
    CHECK(f.y() == f.end());
    f.check();
    drag.rest();
    CHECK(f.y() == f.end());
    drag.to(2);
    CHECK(f.y() == 0);
    drag.rest();
    // From the middle of rows never seen, up.
    f.list.setRowSizing(wb::RowSizing::Uniform).setRowSizing(wb::RowSizing::Measured);
    f.ctx.update(0);
    drag.to(120);
    drag.to(12);
    drag.to(2);
    CHECK(f.y() == 0);
    drag.rest();
    f.check();
}

TEST_CASE("a table's thumb arrives at both ends") {
    TableRig f(200);
    const float x = f.body().bounds().x + f.body().bounds().w - 4, top = f.body().bounds().y, h = f.body().bounds().h;
    const auto send = [&](wb::PointerAction a, float y) {
        f.ctx.queueEvent(f.win.id(), pointer(a, {x, top + y}));
        f.ctx.update(0);
    };
    send(wb::PointerAction::Down, 4);
    for (float y = 4; y < h - 3; y += 1) send(wb::PointerAction::Move, y);
    send(wb::PointerAction::Move, h - 3);
    CHECK(f.body().scrollOffset().y > 0);
    CHECK(f.body().scrollOffset().y == f.body().contentSize().h - f.body().contentViewportSize().h);
    f.check();
    for (float y = h - 3; y > 3; y -= 1) send(wb::PointerAction::Move, y);
    send(wb::PointerAction::Move, 3);
    CHECK(f.body().scrollOffset().y == 0);
    send(wb::PointerAction::Up, 3);
}

// "the row removed" is the last subcase of each: it returns, and doctest runs no subcase after that.
TEST_CASE("a table's running reveal follows its row") {
    TableRig f(400);
    f.body().setSmoothScrolling(true);
    const auto start = [&] {
        f.body().scrollToIndex(300, wb::RevealAlign::Start);
        f.ctx.update(0);
        f.ctx.update(0.03);
        f.ctx.update(0.03);
        REQUIRE(f.body().scrollAnimating());
    };
    SUBCASE("inserts and removes") {
        start();
        f.model->insert(10, sizes(20));
        f.model->remove(50, 5);
    }
    SUBCASE("a sort") {
        start();
        f.table.setSort(0, wb::SortOrder::Descending);
    }
    SUBCASE("a sorted table") {
        f.table.setSort(0, wb::SortOrder::Ascending);
        f.ctx.update(0);
        start();
        f.model->insert(10, sizes(20));
        f.model->remove(50, 5);
    }
    SUBCASE("the row removed") {
        start();
        f.model->remove(300, 1);
        f.ctx.update(0);
        CHECK_FALSE(f.body().scrollAnimating());
        const float y = f.body().scrollOffset().y;
        finish(f);
        f.model->insert(f.model->rows.size(), sizes(40));
        finish(f);
        CHECK(f.body().scrollOffset().y == y);
        return;
    }
    finish(f);
    CHECK(near(f.body().itemRect(f.viewRow(300)).y, f.body().bounds().y));
    f.check();
}

TEST_CASE("a tree's running reveal follows its row") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto store = std::make_shared<wb::TreeStore>();
    std::vector<ItemKey> top;
    for (int i = 0; i < 300; ++i) top.push_back(store->add(wb::kRootItem, "x"));
    for (int i = 0; i < 25; ++i) store->add(top[3], "child");
    wb::TreeView& v = win.root().add<wb::TreeView>();
    v.setRowHeight(24).setModel(store);
    v.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                   [](wb::ViewItem& it, wb::Widget& w) {
                       const float h = 20.f + static_cast<float>(it.key() % 5) * 9;
                       static_cast<Block&>(w).height = [h](float) { return h; };
                       w.invalidateLayout();
                   }});
    v.setRowSizing(wb::RowSizing::Measured).setSmoothScrolling(true);
    const ItemKey target = top[200];
    const auto start = [&] {
        ctx.update(0);
        for (std::size_t i = 0; i < v.count(); ++i)
            if (v.keyOfIndex(i) == target) v.scrollToIndex(i, wb::RevealAlign::Start);
        ctx.update(0);
        ctx.update(0.03);
        ctx.update(0.03);
        REQUIRE(v.scrollAnimating());
    };
    const auto row = [&]() -> std::optional<std::size_t> {
        for (std::size_t i = 0; i < v.count(); ++i)
            if (v.keyOfIndex(i) == target) return i;
        return std::nullopt;
    };
    SUBCASE("expanded above") {
        start();
        v.expand(top[3]);
    }
    SUBCASE("collapsed above") {
        v.expand(top[3]);
        start();
        v.collapse(top[3]);
    }
    SUBCASE("items removed above") {
        start();
        store->remove(top[5]);
        store->remove(top[6]);
    }
    SUBCASE("a reset that keeps the row") {
        start();
        store->remove(top[5]);
        store->reset.emit();
    }
    SUBCASE("the row removed") {
        start();
        store->remove(target);
        ctx.update(0);
        CHECK_FALSE(v.scrollAnimating());
        const float y = v.scrollOffset().y;
        for (int i = 0; i < 40; ++i) ctx.update(0.05);
        for (int i = 0; i < 40; ++i) store->add(wb::kRootItem, "x");
        for (int i = 0; i < 40; ++i) ctx.update(0.05);
        CHECK(v.scrollOffset().y == y);
        return;
    }
    for (int i = 0; i < 40; ++i) ctx.update(0.05);
    REQUIRE(row());
    CHECK(near(v.itemRect(*row()).y, 0));
}

// ---- Random changes ----

namespace {

std::uint32_t seeds() {
    const char* s = std::getenv("WB_ORDER_SEEDS");
    return s ? static_cast<std::uint32_t>(std::max(1, std::atoi(s))) : 1u;
}

}  // namespace

TEST_CASE("random changes and scrolls of measured rows never move a row that shows") {
    for (std::uint32_t seed = 0; seed < seeds(); ++seed) {
        CAPTURE(seed);
        Random rnd{20261230u + seed};
        Rig f(150);
        f.reference = 0;
        std::map<int, float> extra;  // what a content grew by itself, by id
        float width = 300;
        const auto size = [&] { return static_cast<float>(6 + rnd(rnd(6) == 0 ? 260 : 80)); };
        const auto content = [&](int id, float s, float inner) {
            // Some shrink with the width, some grow.
            const float by = id % 3 == 0 ? 280 / inner : id % 3 == 1 ? 1.f : inner / 280;
            const auto e = extra.find(id);
            return s * by + (e == extra.end() ? 0.f : e->second);
        };
        f.list.setDelegate({[](wb::ViewItem& it) -> wb::Widget& { return it.add<Block>(); },
                            [&](wb::ViewItem& it, wb::Widget& w) {
                                const SizeModel::Row row = f.model->rows.at(it.index());
                                static_cast<Block&>(w).height = [&, row](float inner) {
                                    return content(row.id, row.size, inner);
                                };
                                w.invalidateLayout();
                            }});
        f.ctx.update(0);
        int checked = 0;
        for (int round = 0; round < 400; ++round) {
            CAPTURE(round);
            std::vector<SizeModel::Row>& rows = f.model->rows;
            if (rows.size() < 60) f.model->insert(rnd(rows.size() + 1), sizes(60));
            if (rows.size() > 300) f.model->remove(200, rows.size() - 200);
            f.ctx.update(0);
            f.ctx.update(0);
            const auto before = f.shown();
            const float y = f.y(), end = f.end();
            std::map<int, float> height;
            for (std::size_t i = 0; i < rows.size(); ++i) height[rows[i].id] = f.list.itemRect(i).h;
            const int start = std::min_element(before.begin(), before.end(), [](auto& a, auto& b) { return a.second < b.second; })->first;
            std::size_t put = 0;  // where rows were added
            // The model's changes, away from what shows or not, never a scroll by code.
            const std::size_t kind = rnd(8);
            bool plain = true;  // the order of the rows that show, and which they are, stay
            if (kind == 0) {
                std::vector<float> add;
                for (std::size_t k = 1 + rnd(5); k > 0; --k) add.push_back(size());
                put = rnd(rows.size() + 1);
                f.model->insert(put, add);
            } else if (kind == 1) {
                const std::size_t i = rnd(rows.size() - 5);
                const std::size_t n = 1 + rnd(5);
                for (std::size_t k = i; k < i + n; ++k) plain = plain && !before.contains(rows[k].id);
                f.model->remove(i, n);
            } else if (kind == 2) {
                const std::size_t i = rnd(rows.size() - 5), n = 1 + rnd(4), to = rnd(rows.size() - n + 1);
                for (std::size_t k = i; k < i + n; ++k) plain = plain && !before.contains(rows[k].id);
                put = to;
                f.model->move(i, n, to);
            } else if (kind == 3) {
                f.model->resize(rnd(rows.size()), size());
            } else if (kind == 4) {
                const std::size_t i = rnd(rows.size());
                extra[rows[i].id] = static_cast<float>(rnd(90));
                if (wb::ViewItem* it = f.list.itemAt(i); it && it->content()) it->content()->invalidateLayout();
            } else if (kind == 5) {
                width = static_cast<float>(140 + rnd(200));
                f.win.resize({width, 200});
            }
            // A wheel turn in the same update, or none.
            float turn = 0;
            if (rnd(3) != 0) {
                turn = static_cast<float>(rnd(5) == 0 ? rnd(1200) : rnd(200)) * (rnd(2) == 0 ? 1.f : -1.f);
                f.wheel(turn);
            } else {
                f.ctx.update(0);
            }
            f.check();
            if (!plain) continue;
            if (f.y() <= 0 || f.y() >= f.end()) continue;  // an end of the content holds the view there
            if (y >= end || y <= 0) continue;              // at an end before: other rules
            // The turn as far as the content went, and the first row that showed then and now.
            const float moved = std::clamp(y + turn, 0.f, end) - y;
            if (std::abs(moved - turn) > 0.01f) continue;
            std::vector<std::pair<float, int>> kept;
            // A row that ends right at the view's start shows or not by rounding.
            bool edge = before.at(start) > 0 && before.at(start) < 0.1f;
            for (const auto& [id, top] : before) {
                const float bottom = top - moved + height[id];
                edge = edge || std::abs(bottom) < 0.1f;
                if (bottom > 0 && top - moved < 199.9f) kept.push_back({top - moved, id});
            }
            if (kept.empty() || edge) continue;
            std::sort(kept.begin(), kept.end());
            const auto [top, id] = kept.front();
            // Rows added below the one that started the view push down what comes after them.
            if ((kind == 0 || kind == 2) && put > f.rowOf(start) && put < f.rowOf(id)) continue;
            ++checked;
            const wb::Rect now = f.list.itemRect(f.rowOf(id));
            CAPTURE(kind);
            CAPTURE(turn);
            CAPTURE(id);
            CAPTURE(top);
            CAPTURE(now.y);
            // Its top stays, unless it is now shorter than what is scrolled past.
            CHECK(near(now.y, std::max(top, -now.h)));
            // Without a change among them, all of them do.
            if (kind == 1 || kind > 5)
                for (const auto& [t, other] : kept) CHECK(near(f.topOf(other), t));
        }
        CHECK(checked > 100);
    }
}

TEST_CASE("random smooth reveals of measured rows land on their row while rows come and go") {
    for (std::uint32_t seed = 0; seed < seeds(); ++seed) {
        CAPTURE(seed);
        Random rnd{20261231u + seed};
        std::vector<float> cycle;
        for (int i = 0; i < 17; ++i) cycle.push_back(static_cast<float>(6 + rnd(100)));
        Rig f(300, cycle);
        f.list.setSmoothScrolling(true);
        const auto some = [&](std::size_t n) {
            std::vector<float> out;
            for (std::size_t i = 0; i < n; ++i) out.push_back(static_cast<float>(6 + rnd(100)));
            return out;
        };
        int landed = 0;
        for (int round = 0; round < 40; ++round) {
            CAPTURE(round);
            if (f.model->rows.size() < 150) f.model->insert(rnd(100), some(150));
            finish(f);
            const std::size_t row = rnd(f.model->rows.size());
            const int id = f.model->rows[row].id;
            const wb::RevealAlign align = std::array{wb::RevealAlign::Start, wb::RevealAlign::Center, wb::RevealAlign::End,
                                                     wb::RevealAlign::Nearest}[rnd(4)];
            const auto alive = [&] { return f.rowOf(id) < f.model->rows.size(); };
            f.list.scrollToIndex(row, align);
            f.ctx.update(0);
            for (int i = 0; i < 12 && alive(); ++i) {
                f.ctx.update(static_cast<double>(rnd(4)) * 0.01);
                if (!f.list.scrollAnimating()) break;  // it is there: nothing holds the row any more
                const std::size_t kind = rnd(5);
                const std::size_t count = f.model->rows.size();
                if (kind == 0) f.model->insert(rnd(count + 1), some(1 + rnd(12)));
                if (kind == 1) f.model->remove(rnd(count - 12), 1 + rnd(12));
                if (kind == 2) f.model->move(rnd(count - 12), 1 + rnd(12), rnd(count - 12));
            }
            const bool lands = alive();
            f.ctx.update(0);
            const auto shown = f.shown();
            finish(f);
            CHECK_FALSE(f.list.scrollAnimating());
            f.check();
            if (lands) {
                ++landed;
                const wb::Rect r = f.list.itemRect(f.rowOf(id));
                CAPTURE(r.y);
                CAPTURE(r.h);
                const float want = align == wb::RevealAlign::Start    ? 0
                                   : align == wb::RevealAlign::Center ? (200 - r.h) / 2
                                                                      : 200 - r.h;
                if (align == wb::RevealAlign::Nearest) CHECK((r.y > -0.02f && r.y + r.h < 200.02f));
                else CHECK((near(r.y, want) || (r.y > want && f.y() == f.end()) || (r.y < want && f.y() == 0)));
            } else {
                CHECK(f.shown() == shown);
            }
            // Nothing is left of it.
            const auto rest = f.shown();
            f.model->insert(f.model->rows.size(), some(20));
            finish(f);
            CHECK(f.shown() == rest);
        }
        CHECK(landed > 10);
    }
}

TEST_CASE("random resets of measured rows keep the offset and the rows whose data is the same") {
    for (std::uint32_t seed = 0; seed < seeds(); ++seed) {
        CAPTURE(seed);
        Random rnd{20270301u + seed};
        std::vector<float> cycle;
        for (int i = 0; i < 17; ++i) cycle.push_back(static_cast<float>(6 + rnd(100)));
        Rig f(300, cycle);
        for (int turn = 0; turn < 60; ++turn) {
            CAPTURE(turn);
            for (std::size_t i = rnd(6); i > 0; --i) f.wheel(static_cast<float>(rnd(500)) - 200);
            const std::size_t what = rnd(5), n = f.model->rows.size();
            if (what == 0) f.model->insert(rnd(n + 1), {static_cast<float>(6 + rnd(100))});
            if (what == 1 && n > 200) f.model->remove(rnd(n - 20), 1 + rnd(20));
            if (what == 2) f.model->resize(rnd(n), static_cast<float>(6 + rnd(100)));
            f.ctx.update(0);
            const auto shown = f.shown();
            const float y = f.y();
            f.model->reset.emit();
            f.ctx.update(0);
            CHECK(f.shown() == shown);
            CHECK(near(f.y(), y));
            f.check();
        }
    }
}

TEST_CASE("random thumb drags of measured rows arrive at the ends and never jump") {
    for (std::uint32_t seed = 0; seed < seeds(); ++seed) {
        CAPTURE(seed);
        Random rnd{20270101u + seed};
        for (int round = 0; round < 6; ++round) {
            CAPTURE(round);
            std::vector<float> cycle;
            for (int i = 0; i < 13; ++i) cycle.push_back(static_cast<float>(6 + rnd(120)));
            Rig f(40 + rnd(400), cycle);
            f.list.setRowHeight(static_cast<float>(15 + rnd(100)));
            f.ctx.update(0);
            if (f.end() < 100) continue;
            const bool down = rnd(2) == 0;
            if (!down) f.scroll(1e9f);
            f.ctx.update(0);
            ThumbDrag drag(f, down ? 4.f : 196.f);
            // A few turns, then the one end and the other.
            for (std::size_t i = rnd(4); i > 0; --i) {
                drag.slide(static_cast<float>(rnd(240)) - 20, static_cast<float>(1 + rnd(20)));
                drag.rest();
            }
            f.check();
            drag.slide(down ? 198.f : 2.f, static_cast<float>(1 + rnd(20)));
            CHECK(f.y() == (down ? f.end() : 0.f));
            drag.rest();
            CHECK(f.y() == (down ? f.end() : 0.f));
            f.check();
            drag.slide(down ? 2.f : 198.f, static_cast<float>(1 + rnd(20)));
            CHECK(f.y() == (down ? 0.f : f.end()));
            drag.rest();
            f.check();
        }
    }
}
