// Lists, grids and trees in a right-to-left layout: that places, hits, keys, drops and editors are the
// reflection of the left-to-right ones over random use, and what the mirror test (test_mirror.cpp) does
// not compare: arrows, switches of the direction under way, and costs.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "mirror.hpp"
#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

// Never inlined, so gcc -O3 does not devirtualize speculatively (see tests/core/test_hud.cpp).
#if defined(__GNUC__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

namespace {

using doctest::Approx;
using wb::Color;
using wb::DropPosition;
using wb::GamepadButton;
using wb::GridView;
using wb::Insets;
using wb::ItemKey;
using wb::Key;
using wb::LayoutDirection;
using wb::ListView;
using wb::Modifiers;
using wb::PointerAction;
using wb::PointerType;
using wb::Rect;
using wb::ScrollbarGutter;
using wb::SelectionMode;
using wb::TreeView;
using wb::Vec2;
using Keys = std::vector<ItemKey>;

constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;
constexpr LayoutDirection kBoth[] = {kLtr, kRtl};
constexpr Modifiers kShift{.shift = true}, kCtrl{.ctrl = true};
// Colours that only the part they are for has.
constexpr Color kMarker{201, 11, 21, 255}, kMarquee{31, 202, 41, 255}, kArrow{51, 61, 203, 255};
constexpr Insets kRowPad{18, 2, 6, 4}, kGridPad{20, 8, 6, 10};
constexpr wb::TextureId kIcon{77}, kPicture{78};

bool close(float a, float b, float by = 0.02f) { return std::abs(a - b) <= by; }
bool near(Rect a, Rect b, float by = 0.02f) {
    return close(a.x, b.x, by) && close(a.y, b.y, by) && close(a.w, b.w, by) && close(a.h, b.h, by);
}
std::string show(Rect r) {
    return "{" + std::to_string(r.x) + ", " + std::to_string(r.y) + ", " + std::to_string(r.w) + ", " +
           std::to_string(r.h) + "}";
}
Keys keysOf(const wb::ItemSelection& s) {
    Keys out;
    for (const auto& r : s.ranges())
        for (ItemKey k = r.first; k <= r.last; ++k) out.push_back(k);
    return out;
}
std::string describe(const std::optional<DropPosition>& p) {
    if (!p) return "none";
    return std::string(p->kind == DropPosition::Kind::Between ? "between" : "on") + " " + std::to_string(p->parent) +
           "/" + std::to_string(p->index) + "/" + std::to_string(p->item);
}

struct Model : wb::StringListModel {
    explicit Model(std::size_t n) : StringListModel(names(n)) {}
    static std::vector<std::string> names(std::size_t n) {
        std::vector<std::string> v;
        for (std::size_t i = 0; i < n; ++i) v.push_back("Row " + std::to_string(i));
        return v;
    }
    std::optional<wb::Icon> icon(std::size_t row, std::size_t) const override {
        if (row % 2) return std::nullopt;
        return wb::Icon{.texture = kIcon, .size = {16, 16}, .monochrome = false};
    }
};

// A list and a tree wider than their viewport, with rows of mixed widths and places.
template <class View>
struct Wide : View {
    Wide() { this->setDirections(true, true); }
    WB_TEST_NOINLINE wb::Size contentExtent(wb::Size v) const override {
        return {std::max(v.w, 700.f), View::contentExtent(v).h};
    }
    WB_TEST_NOINLINE Rect itemBox(std::size_t i, Rect cb) const override {
        Rect r = View::itemBox(i, cb);
        r.x += static_cast<float>(i % 3) * 10;
        r.w = 250 + static_cast<float>((i * 137) % 400);
        return r;
    }
};

// A 400 x 300 window filled by one view.
template <class View>
struct Rig {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    std::shared_ptr<wb::Theme> theme = std::make_shared<wb::Theme>(*wb::themes::dark());
    wb::Window& win;
    View& view;
    std::shared_ptr<Model> model;
    std::shared_ptr<wb::TreeStore> store;
    std::vector<ItemKey> ids;
    std::vector<std::string> drops;

    explicit Rig(LayoutDirection d, std::size_t n = 40, wb::Size size = {400, 300})
        : win(ctx.createWindow({.size = size})), view(win.root().template add<View>()), model(std::make_shared<Model>(n)) {
        ctx.setPlatform(&plat);
        ctx.setAppleModifiers(false);
        for (const char* row : {"ListRow", "TreeRow", "GridCell"}) theme->rule({row}, {.padding = kRowPad});
        theme->rule({"GridView"}, {.padding = kGridPad});
        theme->rule({"TreeRow", "", {}, "branch"}, {.foreground = kArrow});
        for (const char* v : {"ListView", "TreeView", "GridView"})
            theme->rule({v, "", {}, "dropIndicator"}, {.background = kMarker, .border = kMarker});
        theme->rule({"GridView", "", {}, "marquee"}, {.background = kMarquee, .border = kMarquee});
        ctx.setTheme(theme);
        ctx.setLayoutDirection(d);
        if constexpr (std::is_base_of_v<TreeView, View>) {
            store = std::make_shared<wb::TreeStore>();
            for (std::size_t i = 0; i < n; ++i) {
                // Every third item goes under the one before it.
                const ItemKey parent = i % 3 == 2 ? ids.back() : i % 9 == 4 ? ids.front() : wb::kRootItem;
                ids.push_back(store->add(parent, "Item " + std::to_string(i)));
            }
            view.setModel(store);
        } else {
            view.setModel(model);
        }
        view.setRowHeight(24);
        view.setSelectionMode(SelectionMode::Multi).setDragEnabled(true).setDropEnabled(true).setEditable(true);
        view.onDropped([this](const wb::DragEvent&, const DropPosition& p, wb::DropAction) { drops.push_back(describe(p)); });
        ctx.update(0);
    }
    ~Rig() { ctx.setPlatform(nullptr); }

    float width() const { return win.layoutSize().w; }
    float edge() const { return view.bounds().x + view.bounds().w; }
    void pointer(PointerAction a, Vec2 p, Modifiers m = {}, PointerType t = PointerType::Mouse) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p * ctx.userScale(), 0, 1, 0, m});
        ctx.update(0);
    }
    void click(Vec2 p, Modifiers m = {}) {
        ctx.update(1);  // no double click
        pointer(PointerAction::Down, p, m);
        pointer(PointerAction::Up, p, m);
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
    void pad(GamepadButton b) {
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, true});
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, false});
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
    // Rows come (two ways), go or move, near the one at `row`; some always stay.
    void change(unsigned how, std::size_t row) {
        const std::string text = "New " + std::to_string(row);
        if constexpr (std::is_base_of_v<TreeView, View>) {
            const ItemKey item = *view.keyOfIndex(row);
            if (how == 0) store->add(wb::kRootItem, text, {}, 0);
            else if (how == 1) store->add(item, text);
            else if (how == 2 && view.count() > 4 && store->childCount(item) == 0) store->remove(item);
            else store->move(item, wb::kRootItem, 0);
        } else {
            if (how < 2) model->insert(how == 0 ? 0 : row, text);
            else if (how == 2 && model->rowCount() > 4) model->remove(row);
            else model->move(row, 1, 0);
        }
    }
    const wb::TextField* editor() const {
        for (const auto& c : view.children())
            if (c->tag() == "item-editor" && c->visible()) return dynamic_cast<const wb::TextField*>(c.get());
        return nullptr;
    }
    const wb::Widget* preview() const {
        for (const auto& c : win.overlay().children())
            if (c->typeName() == "DragPreview") return c.get();
        return nullptr;
    }
    // The box of what is drawn in one colour, or with one texture, in layout units.
    std::optional<Rect> drawn(Color c) { return boxOf([&](const wb::Vertex& v, wb::TextureId) { return v.color == c.packABGR(); }); }
    std::optional<Rect> drawn(wb::TextureId t) { return boxOf([&](const wb::Vertex&, wb::TextureId of) { return of == t; }); }
    std::optional<Rect> boxOf(const std::function<bool(const wb::Vertex&, wb::TextureId)>& takes) {
        const wb::DrawList& dl = ctx.paintWindow(win);
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (const wb::DrawCmd& c : dl.commands)
            for (std::uint32_t i = c.indexOffset; i < c.indexOffset + c.indexCount; ++i) {
                const wb::Vertex& v = dl.vertices[dl.indices[i]];
                if (!takes(v, c.texture)) continue;
                x0 = std::min(x0, v.pos.x), x1 = std::max(x1, v.pos.x);
                y0 = std::min(y0, v.pos.y), y1 = std::max(y1, v.pos.y);
            }
        if (x1 < x0) return std::nullopt;
        const float k = 1 / ctx.userScale();
        return Rect{x0 * k, y0 * k, (x1 - x0) * k, (y1 - y0) * k};
    }
};

// The same done to a view left to right and, reflected, to one right to left. Everything is given as for left
// to right.
template <class View>
struct Twins {
    Rig<View> l, r;
    explicit Twins(std::size_t n = 40, wb::Size size = {400, 300}) : l(kLtr, n, size), r(kRtl, n, size) {}

    Rect across(Rect a) const { return wb::detail::mirrorIn({0, 0, l.width(), 0}, a); }
    Vec2 across(Vec2 p) const { return {l.width() - p.x, p.y}; }
    void both(const std::function<void(Rig<View>&)>& f) {
        f(l);
        f(r);
        l.ctx.update(0);
        r.ctx.update(0);
    }
    void pointer(PointerAction a, Vec2 p, Modifiers m = {}) {
        l.pointer(a, p, m);
        r.pointer(a, across(p), m);
    }
    void click(Vec2 p, Modifiers m = {}) {
        l.click(p, m);
        r.click(across(p), m);
    }
    void wheel(Vec2 p, Vec2 d) {
        l.wheel(p, d);
        r.wheel(across(p), {-d.x, d.y});
    }
    void key(Key k, Modifiers m = {}) {
        l.key(k, m);
        r.key(wb::detail::sided(k, true), m);
    }
    void pad(GamepadButton b) {
        l.pad(b);
        r.pad(wb::detail::sided(b, true));
    }

    void same(const std::string& when, std::mt19937& rng) {
        CAPTURE(when);
        REQUIRE(l.view.count() == r.view.count());
        CHECK(near({l.view.scrollOffset().x, l.view.scrollOffset().y, 0, 0}, {r.view.scrollOffset().x, r.view.scrollOffset().y, 0, 0}));
        CHECK(l.view.selection() == r.view.selection());
        CHECK(l.view.current() == r.view.current());
        CHECK(l.drops == r.drops);
        for (std::size_t i = 0; i < l.view.count(); ++i) {
            CAPTURE(i);
            const Rect want = across(l.view.itemRect(i)), have = r.view.itemRect(i);
            if (!near(want, have)) FAIL_CHECK("row at " << show(have) << ", not at " << show(want));
            const wb::ViewItem *a = l.view.itemAt(i), *b = r.view.itemAt(i);
            REQUIRE(static_cast<bool>(a) == static_cast<bool>(b));
            if (a && !near(b->bounds(), have)) FAIL_CHECK("item at " << show(b->bounds()) << ", not at " << show(have));
        }
        for (int i = 0; i < 12; ++i) {
            const Vec2 p = somewhere(rng);
            CAPTURE(p.x);
            CAPTURE(p.y);
            CHECK(l.view.indexAt(p) == r.view.indexAt(across(p)));
        }
        CHECK(describe(l.view.dropIndicator()) == describe(r.view.dropIndicator()));
        const wb::TextField *a = l.editor(), *b = r.editor();
        REQUIRE(static_cast<bool>(a) == static_cast<bool>(b));
        if (a) {
            CHECK_MESSAGE(near(across(a->bounds()), b->bounds()), show(across(a->bounds())) << " against " << show(b->bounds()));
            CHECK(a->text() == b->text());
        }
        const float pixel = l.ctx.userScale() == 1 ? 0.02f : 1.1f / l.ctx.userScale();
        for (const Color c : {kMarker, kMarquee, kArrow}) {
            const auto x = l.drawn(c), y = r.drawn(c);
            REQUIRE(x.has_value() == y.has_value());
            if (x) CHECK_MESSAGE(near(across(*x), *y, pixel), show(across(*x)) << " against " << show(*y));
        }
        const auto x = l.drawn(kIcon), y = r.drawn(kIcon);
        REQUIRE(x.has_value() == y.has_value());
        if (x) CHECK_MESSAGE(near(across(*x), *y, pixel), show(across(*x)) << " against " << show(*y));
    }
    Vec2 somewhere(std::mt19937& rng) const {
        const auto part = [&] { return (static_cast<float>(rng() % 997) + 0.37f) / 998; };
        // Never on an edge: a box holds its left edge, and not the right one, its reflection.
        const float x = part(), y = part();
        return {std::floor(x * l.width()) + 0.37f, y * l.win.layoutSize().h};
    }
};

template <class View>
void useAtRandom(float scale, unsigned seeds) {
    for (unsigned seed = 0; seed < seeds; ++seed) {
        CAPTURE(seed);
        std::mt19937 rng(seed);
        Twins<View> t(seed % 2 ? 40 : 7);
        t.both([&](Rig<View>& f) {
            f.ctx.setUserScale(scale);
            if (seed % 3 == 1) f.view.setScrollbarGutter(ScrollbarGutter::Auto);
            if (seed % 3 == 2) f.view.setScrollbarGutter(ScrollbarGutter::StableBothEdges);
        });
        t.same("at first", rng);
        const Key keys[] = {Key::Left, Key::Right, Key::Up, Key::Down, Key::Home, Key::End, Key::PageUp, Key::PageDown};
        const GamepadButton buttons[] = {GamepadButton::DPadLeft, GamepadButton::DPadRight, GamepadButton::DPadUp,
                                         GamepadButton::DPadDown};
        for (int step = 0; step < 60; ++step) {
            const unsigned what = rng() % 15;
            const Vec2 p = t.somewhere(rng), q = t.somewhere(rng);
            const Modifiers m = rng() % 3 == 0 ? kShift : rng() % 3 == 0 ? kCtrl : Modifiers{};
            const std::size_t row = rng() % t.l.view.count();
            switch (what) {
            case 0: case 1: case 2: t.key(keys[rng() % std::size(keys)], m); break;
            case 3: t.pad(buttons[rng() % std::size(buttons)]); break;
            case 4: case 5: t.click(p, m); break;
            case 6: t.wheel(p, {static_cast<float>(rng() % 5) - 2, static_cast<float>(rng() % 5) - 2}); break;
            case 7: case 13: case 14: {  // a drag of a row or a marquee, looked at on its way
                t.l.ctx.update(1), t.r.ctx.update(1);
                t.pointer(PointerAction::Down, p, m);
                t.pointer(PointerAction::Move, (p + q) * 0.5f, m);
                t.same("a drag half way, step " + std::to_string(step), rng);
                if (what == 14 || rng() % 4 == 0) {  // both turn, so each is still the other's reflection
                    t.both([](Rig<View>& f) { f.ctx.setLayoutDirection(f.ctx.layoutDirection() == kRtl ? kLtr : kRtl); });
                    t.same("turned amid a drag, step " + std::to_string(step), rng);
                }
                if (what == 13 || rng() % 4 == 0) {
                    const unsigned change = rng() % 4;
                    t.both([&](Rig<View>& f) { f.change(change, row); });
                    t.same("changed amid a drag, step " + std::to_string(step), rng);
                }
                t.pointer(PointerAction::Move, q, m);
                t.same("a drag, step " + std::to_string(step), rng);
                if (rng() % 3 == 0) t.key(Key::Escape);
                t.pointer(PointerAction::Up, q, m);
                break;
            }
            case 8: {
                const int w = 240 + static_cast<int>(rng() % 261);
                t.both([&](Rig<View>& f) { f.win.resize({static_cast<float>(w), 300}); });
                t.pointer(PointerAction::Move, {5, 5});  // the pointer stays where it was, which is no reflection now
                break;
            }
            case 9: t.both([&](Rig<View>& f) { f.view.scrollToIndex(row, wb::RevealAlign::Center); }); break;
            case 10:
                t.both([&](Rig<View>& f) {
                    if (const auto k = f.view.keyOfIndex(row)) f.view.beginEdit(*k);
                    f.type("x" + std::to_string(row));
                });
                break;
            case 11: t.key(rng() % 2 ? Key::Enter : Key::Escape); break;
            default:
                if constexpr (std::is_base_of_v<TreeView, View>)
                    t.both([&](Rig<View>& f) {
                        if (const auto k = f.view.keyOfIndex(row)) f.view.toggle(*k);
                    });
                else t.both([&](Rig<View>& f) { f.view.setScrollOffset({static_cast<float>(row) * 7, static_cast<float>(row) * 11}); });
                break;
            }
            t.same("step " + std::to_string(step) + " of kind " + std::to_string(what), rng);
        }
    }
}

// Whether the arrow drawn in `box` points right (1), left (-1) or down (0).
template <class View>
int pointsTo(Rig<View>& f, Rect box) {
    f.pointer(PointerAction::Move, {f.width() / 2, f.win.layoutSize().h - 5});  // not over it: it has another colour then
    const Vec2 c = box.center();
    float right = 0, left = 0;  // how far its middle, and its ends, reach
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    std::vector<Vec2> at;
    for (const wb::Vertex& v : f.ctx.paintWindow(f.win).vertices)
        if (v.color == kArrow.packABGR() && box.contains(v.pos)) {
            at.push_back(v.pos);
            x0 = std::min(x0, v.pos.x), x1 = std::max(x1, v.pos.x);
            y0 = std::min(y0, v.pos.y), y1 = std::max(y1, v.pos.y);
        }
    REQUIRE(!at.empty());
    if (x1 - x0 > y1 - y0) {
        float middle = 0, ends = 0;
        int m = 0, e = 0;
        for (const Vec2 p : at) std::abs(p.x - c.x) < 1.5f ? (middle += p.y, ++m) : (ends += p.y, ++e);
        CHECK(middle / static_cast<float>(m) > ends / static_cast<float>(e));
        return 0;
    }
    int m = 0, e = 0;
    for (const Vec2 p : at) std::abs(p.y - c.y) < 1.5f ? (right += p.x, ++m) : (left += p.x, ++e);
    REQUIRE(m > 0);
    REQUIRE(e > 0);
    return right / static_cast<float>(m) > left / static_cast<float>(e) ? 1 : -1;
}

}  // namespace

// --- everything at once ---

TEST_CASE("item view mirror: a list used at random is the reflection") { useAtRandom<ListView>(1, 8); }
TEST_CASE("item view mirror: a wide list with rows of mixed widths used at random") { useAtRandom<Wide<ListView>>(1, 8); }
TEST_CASE("item view mirror: a tree used at random is the reflection") { useAtRandom<TreeView>(1, 8); }
TEST_CASE("item view mirror: a wide tree with rows of mixed widths used at random") { useAtRandom<Wide<TreeView>>(1, 8); }
TEST_CASE("item view mirror: a grid used at random is the reflection") { useAtRandom<GridView>(1, 8); }
TEST_CASE("item view mirror: views at a fractional scale used at random") {
    useAtRandom<Wide<ListView>>(1.25f, 3);
    useAtRandom<Wide<TreeView>>(1.5f, 3);
    useAtRandom<GridView>(1.25f, 3);
}

// --- lists ---

TEST_CASE("item view mirror: a list row starts at the right") {
    Rig<ListView> f(kRtl, 40);
    const float right = f.edge();
    CHECK(f.view.itemRect(0) == Rect{0, 0, right, 24});
    const auto icon = f.drawn(kIcon);
    REQUIRE(icon);
    CHECK(icon->x == Approx(right - 18 - 16));  // the padding's left is at the right
    CHECK(icon->w == Approx(16));
}

TEST_CASE("item view mirror: a delegate's content is placed and pressed at the right") {
    // An app's own widget that draws and is pressed at its start.
    struct Mark : wb::Widget {
        int hits = 0;
        Mark() { setInteractive(true); }
        Rect box() const { return mirrored({bounds().x + 4, bounds().y, 10, bounds().h}); }
        std::string_view typeName() const override { return "Mark"; }
        WB_TEST_NOINLINE wb::Size measure(wb::Size) override { return {40, 16}; }
        WB_TEST_NOINLINE void paint(wb::Painter& p) override { p.fillRect(box(), kArrow); }
        WB_TEST_NOINLINE bool handleEvent(const wb::Event& e) override {
            const auto* p = std::get_if<wb::PointerEvent>(&e);
            if (!p || p->action != PointerAction::Down || !box().contains(p->pos)) return false;
            ++hits;
            return true;
        }
    };
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig<ListView> f(d, 1);
        Mark* mark = nullptr;
        wb::Checkbox* box = nullptr;
        f.view.setDelegate({.create = [&](wb::ViewItem& item) -> wb::Widget& {
            auto& row = item.add<wb::Row>();
            mark = &row.add<Mark>();
            box = &row.add<wb::Checkbox>("Done");
            return row;
        }, .bind = {}});
        f.ctx.update(0);
        REQUIRE(mark);
        const float start = d == kLtr ? 18 : f.edge() - 18 - 40;
        CHECK(mark->bounds().x == Approx(start));
        CHECK((box->bounds().x > mark->bounds().x) == (d == kLtr));
        const auto drawn = f.drawn(kArrow);
        REQUIRE(drawn);
        CHECK(drawn->x == Approx(d == kLtr ? 18 + 4 : f.edge() - 18 - 14).epsilon(0.01));
        f.click(drawn->center());
        CHECK(mark->hits == 1);
        f.click(box->bounds().center());
        CHECK(box->checked());
    }
}

TEST_CASE("item view mirror: rows measured from their content keep their heights") {
    Twins<ListView> t(30, {300, 200});
    t.both([](Rig<ListView>& f) {
        f.view.setRowSizing(wb::RowSizing::Measured);
        f.view.setDelegate({.create = [](wb::ViewItem& item) -> wb::Widget& {
                                auto& l = item.add<wb::Label>("");
                                l.setWrap(true);
                                return l;
                            },
                            .bind = [](wb::ViewItem& item, wb::Widget& c) {
                                std::string s = "word";
                                for (std::size_t i = 0; i < item.index() % 5 * 8; ++i) s += " word";
                                static_cast<wb::Label&>(c).setText(s);
                            }});
    });
    std::mt19937 rng(1);
    t.same("measured", rng);
    CHECK(t.r.view.itemRect(4).h > t.r.view.itemRect(0).h + 20);
    for (const Key k : {Key::Down, Key::PageDown, Key::End, Key::PageUp, Key::Up}) {
        t.key(k);
        t.same("after a key", rng);
    }
    t.both([](Rig<ListView>& f) { f.win.resize({231, 200}); });
    t.same("narrower", rng);
}

TEST_CASE("item view mirror: a row's editor stands over its text") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig<ListView> f(d);
        REQUIRE(f.view.beginEdit(0));
        f.ctx.update(0);
        const wb::TextField* e = f.editor();
        REQUIRE(e);
        const Insets pad = e->style().padding;
        // Row 0 has an icon: the text starts after the row's padding, the icon and the gap.
        const float text = 18 + 16 + 6;
        if (d == kLtr) CHECK(e->bounds().x == Approx(text - pad.left));
        else CHECK(e->bounds().x + e->bounds().w == Approx(f.edge() - text + pad.left));
        f.type("abc");
        f.key(Key::Enter);
        CHECK(f.model->at(0) == "abc");
    }
}

TEST_CASE("item view mirror: an editor stays in its column and takes its padding's sides") {
    struct Column : ListView {
        std::optional<std::pair<float, float>> editorSpan(std::size_t) const override { return std::pair{30.f, 150.f}; }
    };
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig<Column> f(d);
        f.theme->rule({"TextField", "item-editor"}, {.padding = Insets{3, 2, 9, 2}});
        f.ctx.setTheme(std::make_shared<wb::Theme>(*f.theme));
        REQUIRE(f.view.beginEdit(0));
        f.ctx.update(0);
        const Rect e = f.editor()->bounds();
        const float from = d == kLtr ? e.x : f.edge() - e.x - e.w;
        CHECK(from == Approx(18 + 16 + 6 - 3));
        CHECK(from + e.w == Approx(30 + 150));
    }
}

TEST_CASE("item view mirror: the context menu key opens at the corner where the row starts") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        Rig<ListView> f(d);
        auto& menu = f.win.overlay().add<wb::Menu>();
        menu.addAction("Copy", [] {});
        f.view.setContextMenu(&menu);
        f.view.focus();
        f.key(Key::Down);
        f.key(Key::Menu);
        f.ctx.update(1);
        REQUIRE(menu.isOpen());
        const Rect b = menu.bounds(), row = f.view.itemRect(0);
        CHECK(b.y >= row.y + row.h - 1);
        if (d == kLtr) CHECK(b.x < 20);
        else CHECK(b.x + b.w > f.edge() - 20);
    }
}

TEST_CASE("item view mirror: a dragged row shows its picture beside the pointer and drops at the marker") {
    Rig<ListView> f(kRtl);
    f.view.setSelection([] {
        wb::ItemSelection s;
        s.add(2, 2);
        return s;
    }());
    const Rect from = f.view.itemRect(2), to = f.view.itemRect(5);
    f.pointer(PointerAction::Down, from.center());
    f.pointer(PointerAction::Move, from.center() + Vec2{0, 7});
    const Vec2 p{to.center().x, to.y + 3};
    f.pointer(PointerAction::Move, p);
    REQUIRE(f.ctx.dragActive());
    CHECK(describe(f.view.dropIndicator()) == "between 0/5/0");
    const auto marker = f.drawn(kMarker);
    REQUIRE(marker);
    CHECK(marker->center().y == Approx(to.y).epsilon(0.01));
    CHECK(marker->w == Approx(to.w).epsilon(0.01));
    REQUIRE(f.preview());
    CHECK(f.preview()->bounds().x + f.preview()->bounds().w <= p.x);
    f.pointer(PointerAction::Up, p);
    CHECK(f.drops == std::vector<std::string>{"between 0/5/0"});
}

TEST_CASE("item view mirror: in a list Left and Right do nothing") {
    for (const LayoutDirection d : kBoth) {
        Rig<ListView> f(d);
        f.view.focus();
        f.key(Key::Down);
        f.key(Key::Down);
        for (const Key k : {Key::Left, Key::Right}) {
            f.key(k);
            CHECK(f.view.current() == std::optional<ItemKey>{1});
            CHECK(f.view.scrollOffset() == Vec2{});
        }
    }
}

TEST_CASE("item view mirror: a row of cells starts at the right") {
    // Cells of two columns in the view of a table, whose rows are ViewItems too.
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{400, 300}});
        auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
        theme->rule({"TableRow"}, {.padding = kRowPad});
        ctx.setTheme(theme);
        ctx.setLayoutDirection(d);
        auto& table = win.root().add<wb::TableView>();
        const auto column = [](std::string id, float width) {
            wb::TableColumn c;
            c.id = id;
            c.title = id;
            c.width = width;
            return c;
        };
        table.setColumns({column("a", 100), column("b", 130)});
        table.setModel(std::make_shared<Model>(1));
        ctx.update(0);
        std::vector<float> at;
        const wb::DrawList& dl = ctx.paintWindow(win);
        for (const wb::DrawCmd& c : dl.commands)
            for (std::uint32_t i = c.indexOffset; c.texture == kIcon && i < c.indexOffset + c.indexCount; ++i)
                at.push_back(dl.vertices[dl.indices[i]].pos.x);
        REQUIRE(!at.empty());
        const auto [lo, hi] = std::minmax_element(at.begin(), at.end());
        // An icon in each column, after the row's padding.
        CHECK(*lo == Approx(d == kLtr ? 18 : 400 - 118 - 16));
        CHECK(*hi == Approx(d == kLtr ? 118 + 16 : 400 - 18));
    }
}

// --- grids ---

TEST_CASE("item view mirror: a grid's first cell is at the right") {
    Rig<GridView> f(kRtl);  // cells of 96 and gaps of 8 in 400 - 26: three columns and 70 left over
    REQUIRE(f.view.columns() == 3);
    const float right = f.edge() - kGridPad.left;
    CHECK(f.view.itemRect(0) == Rect{right - 96, 8, 96, 112});
    CHECK(f.view.itemRect(1) == Rect{right - 200, 8, 96, 112});
    CHECK(f.view.itemRect(3) == Rect{right - 96, 128, 96, 112});
    CHECK(f.view.indexAt({right - 100, 20}) == std::nullopt);  // the gap
    CHECK(f.view.indexAt({right - 110, 20}) == std::optional<std::size_t>{1});
    CHECK(f.view.indexAt({10, 20}) == std::nullopt);  // the room left over
    f.view.setMinCellWidth(90);  // none left over
    f.ctx.update(0);
    CHECK(f.view.itemRect(0).x + f.view.itemRect(0).w == Approx(right));
    CHECK(f.view.itemRect(f.view.columns() - 1).x == Approx(kGridPad.right));
}

TEST_CASE("item view mirror: a grid's keys go the way they point") {
    Rig<GridView> f(kRtl);
    f.view.focus();
    f.view.setCurrent(4);
    const auto at = [&] { return f.view.current().value_or(999); };
    f.key(Key::Left);
    CHECK(at() == 5);
    f.key(Key::Left);
    CHECK(at() == 6);  // on to the next row's first
    f.key(Key::Right);
    CHECK(at() == 5);
    f.pad(GamepadButton::DPadRight);
    CHECK(at() == 4);
    f.pad(GamepadButton::DPadLeft);
    CHECK(at() == 5);
    f.key(Key::Down);
    CHECK(at() == 8);
    f.key(Key::Up);
    CHECK(at() == 5);
    f.key(Key::Left, kShift);
    CHECK(keysOf(f.view.selection()) == Keys{5, 6});
    f.key(Key::Right, kCtrl);
    CHECK(at() == 5);
    CHECK(keysOf(f.view.selection()) == Keys{5, 6});
    f.key(Key::Home);
    CHECK(at() == 0);
    f.key(Key::Right);
    CHECK(at() == 0);
    f.key(Key::End);
    CHECK(at() == 39);
}

TEST_CASE("item view mirror: a grid's marquee takes the cells it covers") {
    Rig<GridView> f(kRtl);
    const Vec2 from{f.edge() - 6, 2};  // in the padding, before the first cell
    const Rect second = f.view.itemRect(4);
    f.pointer(PointerAction::Down, from);
    f.pointer(PointerAction::Move, second.center());
    CHECK(keysOf(f.view.selection()) == Keys{0, 1, 3, 4});
    REQUIRE(f.view.marquee());
    CHECK(near(*f.view.marquee(), {second.center().x, 2, from.x - second.center().x, second.center().y - 2}));
    f.pointer(PointerAction::Up, second.center());
    // One more with Ctrl adds the third column's first cell, from the room left over.
    f.pointer(PointerAction::Down, {40, 5}, kCtrl);
    f.pointer(PointerAction::Move, f.view.itemRect(2).center(), kCtrl);
    f.pointer(PointerAction::Up, f.view.itemRect(2).center(), kCtrl);
    CHECK(keysOf(f.view.selection()) == Keys{0, 1, 2, 3, 4});
}

TEST_CASE("item view mirror: a drop between two cells of a grid") {
    Rig<GridView> f(kRtl);
    f.click(f.view.itemRect(5).center());
    f.pointer(PointerAction::Down, f.view.itemRect(5).center());
    f.pointer(PointerAction::Move, f.view.itemRect(5).center() + Vec2{0, 7});
    const Rect one = f.view.itemRect(1);
    f.pointer(PointerAction::Move, {one.x + one.w - 5, one.center().y});  // its starting side
    CHECK(describe(f.view.dropIndicator()) == "between 0/1/0");
    const auto marker = f.drawn(kMarker);
    REQUIRE(marker);
    CHECK(marker->center().x == Approx(one.x + one.w + 4));  // in the middle of the gap to cell 0
    f.pointer(PointerAction::Move, {one.x + 5, one.center().y});
    CHECK(describe(f.view.dropIndicator()) == "between 0/2/0");
    f.pointer(PointerAction::Move, one.center());
    CHECK(describe(f.view.dropIndicator()) == "on 0/1/1");
    f.pointer(PointerAction::Up, one.center());
    CHECK(f.drops == std::vector<std::string>{"on 0/1/1"});
}

TEST_CASE("item view mirror: an empty grid drops where the first cell will be") {
    struct Empty : GridView {
        Rect line(Vec2 p) const { return dropPlaceAt(p).value_or(DropPlace{}).box; }
    };
    for (const LayoutDirection d : kBoth) {
        Rig<Empty> f(d, 0);
        CHECK(f.view.line({200, 100}) == Rect{d == kLtr ? kGridPad.left : f.edge() - kGridPad.left, 8, 0, 112});
    }
}

// --- trees ---

namespace {

// a (a1, a2 (b1)), c
template <LayoutDirection D>
struct Family : Rig<TreeView> {
    ItemKey a, a1, a2, b1, c;
    Family() : Rig(D, 0) {
        a = store->add(wb::kRootItem, "a");
        a1 = store->add(a, "a1");
        a2 = store->add(a, "a2");
        b1 = store->add(a2, "b1");
        c = store->add(wb::kRootItem, "c");
        view.focus();
        ctx.update(0);
    }
    // The arrow of row i at depth d, right to left.
    Rect arrowAt(std::size_t i, float depth) const {
        const Rect r = view.itemRect(i);
        const float y = r.y + kRowPad.top + (r.h - kRowPad.top - kRowPad.bottom - 12) * 0.5f;
        const float x = kRowPad.left + depth * 16;
        return D == kLtr ? Rect{r.x + x, y, 12, 12} : Rect{r.x + r.w - x - 12, y, 12, 12};
    }
};

template <LayoutDirection D>
void arrows() {
    Family<D> f;
    CHECK(pointsTo(f, f.arrowAt(0, 0)) == (D == kLtr ? 1 : -1));
    f.click(f.arrowAt(0, 0).center());
    REQUIRE(f.view.isExpanded(f.a));
    CHECK(f.view.selection().empty());
    CHECK(pointsTo(f, f.arrowAt(0, 0)) == 0);
    CHECK(pointsTo(f, f.arrowAt(2, 1)) == (D == kLtr ? 1 : -1));
    // The place of the arrow in the other layout is the row, not the arrow.
    const Rect other = wb::detail::mirrorIn(f.view.itemRect(0), f.arrowAt(0, 0));
    f.click(other.center());
    CHECK(f.view.isExpanded(f.a));
    CHECK(keysOf(f.view.selection()) == Keys{f.a});
    f.click(f.arrowAt(0, 0).center());
    CHECK_FALSE(f.view.isExpanded(f.a));
}

}  // namespace

TEST_CASE("item view mirror: a closed arrow points into the tree, an open one down") {
    arrows<kLtr>();
    arrows<kRtl>();
}

TEST_CASE("item view mirror: a tree's Left opens and its Right closes") {
    Family<kRtl> f;
    f.view.setCurrent(f.a);
    f.key(Key::Left);
    CHECK(f.view.isExpanded(f.a));
    CHECK(f.view.current() == std::optional{f.a});
    f.key(Key::Left);
    CHECK(f.view.current() == std::optional{f.a1});
    f.key(Key::Left);  // a leaf
    CHECK(f.view.current() == std::optional{f.a1});
    f.key(Key::Right);
    CHECK(f.view.current() == std::optional{f.a});
    f.key(Key::Right);
    CHECK_FALSE(f.view.isExpanded(f.a));
    f.pad(GamepadButton::DPadLeft);
    CHECK(f.view.isExpanded(f.a));
    f.pad(GamepadButton::DPadRight);
    CHECK_FALSE(f.view.isExpanded(f.a));
}

TEST_CASE("item view mirror: drops before, into and after a tree's rows") {
    Family<kRtl> f;
    f.view.expand(f.a);
    f.ctx.update(0);
    f.click(f.view.itemRect(3).center());  // c
    f.pointer(PointerAction::Down, f.view.itemRect(3).center());
    f.pointer(PointerAction::Move, f.view.itemRect(3).center() + Vec2{0, -7});
    REQUIRE(f.ctx.dragActive());
    const Rect row = f.view.itemRect(1);  // a1, one level in
    const auto place = [&](float part) {
        f.pointer(PointerAction::Move, {row.center().x, row.y + row.h * part});
        const auto m = f.drawn(kMarker);
        REQUIRE(m);
        return *m;
    };
    const std::string in = "between " + std::to_string(f.a);
    const Rect before = place(0.1f);
    CHECK(describe(f.view.dropIndicator()) == in + "/0/0");
    CHECK(before.x == Approx(row.x));
    CHECK(before.x + before.w == Approx(row.x + row.w - 16));  // the indent is at the right
    place(0.5f);
    CHECK(describe(f.view.dropIndicator()) == "on " + std::to_string(f.a) + "/0/" + std::to_string(f.a1));
    const Rect after = place(0.9f);
    CHECK(describe(f.view.dropIndicator()) == in + "/1/0");
    CHECK(after.x + after.w == Approx(row.x + row.w - 16));
}

// --- switches under way ---

TEST_CASE("item view mirror: switching during an edit and a drag") {
    for (const LayoutDirection d : kBoth) {
        const LayoutDirection other = d == kLtr ? kRtl : kLtr;
        CAPTURE(static_cast<int>(d));
        Rig<ListView> f(d);
        // An edit keeps its text, its selection and the focus, and goes to the other side with the row's text.
        REQUIRE(f.view.beginEdit(2));
        f.type("half wri");
        const Rect at = f.editor()->bounds();
        f.turn(other);
        REQUIRE(f.editor());
        CHECK(f.editor()->text() == "half wri");
        CHECK(f.editor()->hasFocus());
        CHECK(near(f.editor()->bounds(), wb::detail::mirrorIn(f.view.itemRect(2), at)));
        f.type("tten");
        f.key(Key::Enter);
        CHECK(f.model->at(2) == "half written");
        // A drag goes on from where the pointer is.
        f.turn(d);
        f.click(f.view.itemRect(1).center());
        const Vec2 from{100, f.view.itemRect(1).center().y};
        f.pointer(PointerAction::Down, from);
        f.pointer(PointerAction::Move, from + Vec2{0, 7});
        const Vec2 to{100, f.view.itemRect(6).y + 2};
        f.pointer(PointerAction::Move, to);
        const auto marker = f.drawn(kMarker);
        REQUIRE(marker);
        f.turn(other);
        CHECK(f.ctx.dragActive());
        CHECK(describe(f.view.dropIndicator()) == "between 0/6/0");
        CHECK(near(f.drawn(kMarker).value_or(Rect{}), *marker));
        f.pointer(PointerAction::Move, to + Vec2{0, 24});
        f.pointer(PointerAction::Up, to + Vec2{0, 24});
        CHECK(f.drops == std::vector<std::string>{"between 0/7/0"});
    }
}

TEST_CASE("item view mirror: switching while a grid is dragged over shows the place under the pointer") {
    Rig<GridView> f(kLtr);
    f.click(f.view.itemRect(5).center());
    f.pointer(PointerAction::Down, f.view.itemRect(5).center());
    f.pointer(PointerAction::Move, f.view.itemRect(5).center() + Vec2{0, -7});
    const Rect one = f.view.itemRect(0);
    f.pointer(PointerAction::Move, one.center());
    REQUIRE(describe(f.view.dropIndicator()) == "on 0/0/0");
    f.turn(kRtl);
    // The pointer is where it was, which is after the first row's last cell now.
    CHECK(f.view.indexAt(one.center()) == std::nullopt);
    CHECK(describe(f.view.dropIndicator()) == "between 0/3/0");
    f.turn(kLtr);
    CHECK(describe(f.view.dropIndicator()) == "on 0/0/0");
}

TEST_CASE("item view mirror: switching while a marquee is held keeps its start on its cell") {
    Rig<GridView> f(kLtr);
    const Vec2 from{116 + 2, 4};  // in the gap after cell 0, above the cells
    const Vec2 to = f.view.itemRect(5).center() + Vec2{10, 0};
    f.pointer(PointerAction::Down, from);
    f.pointer(PointerAction::Move, to);
    REQUIRE(keysOf(f.view.selection()) == Keys{1, 2, 4, 5});
    f.turn(kRtl);
    const auto m = f.view.marquee();
    REQUIRE(m);
    CHECK(near(*m, {std::min(to.x, f.edge() - from.x), 4, std::abs(f.edge() - from.x - to.x), to.y - 4}));
    // What is selected is what the rectangle touches now.
    Keys touched;
    for (std::size_t i = 0; i < 9; ++i) {
        const Rect r = f.view.itemRect(i), x = r.intersect(*m);
        if (x.w > 0 && x.h > 0) touched.push_back(i);
    }
    CHECK(touched == Keys{0, 3});  // the first column alone lies between them now
    CHECK(keysOf(f.view.selection()) == touched);
    f.pointer(PointerAction::Up, to);
    CHECK(keysOf(f.view.selection()) == touched);
}

TEST_CASE("item view mirror: switching while scrolled keeps the rows and the offset") {
    Rig<Wide<TreeView>> f(kLtr);
    f.view.setScrollOffset({120, 60});
    f.ctx.update(0);
    const Rect was = f.view.itemRect(4);
    f.turn(kRtl);
    CHECK(f.view.scrollOffset() == Vec2{120, 60});
    CHECK(near(f.view.itemRect(4), wb::detail::mirrorIn(f.view.bounds(), was)));
    REQUIRE(f.view.itemAt(4));
    CHECK(f.view.itemAt(4)->bounds() == f.view.itemRect(4));
    f.turn(kLtr);
    CHECK(f.view.itemRect(4) == was);
}

TEST_CASE("item view mirror: input before the layout of a switch goes by what shows") {
    Family<kLtr> f;
    f.ctx.setLayoutDirection(kRtl);  // no update yet
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, f.arrowAt(0, 0).center(), 0});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, f.arrowAt(0, 0).center(), 0});
    f.ctx.update(0);
    CHECK(f.view.isExpanded(f.a));
}

// --- pictures and costs ---

TEST_CASE("item view mirror: a picture for a tree's arrow is turned while closed, on whole pixels") {
    for (const float scale : {1.f, 1.25f, 1.5f, 1.75f}) {
        for (const LayoutDirection d : kBoth) {
            for (const bool open : {false, true}) {
                CAPTURE(scale);
                CAPTURE(static_cast<int>(d));
                CAPTURE(open);
                Rig<TreeView> f(d, 0, {403, 300});
                const ItemKey a = f.store->add(wb::kRootItem, "a");
                f.store->add(a, "a1");
                wb::NineSlice n;
                n.texture = kPicture;
                n.textureSize = {8, 8};
                f.theme->rule({"TreeRow", "", {}, "branch"}, {.mark = n});
                f.ctx.setTheme(std::make_shared<wb::Theme>(*f.theme));
                f.ctx.setUserScale(scale);
                if (open) f.view.expand(a);
                f.ctx.update(0);
                const wb::Vertex *left = nullptr, *right = nullptr;
                const wb::DrawList& dl = f.ctx.paintWindow(f.win);
                for (const wb::DrawCmd& c : dl.commands) {
                    if (c.texture != kPicture) continue;
                    for (std::uint32_t i = c.indexOffset; i < c.indexOffset + c.indexCount; ++i) {
                        const wb::Vertex& v = dl.vertices[dl.indices[i]];
                        if (!left || v.pos.x < left->pos.x) left = &v;
                        if (!right || v.pos.x > right->pos.x) right = &v;
                    }
                }
                REQUIRE(left);
                CHECK((left->uv.x < right->uv.x) == (d == kLtr || open));
                for (const wb::Vertex* v : {left, right}) {
                    CHECK(close(v->pos.x, std::round(v->pos.x), 0.001f));
                    CHECK(close(v->pos.y, std::round(v->pos.y), 0.001f));
                }
                const Rect row = f.view.itemRect(0);
                const float middle = d == kLtr ? row.x + 18 + 6 : row.x + row.w - 18 - 6;
                CHECK(std::abs((left->pos.x + right->pos.x) * 0.5f - middle * scale) <= 0.51f);
            }
        }
    }
}

TEST_CASE("item view mirror: a large model costs no more than left to right") {
    struct Counted : wb::ListModel {
        mutable std::size_t reads = 0;
        std::size_t rowCount() const override { return 1000000; }
        std::string text(std::size_t row, std::size_t) const override {
            ++reads;
            return std::to_string(row);
        }
    };
    const auto cost = [](auto kind, LayoutDirection d) {
        using View = typename decltype(kind)::type;
        Rig<View> f(d, 1);
        const auto m = std::make_shared<Counted>();
        f.view.setModel(m);
        f.view.focus();
        f.ctx.update(0);
        for (const Key k : {Key::Down, Key::Left, Key::Right, Key::PageDown, Key::End, Key::Home}) f.key(k);
        f.pointer(PointerAction::Down, {200, 2});  // beside the scrollbar of either direction
        f.pointer(PointerAction::Move, {200, 200});
        f.pointer(PointerAction::Up, {200, 200});
        return m->reads;
    };
    CHECK(cost(std::type_identity<ListView>{}, kRtl) == cost(std::type_identity<ListView>{}, kLtr));
    CHECK(cost(std::type_identity<ListView>{}, kRtl) < 500);
    CHECK(cost(std::type_identity<GridView>{}, kRtl) < 500);
}
