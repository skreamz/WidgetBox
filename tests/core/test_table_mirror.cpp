// Tables in a right-to-left layout: that columns, their header, presses, drags and editors are the reflection
// of the left-to-right ones over random use, that header and rows agree, and what the mirror test
// (test_mirror.cpp) does not compare: switches of the direction under way, saved layouts and costs.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "mirror.hpp"
#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using doctest::Approx;
using wb::Align;
using wb::Color;
using wb::ColumnSizing;
using wb::Insets;
using wb::ItemKey;
using wb::Key;
using wb::LayoutDirection;
using wb::Modifiers;
using wb::PointerAction;
using wb::PointerType;
using wb::Rect;
using wb::ScrollbarGutter;
using wb::SortOrder;
using wb::TableColumn;
using wb::Vec2;

constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;
constexpr LayoutDirection kBoth[] = {kLtr, kRtl};
// Colours that only the part they are for has.
constexpr Color kArrow{51, 61, 203, 255}, kHover{71, 11, 91, 255}, kPress{31, 202, 41, 255}, kLine{201, 11, 21, 255};
constexpr Insets kRowPad{18, 2, 6, 4}, kSectionPad{14, 3, 5, 3};
constexpr wb::TextureId kIcon{77};

bool close(float a, float b, float by = 0.02f) { return std::abs(a - b) <= by; }
bool near(Rect a, Rect b, float by = 0.02f) {
    return close(a.x, b.x, by) && close(a.y, b.y, by) && close(a.w, b.w, by) && close(a.h, b.h, by);
}
std::string show(Rect r) {
    return "{" + std::to_string(r.x) + ", " + std::to_string(r.y) + ", " + std::to_string(r.w) + ", " +
           std::to_string(r.h) + "}";
}

// Cells "row,column" that can be edited, with an icon in the rows and columns whose sum is even.
struct Model : wb::ListModel {
    explicit Model(std::size_t n) : rows(n) {}
    std::size_t rows;
    mutable std::size_t reads = 0;
    std::vector<std::string> writes;
    std::size_t rowCount() const override { return rows; }
    std::string text(std::size_t row, std::size_t column) const override {
        ++reads;
        return std::to_string((row * 37) % 101) + "," + std::to_string(column);
    }
    std::optional<wb::Icon> icon(std::size_t row, std::size_t column) const override {
        if ((row + column) % 2) return std::nullopt;
        return wb::Icon{.texture = kIcon, .size = {16, 16}, .monochrome = false};
    }
    bool canEdit(std::size_t, std::size_t) const override { return true; }
    std::optional<std::string> commitEdit(std::size_t row, std::size_t column, std::string text) override {
        writes.push_back(std::to_string(row) + "/" + std::to_string(column) + "=" + text);
        return std::nullopt;
    }
};

struct Setup {
    std::vector<float> widths{100, 100, 100, 100};
    wb::Size window{400, 300};
    std::size_t rows = 40;
    bool widgets = false;  // each cell is a widget
};

// A window filled by one table, whose columns are "a", "b", "c" and so on.
struct Rig {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    std::shared_ptr<wb::Theme> theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::Window& win;
    wb::TableView& table;
    std::shared_ptr<Model> model;
    std::vector<std::string> said;

    explicit Rig(LayoutDirection d, const Setup& s = {})
        : win(ctx.createWindow({.size = s.window})), table(win.root().add<wb::TableView>()),
          model(std::make_shared<Model>(s.rows)) {
        ctx.setPlatform(&plat);
        ctx.setAppleModifiers(false);
        theme->rule({"TableRow"}, {.padding = kRowPad});
        theme->rule({"TextField", "item-editor"}, {.padding = Insets{7, 1, 3, 1}});
        theme->rule({"TableHeader", "", {}, "section"}, {.border = kLine, .padding = kSectionPad});
        theme->rule({"TableHeader", "", wb::WidgetState::Hovered, "section"}, {.background = kHover});
        theme->rule({"TableHeader", "", wb::WidgetState::Pressed, "section"}, {.background = kPress, .backgroundMix = wb::ColorMix{}});
        theme->rule({"TableHeader", "", {}, "sortArrow"}, {.foreground = kArrow});
        ctx.setTheme(theme);
        ctx.setLayoutDirection(d);
        std::vector<TableColumn> columns;
        const Align aligns[] = {Align::Start, Align::End, Align::Center};
        for (std::size_t i = 0; i < s.widths.size(); ++i) {
            TableColumn c;
            c.id = std::string(1, static_cast<char>('a' + i));
            c.title = "T" + c.id;
            c.width = s.widths[i];
            c.minWidth = 10;
            c.align = aligns[i % 3];
            if (s.widgets) c.delegate.create = [](wb::ViewItem& item) -> wb::Widget& { return item.add<wb::Label>("x"); };
            columns.push_back(std::move(c));
        }
        table.setStretchLastColumn(false);
        table.setColumns(std::move(columns));
        table.setModel(model);
        table.body().setRowHeight(24);
        table.setSelectionMode(wb::SelectionMode::Multi).setEditable(true).setEditOnDoubleClick(true);
        table.columnMoved.connect([this](std::size_t a, std::size_t b) {
            said.push_back("moved " + std::to_string(a) + " to " + std::to_string(b));
        });
        table.columnResized.connect([this](std::size_t c) { said.push_back("resized " + std::to_string(c)); });
        table.onSortChanged([this](std::size_t c, SortOrder) { said.push_back("sorted " + std::to_string(c)); });
        table.editStarted.connect([this](ItemKey k, std::size_t c, wb::TextField&) {
            said.push_back("edits " + std::to_string(k) + "/" + std::to_string(c));
        });
        ctx.update(0);
    }
    ~Rig() { ctx.setPlatform(nullptr); }

    float width() const { return win.layoutSize().w; }
    Rect section(std::size_t c) const { return table.header().sectionRect(c); }
    float headerY() const { return table.header().bounds().center().y; }
    // Where a section starts and ends, in reading order.
    float start(std::size_t c) const { return right() ? section(c).x + section(c).w : section(c).x; }
    float end(std::size_t c) const { return right() ? section(c).x : section(c).x + section(c).w; }
    bool right() const { return table.layoutDirection() == kRtl; }
    float offset() const { return table.body().scrollOffset().x; }
    std::string order() const {
        std::string out;
        for (std::size_t i = 0; i < table.columnCount(); ++i) out += table.column(i).id;
        return out;
    }
    void pointer(PointerAction a, Vec2 p, Modifiers m = {}, PointerType t = PointerType::Mouse, int clicks = 1) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p * ctx.userScale(), 0, 1, a == PointerAction::Down ? clicks : 0, m});
        ctx.update(0);
    }
    void click(Vec2 p, Modifiers m = {}, int clicks = 1) {
        ctx.update(1);
        for (int i = 1; i <= clicks; ++i) {
            pointer(PointerAction::Down, p, m, PointerType::Mouse, i);
            pointer(PointerAction::Up, p, m);
        }
    }
    void drag(Vec2 from, Vec2 to) {
        ctx.update(1);
        pointer(PointerAction::Down, from);
        pointer(PointerAction::Move, (from + to) * 0.5f);
        pointer(PointerAction::Move, to);
        pointer(PointerAction::Up, to);
    }
    void wheel(Vec2 p, Vec2 d) {
        ctx.queueEvent(win.id(), wb::ScrollEvent{p * ctx.userScale(), d});
        ctx.update(0);
        ctx.update(1);
    }
    void key(Key k, Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void type(std::string s) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(s)});
        ctx.update(0);
    }
    void turn(LayoutDirection d) {
        ctx.setLayoutDirection(d);
        ctx.update(0);
    }
    void scrollTo(float x) {
        table.body().setScrollOffset({x, table.body().scrollOffset().y});
        ctx.update(0);
    }
    const wb::TextField* editor() const {
        for (const auto& c : table.body().children())
            if (c->tag() == "item-editor" && c->visible()) return dynamic_cast<const wb::TextField*>(c.get());
        return nullptr;
    }
    // The box of what is drawn in one colour, or with one texture, in layout units. Triangles beside the
    // window do not count: whether a section that only touches its edge is drawn is a matter of rounding.
    std::optional<Rect> drawn(Color c) { return boxOf([&](const wb::Vertex& v, wb::TextureId) { return v.color == c.packABGR(); }); }
    std::optional<Rect> drawn(wb::TextureId t) { return boxOf([&](const wb::Vertex&, wb::TextureId of) { return of == t; }); }
    std::optional<Rect> boxOf(const std::function<bool(const wb::Vertex&, wb::TextureId)>& takes) {
        const wb::DrawList& dl = ctx.paintWindow(win);
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (const wb::DrawCmd& c : dl.commands)
            for (std::uint32_t i = c.indexOffset; i + 2 < c.indexOffset + c.indexCount; i += 3) {
                const wb::Vertex* const v[] = {&dl.vertices[dl.indices[i]], &dl.vertices[dl.indices[i + 1]],
                                               &dl.vertices[dl.indices[i + 2]]};
                const auto [left, last] = std::minmax({v[0]->pos.x, v[1]->pos.x, v[2]->pos.x});
                if (!takes(*v[0], c.texture) || last < 0.02f || left > width() * ctx.userScale() - 0.02f) continue;
                x0 = std::min(x0, left), x1 = std::max(x1, last);
                for (const wb::Vertex* at : v) y0 = std::min(y0, at->pos.y), y1 = std::max(y1, at->pos.y);
            }
        if (x1 < x0) return std::nullopt;
        const float k = 1 / ctx.userScale();
        return Rect{x0 * k, y0 * k, (x1 - x0) * k, (y1 - y0) * k};
    }
    // That each cell's widget stands in its section's column, less the row's padding.
    void agree() const {
        const float before = right() ? kRowPad.right : kRowPad.left;
        int seen = 0;
        for (std::size_t row = 0; row < table.body().count(); ++row) {
            const wb::ViewItem* item = table.body().itemAt(row);
            if (!item) continue;
            std::size_t v = 0;
            for (std::size_t c = 0; c < table.columnCount(); ++c) {
                if (!table.column(c).visible) continue;
                CAPTURE(row);
                CAPTURE(c);
                REQUIRE(v < item->cells().size());
                const wb::Widget* w = item->cells()[v++].widget;
                REQUIRE(w);
                const Rect s = section(c), b = w->bounds();
                CHECK(close(b.x, s.x + before));
                CHECK(close(b.w, std::max(0.f, s.w - kRowPad.left - kRowPad.right)));
                ++seen;
            }
        }
        CHECK(seen > 0);
    }
};

// The same done to a table left to right and, reflected, to one right to left. Everything is given as for left
// to right.
struct Twins {
    Rig l, r;
    explicit Twins(const Setup& s = {}) : l(kLtr, s), r(kRtl, s) {}

    Rect across(Rect a) const { return wb::detail::mirrorIn({0, 0, l.width(), 0}, a); }
    Vec2 across(Vec2 p) const { return {l.width() - p.x, p.y}; }
    void both(const std::function<void(Rig&)>& f) {
        f(l);
        f(r);
        l.ctx.update(0);
        r.ctx.update(0);
    }
    void wait(double dt) { l.ctx.update(dt), r.ctx.update(dt); }
    void pointer(PointerAction a, Vec2 p, Modifiers m = {}, PointerType t = PointerType::Mouse) {
        l.pointer(a, p, m, t);
        r.pointer(a, across(p), m, t);
    }
    void click(Vec2 p, Modifiers m = {}, int clicks = 1) {
        l.click(p, m, clicks);
        r.click(across(p), m, clicks);
    }
    void wheel(Vec2 p, Vec2 d) {
        l.wheel(p, d);
        r.wheel(across(p), {-d.x, d.y});
    }
    void same(const std::string& when) {
        CAPTURE(when);
        CHECK(close(l.offset(), r.offset()));
        CHECK(close(l.table.body().scrollOffset().y, r.table.body().scrollOffset().y));
        CHECK(l.table.selection() == r.table.selection());
        CHECK(l.table.current() == r.table.current());
        CHECK(l.said == r.said);
        CHECK(l.model->writes == r.model->writes);
        CHECK(l.model->reads == r.model->reads);
        CHECK(l.order() == r.order());
        CHECK(l.table.sortColumn() == r.table.sortColumn());
        CHECK(l.table.header().cursor() == r.table.header().cursor());
        for (std::size_t c = 0; c < l.table.columnCount(); ++c) {
            CAPTURE(c);
            CHECK(l.table.column(c).visible == r.table.column(c).visible);
            CHECK(close(l.table.column(c).width, r.table.column(c).width));
            CHECK(close(l.table.displayedColumnWidth(c), r.table.displayedColumnWidth(c)));
            if (!l.table.column(c).visible) continue;
            const Rect want = across(l.section(c)), have = r.section(c);
            CHECK_MESSAGE(near(want, have), show(have) << ", not " << show(want));
        }
        const wb::TextField *a = l.editor(), *b = r.editor();
        REQUIRE(static_cast<bool>(a) == static_cast<bool>(b));
        if (a) {
            CHECK_MESSAGE(near(across(a->bounds()), b->bounds()), show(across(a->bounds())) << " against " << show(b->bounds()));
            CHECK(a->text() == b->text());
        }
        const float pixel = l.ctx.userScale() == 1 ? 0.05f : 1.1f / l.ctx.userScale();
        const auto compare = [&](auto what, const char* name) {
            CAPTURE(name);
            // Inside the window: of an arrow at its edge the half that is outside may be left out in one of the two.
            const auto inside = [](Rig& f, std::optional<Rect> box) {
                if (box) box = box->intersect({0, box->y, f.width(), box->h});
                return box;
            };
            const auto x = inside(l, l.drawn(what)), y = inside(r, r.drawn(what));
            REQUIRE(x.has_value() == y.has_value());
            if (x) CHECK_MESSAGE(near(across(*x), *y, pixel), show(across(*x)) << " against " << show(*y));
        };
        compare(kArrow, "the sort arrow");
        compare(kHover, "the hovered section");
        compare(kPress, "the pressed section");
        compare(kLine, "the lines between sections");
        compare(kIcon, "the icons");
    }
};

// A part of a unit, another one each time: the way between two such points is no whole number, or rounding would
// say on which side of a limit it is.
float partOfUnit(std::mt19937& rng) { return 0.05f + static_cast<float>(rng() % 89989) / 100000; }

void useAtRandom(float scale, unsigned seeds, bool fractions) {
    for (unsigned seed = 0; seed < seeds; ++seed) {
        CAPTURE(seed);
        std::mt19937 rng(seed);
        Setup s;
        if (seed % 2) s.widths = {150, 90, 210, 130, 60};
        if (fractions)
            for (float& w : s.widths) w += 0.3f;
        s.rows = seed % 3 ? 40 : 5;
        Twins t(s);
        t.both([&](Rig& f) {
            f.ctx.setUserScale(scale);
            f.table.setStretchLastColumn(seed % 4 == 3);
        });
        t.same("at first");
        const auto part = [&] { return (static_cast<float>(rng() % 997) + 0.37f) / 998; };
        // Never on an edge: a box holds its left edge, and not the right one, its reflection.
        const auto across = [&] {
            const float x = std::floor(part() * t.l.width());
            return x + partOfUnit(rng);
        };
        const auto inHeader = [&] { return Vec2{across(), t.l.headerY()}; };
        const auto inBody = [&] {
            const Rect b = t.l.table.body().bounds();
            const float x = across();
            return Vec2{x, b.y + part() * b.h};
        };
        const Key keys[] = {Key::Left, Key::Right, Key::Up, Key::Down, Key::Tab, Key::Enter, Key::Escape, Key::F2, Key::Home, Key::End};
        for (int step = 0; step < 60; ++step) {
            const unsigned what = rng() % 16;
            const std::size_t column = rng() % t.l.table.columnCount(), other = rng() % t.l.table.columnCount();
            const auto amount = static_cast<float>(rng() % 200);
            const std::string name = "step " + std::to_string(step) + " of kind " + std::to_string(what);
            const Vec2 p = inHeader(), q = inHeader(), b = inBody();
            switch (what) {
            case 0: t.click(p); break;
            case 1: case 2: case 3: {  // a column moved, or resized
                const bool finger = what == 3;
                const PointerType kind = finger ? PointerType::Touch : PointerType::Mouse;
                Vec2 from = p;
                if (what == 2 && t.l.table.column(column).visible) from.x = t.l.end(column) + partOfUnit(rng);
                t.wait(1);
                t.pointer(PointerAction::Down, from, {}, kind);
                if (finger) t.wait(rng() % 2 ? 1 : 0.01);
                t.pointer(PointerAction::Move, (from + q) * 0.5f, {}, kind);
                t.same(name + ", half way");
                t.pointer(PointerAction::Move, q, {}, kind);
                t.wait(0.05);
                t.wait(0.05);
                t.same(name + ", held");
                if (rng() % 5 == 0) t.both([](Rig& f) { f.key(Key::Escape); });
                t.pointer(PointerAction::Up, q, {}, kind);
                break;
            }
            case 4: t.click(p, {}, 2); break;
            case 5: t.wheel(b, {static_cast<float>(rng() % 7) - 3, static_cast<float>(rng() % 5) - 2}); break;
            case 6: t.click(b, {.ctrl = rng() % 2 == 0}); break;
            case 7: t.click(b, {}, 2); break;
            case 8: {
                const Key k = keys[rng() % std::size(keys)];
                const Modifiers m{.shift = rng() % 2 == 0};
                t.l.key(k, m);
                t.r.key(wb::detail::sided(k, true), m);
                break;
            }
            case 9:
                t.both([&](Rig& f) { f.win.resize({240 + amount, 300}); });
                t.pointer(PointerAction::Move, {5, 295});  // the pointer stays where it was, which is no reflection now
                break;
            case 10: t.both([&](Rig& f) { f.table.setColumnWidth(column, 5 + amount); }); break;
            case 11: t.both([&](Rig& f) { f.table.setColumnVisible(column, amount < 100); }); break;
            case 12: t.both([&](Rig& f) { f.table.moveColumn(column, other); }); break;
            case 13: t.both([&](Rig& f) { f.scrollTo(amount * 2.3f); }); break;
            case 14: t.both([&](Rig& f) { f.table.beginEdit(static_cast<ItemKey>(other), column); }); break;
            default:
                t.both([&](Rig& f) {
                    f.table.setScrollbarGutter(amount < 60 ? ScrollbarGutter::Auto
                                               : amount < 120 ? ScrollbarGutter::StableBothEdges : ScrollbarGutter::Overlay);
                    f.table.setColumnSizing(column, amount < 50 ? ColumnSizing::Stretch : ColumnSizing::Fixed);
                });
                break;
            }
            t.same(name);
        }
    }
}

}  // namespace

// --- everything at once ---

TEST_CASE("table mirror: a table used at random is the reflection") { useAtRandom(1, 6, false); }
TEST_CASE("table mirror: a table of fractional widths and scales used at random") {
    useAtRandom(1, 2, true);
    useAtRandom(1.25f, 2, true);
    useAtRandom(1.5f, 2, false);
}

// --- where the columns are ---

TEST_CASE("table mirror: the first column is at the right") {
    Rig f(kRtl);
    const float h = f.table.header().bounds().h;
    CHECK(near(f.section(0), {300, 0, 100, h}));
    CHECK(near(f.section(1), {200, 0, 100, h}));
    CHECK(near(f.section(3), {0, 0, 100, h}));
    // Narrower than the view: the room left over is at the left.
    f.table.setColumnVisible(2, false);
    f.ctx.update(0);
    CHECK(near(f.section(0), {300, 0, 100, h}));
    CHECK(near(f.section(3), {100, 0, 100, h}));
    CHECK(f.section(2) == Rect{});
    f.table.setStretchLastColumn(true);
    f.ctx.update(0);
    CHECK(near(f.section(3), {0, 0, 200, h}));
    f.win.resize({500, 300});
    f.ctx.update(0);
    CHECK(near(f.section(0), {400, 0, 100, h}));
}

TEST_CASE("table mirror: header and rows agree over random scrolls, column changes and resizes") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d, {.widths = {150, 90, 210, 130.4f}, .widgets = true});
        f.agree();
        std::mt19937 rng(7);
        for (int i = 0; i < 300; ++i) {
            CAPTURE(i);
            const auto amount = static_cast<float>(rng() % 300);
            const std::size_t column = rng() % 4, other = rng() % 4;
            switch (rng() % 7) {
            case 0: case 1: f.scrollTo(amount * 1.37f); break;
            case 2: f.table.setColumnWidth(column, 30 + amount); break;
            case 3: f.table.moveColumn(column, other); break;
            case 4: f.table.setColumnVisible(column, column == 0 || amount < 200); break;
            case 5: f.win.resize({200 + amount, 300}); break;
            default:
                f.table.setScrollbarGutter(amount < 100   ? ScrollbarGutter::Auto
                                           : amount < 200 ? ScrollbarGutter::StableBothEdges
                                                          : ScrollbarGutter::Overlay);
                break;
            }
            f.ctx.update(0);
            f.agree();
        }
    }
}

TEST_CASE("table mirror: header and rows agree while the scroll is animated and pulled past its ends") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d, {.widths = {250, 190, 210, 130}, .widgets = true});
        f.table.body().scrollTo({300, 0}, wb::ScrollAnimation{});
        bool between = false;
        for (int i = 0; i < 40; ++i) {
            f.ctx.update(0.02);
            between = between || (f.offset() > 1 && f.offset() < 299);
            f.agree();
        }
        CHECK(between);
        CHECK(f.offset() == Approx(300));
        f.scrollTo(0);
        f.theme->rule({"TableBody"}, {.overscroll = wb::Overscroll::Bounce});
        f.ctx.setTheme(f.theme);
        f.ctx.update(1);
        const float home = f.start(0), away = d == kRtl ? -1.f : 1.f;
        f.pointer(PointerAction::Down, {200, 150}, {}, PointerType::Touch);
        f.pointer(PointerAction::Move, {200 + away * 40, 150}, {}, PointerType::Touch);
        f.pointer(PointerAction::Move, {200 + away * 90, 150}, {}, PointerType::Touch);
        CHECK(f.table.body().overscroll().x < 0);
        CHECK((f.start(0) - home) * away > 5);  // the header went along
        f.agree();
        f.pointer(PointerAction::Up, {200 + away * 90, 150}, {}, PointerType::Touch);
    }
}

TEST_CASE("table mirror: a vertical scrollbar's room is at the left, under the header") {
    Rig f(kRtl);
    f.table.setScrollbarGutter(ScrollbarGutter::Stable);
    f.table.setStretchLastColumn(true);
    f.table.setColumnWidth(3, 20);
    f.ctx.update(0);
    CHECK(f.section(0).x + f.section(0).w == Approx(400));
    CHECK(f.section(3).x > 4);  // the last column ends beside the bar
    CHECK(f.section(3).x == Approx(400 - f.table.body().contentViewportSize().w));
}

// --- resizing ---

TEST_CASE("table mirror: a column is resized by its left edge") {
    Rig f(kRtl);
    const Vec2 edge{f.section(1).x + 1, f.headerY()};
    CHECK(edge.x == Approx(201));
    f.pointer(PointerAction::Move, edge);
    CHECK(f.table.header().cursor() == wb::PlatformBackend::Cursor::ResizeH);
    f.pointer(PointerAction::Down, edge);
    f.pointer(PointerAction::Move, edge + Vec2{-30, 0});
    CHECK(f.table.column(1).width == Approx(130));
    CHECK(near(f.section(1), {170, 0, 130, f.section(1).h}));  // its right edge stays
    f.pointer(PointerAction::Move, edge + Vec2{40, 0});
    CHECK(f.table.column(1).width == Approx(60));
    f.pointer(PointerAction::Move, edge + Vec2{150, 0});
    CHECK(f.table.column(1).width == Approx(10));  // its least
    f.pointer(PointerAction::Up, edge + Vec2{150, 0});
    CHECK(f.said == std::vector<std::string>{"resized 1"});
    // The first column's right edge is no handle.
    f.pointer(PointerAction::Move, {398, f.headerY()});
    CHECK(f.table.header().cursor() == wb::PlatformBackend::Cursor::Arrow);
}

TEST_CASE("table mirror: a double click on a column's left edge fits it") {
    Rig l(kLtr), r(kRtl);
    for (Rig* f : {&l, &r}) f->click({f->end(1), f->headerY()}, {}, 2);
    CHECK(r.said == std::vector<std::string>{"resized 1"});
    CHECK(r.table.column(1).width != Approx(100));
    CHECK(r.table.column(1).width == Approx(l.table.column(1).width));
}

TEST_CASE("table mirror: a column widened in a table scrolled to its end keeps its place") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d, {.widths = {200, 150, 180, 170}});
        f.scrollTo(1000);
        CHECK(f.offset() == Approx(300));
        const float start = f.start(2), out = d == kRtl ? -1.f : 1.f;
        const Vec2 edge{f.end(2), f.headerY()};
        f.pointer(PointerAction::Down, edge);
        for (const float by : {10.f, 35.f, 20.f}) {
            f.pointer(PointerAction::Move, edge + Vec2{out * by, 0});
            CHECK(f.table.column(2).width == Approx(180 + by));
            CHECK(f.start(2) == Approx(start));
            CHECK(f.end(2) == Approx(edge.x + out * by));  // under the pointer
        }
        f.pointer(PointerAction::Up, edge + Vec2{out * 20, 0});
    }
}

// --- moving and sorting ---

TEST_CASE("table mirror: a column is dragged to where it is dropped") {
    Rig f(kRtl);
    const float y = f.headerY();
    f.ctx.update(1);
    f.pointer(PointerAction::Down, {350, y});
    f.pointer(PointerAction::Move, {330, y});
    f.pointer(PointerAction::Move, {140, y});
    const auto box = f.drawn(kPress);
    REQUIRE(box);
    CHECK(box->x == Approx(90));  // it follows the pointer
    f.pointer(PointerAction::Up, {140, y});
    CHECK(f.order() == "bcad");  // past the centre of b, and of c
    CHECK(f.said == std::vector<std::string>{"moved 0 to 2"});
    f.drag({50, y}, {390, y});
    CHECK(f.order() == "dbca");
}

TEST_CASE("table mirror: a column drag held at an edge scrolls the table that way") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d, {.widths = {200, 150, 180, 170}});
        const float y = f.headerY();
        const float far = d == kRtl ? 5.f : 395.f, home = d == kRtl ? 395.f : 5.f;
        const float from = d == kRtl ? 300.f : 100.f;
        f.ctx.update(1);
        f.pointer(PointerAction::Down, {from, y});
        f.pointer(PointerAction::Move, {(from + far) * 0.5f, y});
        f.pointer(PointerAction::Move, {far, y});
        for (int i = 0; i < 120; ++i) {
            f.ctx.update(1.0 / 60);
            const auto box = f.drawn(kPress);
            REQUIRE(box);
            CHECK(std::abs(box->center().x - far) <= 1);  // held by its middle
        }
        CHECK(f.offset() == Approx(300));
        f.pointer(PointerAction::Move, {home, y});
        for (int i = 0; i < 120; ++i) f.ctx.update(1.0 / 60);
        CHECK(f.offset() == Approx(0));
        f.key(Key::Escape);
        f.pointer(PointerAction::Up, {home, y});
        CHECK(f.said.empty());
    }
}

TEST_CASE("table mirror: a finger's swipe on the header takes the columns along") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d, {.widths = {200, 150, 180, 170}});
        f.scrollTo(100);
        const float y = f.headerY();
        const float at = f.section(1).x;
        f.pointer(PointerAction::Down, {200, y}, {}, PointerType::Touch);
        for (const float by : {-60.f, 70.f, 30.f}) {
            f.pointer(PointerAction::Move, {200 + by, y}, {}, PointerType::Touch);
            CHECK(f.section(1).x == Approx(at + by));
        }
        f.pointer(PointerAction::Up, {230, y}, {}, PointerType::Touch);
        CHECK(f.said.empty());
    }
}

TEST_CASE("table mirror: the sort arrow is at the section's left and points up and down as ever") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d);
        for (const bool down : {false, true}) {
            f.click(f.section(1).center());
            f.pointer(PointerAction::Move, {200, 290});
            CHECK(f.table.sortColumn() == std::size_t{1});
            const auto box = f.drawn(kArrow);
            REQUIRE(box);
            // The padding's right side is the end's, 5 wide.
            CHECK(std::abs(box->center().x - (d == kRtl ? 200 + 5 + 4 : 200 - 5 - 4)) < 0.6f);
            float middle = 0, ends = 0;
            int m = 0, e = 0;
            for (const wb::Vertex& v : f.ctx.paintWindow(f.win).vertices)
                if (v.color == kArrow.packABGR())
                    std::abs(v.pos.x - box->center().x) < 1.5f ? (middle += v.pos.y, ++m) : (ends += v.pos.y, ++e);
            REQUIRE(m > 0);
            REQUIRE(e > 0);
            CHECK((middle / static_cast<float>(m) > ends / static_cast<float>(e)) == down);
        }
    }
}

// --- cells ---

TEST_CASE("table mirror: a double click edits the cell under it") {
    for (const LayoutDirection d : kBoth)
        for (const float x : {0.f, 90.f}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(x);
            Rig f(d, {.widths = {100, 100, 100, 100}, .window = {x > 0 ? 310.f : 400.f, 300}});
            f.scrollTo(x);
            CHECK(f.offset() == Approx(x));
            for (std::size_t c = 0; c < 4; ++c) {
                CAPTURE(c);
                const Rect s = f.section(c).intersect({0, 0, f.width(), 300});
                if (s.w < 50) continue;
                f.said.clear();
                f.click({s.center().x, f.table.body().itemRect(1).center().y}, {}, 2);
                CHECK(f.said == std::vector<std::string>{"edits 1/" + std::to_string(c)});
                REQUIRE(f.editor());
                const Rect e = f.editor()->bounds(), cell = f.section(c);
                CHECK(e.x >= cell.x - 0.01f);
                CHECK(e.x + e.w <= cell.x + cell.w + 0.01f);
                CHECK(e.w > 60);
                f.type("new");
                f.key(Key::Enter);
                REQUIRE(!f.model->writes.empty());
                CHECK(f.model->writes.back() == "1/" + std::to_string(c) + "=new");
            }
        }
}

TEST_CASE("table mirror: a double click at the far left of a table edits the last column") {
    Rig f(kRtl);
    f.click({50, f.table.body().itemRect(0).center().y}, {}, 2);
    CHECK(f.said == std::vector<std::string>{"edits 0/3"});
    REQUIRE(f.editor());
    CHECK(f.editor()->bounds().x < 20);
    CHECK(f.editor()->bounds().w > 60);
}

TEST_CASE("table mirror: Tab goes to the next cell in reading order and shows it") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d, {.widths = {200, 150, 180, 170}});
        const auto shown = [&](std::size_t c) {
            CAPTURE(c);
            const Rect s = f.section(c);
            CHECK(s.x >= -0.01f);
            CHECK(s.x + s.w <= 400.01f);
            REQUIRE(f.editor());
            CHECK(f.editor()->bounds().center().x > s.x);
            CHECK(f.editor()->bounds().center().x < s.x + s.w);
        };
        REQUIRE(f.table.beginEdit(0, 0));
        f.ctx.update(0);
        for (std::size_t c = 0; c < 4; ++c) {
            shown(c);
            f.key(Key::Tab);
        }
        shown(0);  // of the next row
        CHECK(f.said.back() == "edits 1/0");
        f.key(Key::Tab, {.shift = true});
        shown(3);
        CHECK(f.said.back() == "edits 0/3");
        for (std::size_t c = 3; c-- > 0;) {
            f.key(Key::Tab, {.shift = true});
            shown(c);
        }
    }
}

TEST_CASE("table mirror: Left and Right scroll a wide table the way they point") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d, {.widths = {200, 150, 180, 170}});
        f.click({200, 100});
        const auto current = f.table.current();
        const Key on = d == kRtl ? Key::Left : Key::Right, back = d == kRtl ? Key::Right : Key::Left;
        f.key(back);
        CHECK(f.offset() == 0);
        f.key(on);
        const float line = f.offset();
        CHECK(line > 0);
        f.key(on);
        CHECK(f.offset() == Approx(2 * line));  // once for each press
        f.key(back);
        CHECK(f.offset() == Approx(line));
        CHECK(f.table.current() == current);
    }
}

TEST_CASE("table mirror: columns narrower than their padding show the same part of their icon") {
    Twins t({.widths = {20, 27, 12, 40}});
    t.same("narrow");
}

// --- saved layouts ---

TEST_CASE("table mirror: widths and order saved in one direction load in the other") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig from(d), to(d == kRtl ? kLtr : kRtl);
        from.drag({from.end(0), from.headerY()}, {from.end(0) + (d == kRtl ? -40.f : 40.f), from.headerY()});
        from.drag(from.section(0).center(), {from.section(2).center().x + (d == kRtl ? -5.f : 5.f), from.headerY()});
        from.click(from.section(1).center());
        const wb::TableLayoutState saved = from.table.layoutState();
        CHECK(from.order() == "bcad");
        CHECK(saved.columns[2].width == Approx(140));
        to.table.restoreLayoutState(saved);
        to.ctx.update(0);
        CHECK(to.table.layoutState() == saved);
        for (std::size_t c = 0; c < 4; ++c)
            CHECK(near(to.section(c), wb::detail::mirrorIn({0, 0, 400, 0}, from.section(c))));
    }
}

// --- the direction changes under way ---

TEST_CASE("table mirror: a table turned round while scrolled and edited keeps both") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        const LayoutDirection other = d == kRtl ? kLtr : kRtl;
        Rig f(d, {.widths = {200, 150, 180, 170}});
        f.scrollTo(130);
        REQUIRE(f.table.beginEdit(1, 1));
        f.ctx.update(0);
        f.type("half");
        const float offset = f.offset();
        const Rect was = f.editor()->bounds(), column = f.section(1);
        f.turn(other);
        CHECK(f.offset() == Approx(offset));
        CHECK(near(f.section(1), wb::detail::mirrorIn({0, 0, 400, 0}, column)));
        REQUIRE(f.editor());
        CHECK(near(f.editor()->bounds(), wb::detail::mirrorIn({0, 0, 400, 0}, was)));
        CHECK(f.editor()->text() == "half");
    }
}

TEST_CASE("table mirror: a table turned round while a column is resized goes on from its width") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d);
        const float out = d == kRtl ? -1.f : 1.f, y = f.headerY();
        const float x = f.end(1);
        f.pointer(PointerAction::Down, {x, y});
        f.pointer(PointerAction::Move, {x + out * 30, y});
        CHECK(f.table.column(1).width == Approx(130));
        f.turn(d == kRtl ? kLtr : kRtl);
        CHECK(f.table.column(1).width == Approx(130));
        f.pointer(PointerAction::Move, {x + out * 30, y});
        CHECK(f.table.column(1).width == Approx(130));
        f.pointer(PointerAction::Move, {x + out * 30 - out * 15, y});  // the other way widens it now
        CHECK(f.table.column(1).width == Approx(145));
        f.key(Key::Escape);
        CHECK(f.table.column(1).width == Approx(100));
        f.pointer(PointerAction::Up, {x, y});
    }
}

TEST_CASE("table mirror: a table turned round while a column is dragged keeps it under the pointer") {
    for (const LayoutDirection d : kBoth)
        for (const float offset : {0.f, 60.f}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(offset);
            Rig f(d, {.widths = {100, 120, 100, 180}});
            f.scrollTo(offset);
            const float out = d == kRtl ? -1.f : 1.f, y = f.headerY();
            const float grab = f.start(1) + out * 30;
            f.ctx.update(1);
            f.pointer(PointerAction::Down, {grab, y});
            f.pointer(PointerAction::Move, {grab + out * 10, y});
            f.pointer(PointerAction::Move, {200, y});
            f.scrollTo(offset + 35);  // under the held column
            f.pointer(PointerAction::Move, {200, y});
            const auto before = f.drawn(kPress);
            REQUIRE(before);
            CHECK(std::abs((out > 0 ? before->x : before->x + before->w) + out * 30 - 200) <= 1);
            f.turn(d == kRtl ? kLtr : kRtl);
            const auto after = f.drawn(kPress);  // before the pointer moves again
            REQUIRE(after);
            CHECK(std::abs((out > 0 ? after->x + after->w : after->x) - out * 30 - 200) <= 1);
            f.pointer(PointerAction::Move, {190, y});
            const auto moved = f.drawn(kPress);
            REQUIRE(moved);
            CHECK(moved->x == Approx(after->x - 10));
            f.key(Key::Escape);
            f.pointer(PointerAction::Up, {190, y});
            CHECK(f.order() == "abcd");
        }
}

TEST_CASE("table mirror: a table turned round during a swipe on its header goes on from there") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig f(d, {.widths = {200, 150, 180, 170}});
        f.scrollTo(100);
        const float y = f.headerY();
        f.pointer(PointerAction::Down, {200, y}, {}, PointerType::Touch);
        f.pointer(PointerAction::Move, {220, y}, {}, PointerType::Touch);
        f.pointer(PointerAction::Move, {240, y}, {}, PointerType::Touch);
        const float offset = f.offset();
        f.turn(d == kRtl ? kLtr : kRtl);
        CHECK(f.offset() == Approx(offset));
        const float at = f.section(1).x;
        f.pointer(PointerAction::Move, {225, y}, {}, PointerType::Touch);
        CHECK(f.section(1).x == Approx(at - 15));
        f.pointer(PointerAction::Up, {225, y}, {}, PointerType::Touch);
    }
}

TEST_CASE("table mirror: a pressed section still sorts after a turn only when it is under the pointer") {
    Rig f(kLtr, {.widths = {100, 200, 100}});
    f.pointer(PointerAction::Down, {200, f.headerY()});
    f.turn(kRtl);
    f.pointer(PointerAction::Move, {201, f.headerY()});  // no drag: it hardly moved
    CHECK(near(*f.drawn(kPress), {100, 0, 200, f.drawn(kPress)->h}, 0.6f));
    f.pointer(PointerAction::Up, {201, f.headerY()});
    CHECK(f.said == std::vector<std::string>{"sorted 1"});
    f.said.clear();
    f.pointer(PointerAction::Down, {50, f.headerY()});
    f.turn(kLtr);
    f.pointer(PointerAction::Up, {50, f.headerY()});
    CHECK(f.said.empty());
}

TEST_CASE("table mirror: a table turned round under a resting pointer lights no other section") {
    Rig f(kLtr, {.widths = {100, 80, 100}});
    f.pointer(PointerAction::Move, {50, f.headerY()});
    REQUIRE(f.drawn(kHover));
    f.turn(kRtl);
    CHECK_FALSE(f.drawn(kHover));  // the pointer is beside the columns now
    f.pointer(PointerAction::Move, {350, f.headerY()});
    REQUIRE(f.drawn(kHover));
    CHECK(f.drawn(kHover)->x == Approx(300));
    f.pointer(PointerAction::Move, {f.section(0).x, f.headerY()});
    CHECK(f.table.header().cursor() == wb::PlatformBackend::Cursor::ResizeH);
    f.turn(kLtr);
    CHECK(f.table.header().cursor() == wb::PlatformBackend::Cursor::Arrow);
}

TEST_CASE("table mirror: what the pointer holds in the header stays under it when the window is resized") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        const float out = d == kRtl ? -1.f : 1.f;
        SUBCASE("a column's edge") {
            Rig f(d, {.widths = {100, 120, 100, 180}});
            const float y = f.headerY();
            float at = f.end(1);
            f.pointer(PointerAction::Down, {at, y});
            for (const float width : {520.f, 330.f, 450.f}) {
                CAPTURE(width);
                f.win.resize({width, 300});
                f.ctx.update(0);
                f.pointer(PointerAction::Move, {at += out * 5, y});
                CHECK(f.end(1) == Approx(at));
            }
            f.pointer(PointerAction::Up, {at, y});
            CHECK(f.said == std::vector<std::string>{"resized 1"});
        }
        SUBCASE("a column") {
            Rig f(d, {.widths = {100, 120, 100, 180}});
            const float y = f.headerY();
            const float grab = f.start(1) + out * 30;
            f.pointer(PointerAction::Down, {grab, y});
            f.pointer(PointerAction::Move, {200, y});
            for (const float width : {520.f, 420.f, 480.f}) {
                CAPTURE(width);
                f.win.resize({width, 300});
                f.ctx.update(0);
                for (const float x : {200.f, 205.f}) {  // before the pointer moves again, and after
                    if (x != 200) f.pointer(PointerAction::Move, {x, y});
                    const auto box = f.drawn(kPress);
                    REQUIRE(box);
                    CHECK(std::abs((out > 0 ? box->x : box->x + box->w) + out * 30 - x) <= 1);
                }
                f.pointer(PointerAction::Move, {200, y});
            }
            f.key(Key::Escape);
            f.pointer(PointerAction::Up, {200, y});
            CHECK(f.order() == "abcd");
        }
        SUBCASE("the columns, by a finger") {
            Rig f(d, {.widths = {200, 150, 180, 170, 200, 200}});
            f.scrollTo(300);
            const float y = f.headerY();
            f.pointer(PointerAction::Down, {200, y}, {}, PointerType::Touch);
            f.pointer(PointerAction::Move, {240, y}, {}, PointerType::Touch);
            const float held = f.section(2).x - 240;
            for (const float width : {520.f, 420.f, 480.f}) {
                CAPTURE(width);
                f.win.resize({width, 300});
                f.ctx.update(0);
                f.pointer(PointerAction::Move, {230, y}, {}, PointerType::Touch);
                CHECK(f.section(2).x - 230 == Approx(held));
            }
            f.pointer(PointerAction::Up, {230, y}, {}, PointerType::Touch);
        }
    }
}

TEST_CASE("table mirror: a turn that hides the dragged column ends the press") {
    for (const LayoutDirection d : kBoth)
        for (const bool dragged : {true, false}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(dragged);
            const LayoutDirection other = d == kRtl ? kLtr : kRtl;
            Rig f(d, {.widths = {100, 120, 100, 80}});
            const float y = f.headerY(), at = f.section(1).center().x;
            f.pointer(PointerAction::Down, {at, y});
            if (dragged) f.pointer(PointerAction::Move, {at + 20, y});
            f.table.setColumnVisible(1, false);
            f.turn(other);
            f.table.setColumnVisible(1, true);
            f.ctx.update(0);
            CHECK_FALSE(f.drawn(kPress));  // no longer held when it is back
            const float away = f.section(3).center().x;
            f.pointer(PointerAction::Move, {away, y});
            CHECK_FALSE(f.drawn(kPress));
            f.pointer(PointerAction::Up, {away, y});
            CHECK(f.order() == "abcd");
            CHECK(f.said.empty());
        }
}

TEST_CASE("table mirror: a row with a direction of its own keeps its cells under the header") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        const Setup setup{.widths = {100, 120, 60, 80}};
        Rig plain(d, setup), own(d, setup);
        own.table.body().itemAt(2)->setLayoutDirection(d == kRtl ? kLtr : kRtl);
        own.ctx.update(0);
        const wb::DrawList a = plain.ctx.paintWindow(plain.win), b = own.ctx.paintWindow(own.win);
        REQUIRE(a.vertices.size() == b.vertices.size());
        std::size_t moved = 0;
        for (std::size_t i = 0; i < a.vertices.size(); ++i)
            moved += a.vertices[i].pos == b.vertices[i].pos && a.vertices[i].uv == b.vertices[i].uv ? 0u : 1u;
        CHECK(moved == 0);
        // A cell's widget stands in the cell too.
        Setup widgets = setup;
        widgets.widgets = true;
        Rig w(d, widgets);
        wb::ViewItem& row = *w.table.body().itemAt(2);
        row.setLayoutDirection(d == kRtl ? kLtr : kRtl);
        w.ctx.update(0);
        for (std::size_t c = 0; c < row.cells().size(); ++c) {
            CAPTURE(c);
            REQUIRE(row.cells()[c].widget);
            const Rect in = row.cells()[c].widget->bounds(), other = w.table.body().itemAt(1)->cells()[c].widget->bounds();
            CHECK(in.x == other.x);
            CHECK(in.w == other.w);
        }
    }
}

// --- costs ---

TEST_CASE("table mirror: a table of a million rows is read no more from the right") {
    std::vector<std::size_t> reads;
    for (const LayoutDirection d : kBoth) {
        Rig f(d, {.widths = {200, 150, 180, 170}, .rows = 1000000});
        f.table.body().focus();
        f.model->reads = 0;
        for (const Key k : {Key::Down, Key::End, Key::PageUp, Key::Left, Key::Right, Key::Home}) f.key(k);
        const std::size_t before = f.model->reads;
        for (int i = 0; i < 20; ++i) {
            f.scrollTo(static_cast<float>(i) * 13);
            f.ctx.paintWindow(f.win);
        }
        CHECK(f.model->reads == before);  // a sideways scroll reads nothing
        f.drag({f.end(1), f.headerY()}, {f.end(1) + 20, f.headerY()});
        reads.push_back(f.model->reads);
        CHECK(f.model->reads < 2000);
    }
    CHECK(reads[0] == reads[1]);
}
