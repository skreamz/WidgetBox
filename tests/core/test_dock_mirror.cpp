// The dock in a right-to-left layout: that it is the reflection of the left-to-right one over random layouts
// and random use, that a drop goes where its marker shows, that one saved layout serves both directions, that
// floating frames and system windows keep their place and take the direction of their dock, and that a drag
// goes on when the direction or the window changes under it.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dock_detail.hpp"
#include "mirror.hpp"
#include "test_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using wb::Color;
using wb::DockDragData;
using wb::DockDropSpot;
using wb::DockFrame;
using wb::DockLayout;
using wb::DockNode;
using wb::DockPanel;
using wb::DockSide;
using wb::DockSpace;
using wb::DockStack;
using wb::Insets;
using wb::Key;
using wb::LayoutDirection;
using wb::PointerAction;
using wb::PointerType;
using wb::Rect;
using wb::Size;
using wb::Vec2;
using Cursor = wb::PlatformBackend::Cursor;
using Strings = std::vector<std::string>;

constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;
constexpr LayoutDirection kBoth[] = {kLtr, kRtl};
constexpr DockSide kSides[] = {DockSide::Center, DockSide::Left, DockSide::Right, DockSide::Top, DockSide::Bottom};
// The colours of what a marker's sign is drawn in: no other part has them.
constexpr Color kSign{23, 211, 47, 255}, kHotSign{201, 17, 203, 255};

bool close(float a, float b, float by = 0.05f) { return std::abs(a - b) <= by; }
bool near(Rect a, Rect b, float by = 0.05f) {
    return close(a.x, b.x, by) && close(a.y, b.y, by) && close(a.w, b.w, by) && close(a.h, b.h, by);
}
std::string show(Rect r) {
    return "{" + std::to_string(r.x) + ", " + std::to_string(r.y) + ", " + std::to_string(r.w) + ", " +
           std::to_string(r.h) + "}";
}
LayoutDirection opposite(LayoutDirection d) { return d == kRtl ? kLtr : kRtl; }
DockSide otherSide(DockSide s) {
    return s == DockSide::Left ? DockSide::Right : s == DockSide::Right ? DockSide::Left : s;
}

DockStack& stackOf(const DockPanel& p) {
    auto* s = dynamic_cast<DockStack*>(p.parent());
    REQUIRE(s != nullptr);
    return *s;
}
DockFrame* frameOf(const wb::Widget& w) {
    for (const wb::Widget* x = &w; x; x = x->parent())
        if (auto* f = dynamic_cast<const DockFrame*>(x)) return const_cast<DockFrame*>(f);
    return nullptr;
}
Rect content(const DockStack& s) {
    const Rect b = s.bounds(), bar = s.bar().bounds();
    return {b.x, bar.y + bar.h, b.w, b.y + b.h - bar.y - bar.h};
}
wb::detail::DockDropOverlay* dropOverlay(wb::Window& w) {
    for (const auto& c : w.overlay().children())
        if (auto* o = dynamic_cast<wb::detail::DockDropOverlay*>(c.get())) return o;
    return nullptr;
}
void idsIn(const DockNode& n, Strings& out) {
    for (const auto& id : n.panels) out.push_back(id);
    for (const auto& c : n.children) idsIn(c, out);
}
// Every panel id of the layout, sorted: in the trees and closed.
Strings everyId(const DockLayout& l) {
    Strings out = l.closed;
    idsIn(l.main, out);
    for (const auto& f : l.floats) idsIn(f.root, out);
    std::sort(out.begin(), out.end());
    return out;
}

struct Options {
    LayoutDirection direction = kLtr;
    Size size{1000, 700};
    float scale = 1;
    bool osWindows = false;  // with positions, moves, previews and raising
    bool uneven = false;     // a theme with uneven padding and borders, and a dock that is not in the middle
    bool sidebar = false;    // 300 wide, before the dock
};

// A window with a header above a dock: scene | inspector (Right 0.25), console below scene (Bottom 0.3),
// and assets in the console's stack.
struct World {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    wb::Column& col;
    DockSpace& space;
    DockPanel* scene;
    DockPanel* inspector;
    DockPanel* console;
    DockPanel* assets;
    std::string said;  // signals

    explicit World(const Options& o)
        : win(ctx.createWindow({.size = o.size})), col(win.root().add<wb::Column>()), space(prepare(o)) {
        ctx.update(0);
        scene = &space.addPanel("scene", "Scene");
        inspector = &space.addPanel("inspector", "Inspector", {"scene", DockSide::Right, 0.25f});
        console = &space.addPanel("console", "Console", {"scene", DockSide::Bottom, 0.3f});
        assets = &space.addPanel("assets", "Assets of it", {"console", DockSide::Center});
        for (DockPanel* p : space.panels()) {
            p->add<wb::Button>("on " + p->id()).layout().crossAlign = wb::Align::Start;
            p->onClosed([this, p] { said += "closed " + p->id() + " "; }).onOpened([this, p] { said += "opened " + p->id() + " "; });
        }
        space.onLayoutChanged([this] { said += "changed "; });
        space.onActivePanelChanged([this](DockPanel* p) { said += "active " + (p ? p->id() : "none") + " "; });
        ctx.update(0);
    }
    ~World() { ctx.setPlatform(nullptr); }
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    DockSpace& prepare(const Options& o) {
        ctx.setAppleModifiers(false);
        ctx.setReducedMotionOverride(true);
        ctx.setUserScale(o.scale);
        if (o.osWindows) {
            plat.caps.windowPositions = plat.caps.moveWindows = plat.caps.previewWindows = plat.caps.raiseWindows = true;
            plat.origins[win.id()] = {0, 0};
            plat.sizes[win.id()] = o.size;
        }
        ctx.setPlatform(&plat);
        auto theme = std::make_shared<wb::Theme>(*wb::themes::dark());
        theme->rule({"DockDropOverlay", "", {}, "marker"}, {.foreground = kSign});
        theme->rule({"DockDropOverlay", "", {}, "markerHot"}, {.foreground = kHotSign});
        if (o.uneven) {
            theme->rule({"TabBar", "", {}, "tab"}, {.padding = Insets{17, 3, 6, 4}});
            theme->rule({"DockFrame"}, {.borderWidth = 3.f});
        }
        ctx.setTheme(theme);
        ctx.setLayoutDirection(o.direction);
        auto& header = col.add<wb::Label>("Header");
        header.layout().preferred = Size{100, 40};
        if (o.uneven) col.setPadding(Insets{21, 3, 6, 5});
        if (!o.sidebar) {
            auto& d = col.add<DockSpace>();
            d.layout().stretch = 1;
            return d;
        }
        auto& row = col.add<wb::Row>();
        row.layout().stretch = 1;
        row.add<wb::Label>("Sidebar").layout().preferred = Size{300, 100};
        auto& d = row.add<DockSpace>();
        d.layout().stretch = 1;
        return d;
    }

    float width() const { return win.layoutSize().w; }
    void pointerIn(const wb::Window& w, PointerAction a, Vec2 p, PointerType t = PointerType::Mouse, int button = 0) {
        ctx.queueEvent(w.id(), wb::PointerEvent{a, t, p * ctx.userScale(), button, 1, a == PointerAction::Down ? 1 : 0});
        ctx.update(0);
    }
    void pointer(PointerAction a, Vec2 p, PointerType t = PointerType::Mouse, int button = 0) {
        pointerIn(win, a, p, t, button);
    }
    void key(Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, {}});
        ctx.update(0);
    }
    void turn(LayoutDirection d) {
        ctx.setLayoutDirection(d);
        ctx.update(0);
    }
    void resize(Size s) {
        win.resize(s);
        ctx.update(0);
    }
    Vec2 tabCentre(const DockPanel& p) const {
        const DockStack& s = stackOf(p);
        return s.bar().tabRect(s.indexOfPage(p)).center();
    }
    // Presses p's tab and drags it off its bar, in the window that it is in.
    void lift(DockPanel& p, PointerType t = PointerType::Mouse) {
        ctx.update(1);  // no double click
        const Vec2 c = tabCentre(p);
        wb::Window& w = *p.window();
        pointerIn(w, PointerAction::Down, c, t);
        if (t == PointerType::Touch) ctx.update(1);
        pointerIn(w, PointerAction::Move, {c.x, c.y + 40}, t);
        REQUIRE(ctx.dragActive());
    }
    void dropAt(Vec2 p) {
        pointer(PointerAction::Move, p);
        pointer(PointerAction::Up, p);
        ctx.update(0);
    }
    // A press on an empty part of the strip of s's tabs.
    Vec2 stripPoint(const DockStack& s) const {
        const Rect r = s.bar().stripRect();
        const float in = 14;
        return {wb::detail::rtl(s) ? r.x + in : r.x + r.w - in, r.y + r.h * 0.5f};
    }
    DockFrame& floatAt(DockPanel& p, Rect r) {
        REQUIRE(space.floatPanel(p, r));
        ctx.update(0);
        DockFrame* f = frameOf(p);
        REQUIRE(f != nullptr);
        return *f;
    }
    std::string text() const { return wb::serializeDockLayout(space.dockLayout()); }
    DockDragData data(Strings ids) const { return DockDragData{&space, std::move(ids), false}; }
    void checkNoneLost() const {
        Strings want;
        for (const DockPanel* p : space.panels()) want.push_back(p->id());
        std::sort(want.begin(), want.end());
        CHECK(everyId(space.dockLayout()) == want);
    }
    // The box of what is drawn in colour c inside `in`, a point beside nothing counted.
    std::optional<Rect> drawn(Color c, Rect in) {
        const wb::DrawList& dl = ctx.paintWindow(win);
        std::optional<Rect> out;
        for (const wb::DrawCmd& cmd : dl.commands)
            for (std::uint32_t i = cmd.indexOffset; i < cmd.indexOffset + cmd.indexCount; ++i) {
                const wb::Vertex& v = dl.vertices[dl.indices[i]];
                const Vec2 p = v.pos * (1 / ctx.userScale());
                if (v.color != c.packABGR() || !in.contains(p)) continue;
                if (!out) out = Rect{p.x, p.y, 0, 0};
                const float x0 = std::min(out->x, p.x), y0 = std::min(out->y, p.y);
                out = Rect{x0, y0, std::max(out->x + out->w, p.x) - x0, std::max(out->y + out->h, p.y) - y0};
            }
        return out;
    }
};

// A layout with the frames' places taken out: two worlds whose frames are reflected compare equal.
std::string withoutPlaces(DockLayout l) {
    for (auto& f : l.floats) f.rect.x = 0;
    return wb::serializeDockLayout(l);
}

// Every widget of b is the reflection of a's, in the window.
void checkReflected(World& a, World& b, const std::string& where) {
    INFO(where);
    const auto walk = [&](const auto& self, const wb::Widget& x, const wb::Widget& y) -> bool {
        const std::string name = std::string(x.typeName()) + " " + std::string(x.label());
        if (x.typeName() != y.typeName() || x.visible() != y.visible() || x.children().size() != y.children().size()) {
            FAIL_CHECK(name << " is not " << y.typeName());
            return false;
        }
        if (!x.visible()) return true;
        const Rect want = wb::detail::mirrorIn({0, 0, a.width(), 0}, x.bounds());
        if (!near(want, y.bounds())) {
            FAIL_CHECK(name << ": " << show(y.bounds()) << ", not " << show(want));
            return false;
        }
        if (const auto* s = dynamic_cast<const DockStack*>(&x)) {
            const auto& t = dynamic_cast<const DockStack&>(y);
            for (std::size_t i = 0; i < s->pageCount(); ++i) {
                const Rect tab = wb::detail::mirrorIn({0, 0, a.width(), 0}, s->bar().tabRect(i));
                if (!near(tab, t.bar().tabRect(i))) {
                    FAIL_CHECK("tab " << i << ": " << show(t.bar().tabRect(i)) << ", not " << show(tab));
                    return false;
                }
            }
        }
        for (std::size_t i = 0; i < x.children().size(); ++i)
            if (!self(self, *x.children()[i], *y.children()[i])) return false;
        return true;
    };
    CHECK(walk(walk, a.win.root(), b.win.root()));
    CHECK(walk(walk, a.win.overlay(), b.win.overlay()));
    CHECK(withoutPlaces(a.space.dockLayout()) == withoutPlaces(b.space.dockLayout()));
    const auto* oa = dropOverlay(a.win);
    const auto* ob = dropOverlay(b.win);
    REQUIRE((oa == nullptr) == (ob == nullptr));
    if (!oa) return;
    CHECK(oa->hot() == ob->hot());
    REQUIRE(oa->markers().size() == ob->markers().size());
    for (std::size_t i = 0; i < oa->markers().size(); ++i)
        CHECK(near(wb::detail::mirrorIn({0, 0, a.width(), 0}, oa->markers()[i]), ob->markers()[i]));
    if (oa->preview().w > 0) CHECK(near(wb::detail::mirrorIn({0, 0, a.width(), 0}, oa->preview()), ob->preview()));
    else CHECK(ob->preview() == Rect{});
}

// A part of a unit, another one each time: the way between two such points is no whole number, or rounding would
// say on which side of a limit it is.
float partOfUnit(std::mt19937& rng) { return 0.05f + static_cast<float>(rng() % 89989) / 100000; }

}  // namespace

TEST_CASE("dock mirror: a dock mirrors as a whole") {
    for (unsigned seed = 0; seed < 16; ++seed) {
        CAPTURE(seed);
        std::mt19937 rng(seed);
        Options o;
        o.size = {900 + static_cast<float>(rng() % 200), 640};
        o.uneven = seed % 2 == 1;
        o.scale = seed % 4 == 2 ? 1.25f : seed % 4 == 3 ? 1.5f : 1.f;
        World a(o);
        o.direction = kRtl;
        World b(o);
        World* const both[] = {&a, &b};
        for (int i = 0; i < 5; ++i)
            for (World* w : both) w->space.addPanel("p" + std::to_string(i), std::string(static_cast<std::size_t>(i) * 2 + 1, 'w'));
        for (int step = 0; step < 30; ++step) {
            const unsigned what = rng() % 9, i = rng() % 9, k = rng() % 9, side = rng() % 5, n = static_cast<unsigned>(rng());
            const float f = 0.2f + 0.1f * static_cast<float>(rng() % 7);
            bool done[2]{};
            for (std::size_t at = 0; at < 2; ++at) {
                World& w = *both[at];
                DockPanel& p = *w.space.panels()[i];
                DockPanel& q = *w.space.panels()[k];
                switch (what) {
                case 0: case 1: case 2: done[at] = w.space.dockPanel(p, q, kSides[side], f); break;
                case 3: done[at] = w.space.dockPanelAtEdge(p, kSides[side], f); break;
                case 4: done[at] = w.space.closePanel(p); break;
                case 5: done[at] = w.space.showPanel(p); break;
                case 6: w.space.setMaximized(n % 3 == 0 ? &p : nullptr); break;
                case 7: p.activate(); break;
                default: w.resize({(700 + static_cast<float>(n % 500)), 640}); break;
                }
                w.ctx.update(0);
            }
            CHECK(done[0] == done[1]);
            checkReflected(a, b, "step " + std::to_string(step) + ", deed " + std::to_string(what));
            CHECK(a.said == b.said);
            b.checkNoneLost();
        }
    }
}

TEST_CASE("dock mirror: input at the reflected place does the same") {
    for (unsigned seed = 0; seed < 16; ++seed) {
        CAPTURE(seed);
        std::mt19937 rng(seed);
        Options o;
        o.uneven = seed % 2 == 1;
        o.scale = seed % 4 == 2 ? 1.25f : 1.f;
        World a(o);
        o.direction = kRtl;
        World b(o);
        World* const both[] = {&a, &b};
        const auto send = [&](PointerAction act, Vec2 p, PointerType t) {
            a.pointer(act, p, t);
            b.pointer(act, {b.width() - p.x, p.y}, t);
        };
        for (int step = 0; step < 25; ++step) {
            const float w = a.width(), h = a.win.layoutSize().h;
            // Off the grid of whole units: a point on an edge is in one box and its reflection in the next.
            const auto anywhere = [&] {
                const auto whole = [&](float length) { return static_cast<float>(rng() % static_cast<unsigned>(length)); };
                const float x = whole(w) + partOfUnit(rng), y = whole(h) + partOfUnit(rng);
                return Vec2{x, y};
            };
            const unsigned what = rng() % 12, n = static_cast<unsigned>(rng());
            const PointerType t = rng() % 4 == 0 ? PointerType::Touch : PointerType::Mouse;
            for (World* x : both) x->ctx.update(1);
            Vec2 from = anywhere();
            const auto stacks = a.space.stacks();
            if (what < 9 && !a.space.frames().empty() && n % 3 == 0) {
                const DockFrame& f = *a.space.frames()[n % a.space.frames().size()];
                const DockStack& s = *f.area().stacks().front();
                from = n % 2 ? s.bar().tabRect(0).center() : a.stripPoint(s);
                if (n % 7 == 0) from = {f.bounds().x + 2.3f, f.bounds().center().y + 0.3f};
            } else if (what < 9 && !stacks.empty()) {
                const DockStack& s = *stacks[n % stacks.size()];
                from = what == 0 || s.pageCount() == 0 ? a.stripPoint(s) : s.bar().tabRect(n % s.pageCount()).center();
            }
            from.x += partOfUnit(rng) * 0.3f;  // never where a press before it opened a menu: that is the menu's edge
            const Vec2 over = anywhere();
            Vec2 to = anywhere();
            send(PointerAction::Down, from, t);
            if (t == PointerType::Touch)
                for (World* x : both) x->ctx.update(1);
            send(PointerAction::Move, {from.x + 3.1f, from.y + 30.2f}, t);
            send(PointerAction::Move, over, t);
            checkReflected(a, b, "step " + std::to_string(step) + ", over");
            // Half of the time onto a marker that shows.
            if (const auto* d = dropOverlay(a.win); d && !d->markers().empty() && n % 2)
                to = d->markers()[(n / 8) % d->markers().size()].center() + Vec2{1.3f, 1.7f};
            send(PointerAction::Move, to, t);
            checkReflected(a, b, "step " + std::to_string(step) + ", at the end");
            if (n % 11 == 0) {
                a.key(Key::Escape);
                b.key(Key::Escape);
            }
            send(PointerAction::Up, to, t);
            for (World* x : both) x->ctx.update(0);
            checkReflected(a, b, "step " + std::to_string(step) + ", released");
            CHECK(a.said == b.said);
            b.checkNoneLost();
        }
    }
}

TEST_CASE("dock mirror: a drop goes where the marker shows") {
    for (const LayoutDirection d : kBoth) {
        const bool right = d == kRtl;
        CAPTURE(right);
        for (const bool edge : {false, true})
            for (const DockSide shown : kSides) {
                if (edge && shown == DockSide::Center) continue;
                CAPTURE(edge);
                CAPTURE(static_cast<int>(shown));
                World w({.direction = d, .uneven = true});
                const Rect target = edge ? w.space.bounds() : stackOf(*w.scene).bounds();
                const Vec2 c = content(stackOf(*w.scene)).center();
                w.lift(*w.assets);
                w.pointer(PointerAction::Move, c + Vec2{60, 60});
                const auto* o = dropOverlay(w.win);
                REQUIRE(o != nullptr);
                // The marker that shows at that side: beside the content's middle, or at the area's edge.
                std::optional<Rect> marker;
                for (const Rect m : o->markers()) {
                    const Vec2 at = m.center(), away = edge ? at - target.center() : at - c;
                    const bool mine = edge ? std::max(std::abs(away.x) - target.w * 0.5f, std::abs(away.y) - target.h * 0.5f) > -30
                                           : std::max(std::abs(away.x), std::abs(away.y)) < 60;
                    const bool there = shown == DockSide::Left     ? away.x < -20
                                       : shown == DockSide::Right  ? away.x > 20
                                       : shown == DockSide::Top    ? away.y < -20 && std::abs(away.x) < 20
                                       : shown == DockSide::Bottom ? away.y > 20 && std::abs(away.x) < 20
                                                                   : std::abs(away.x) < 20 && std::abs(away.y) < 20;
                    if (mine && there && (shown != DockSide::Left || std::abs(away.y) < 20) &&
                        (shown != DockSide::Right || std::abs(away.y) < 20))
                        marker = m;
                }
                REQUIRE(marker);
                w.pointer(PointerAction::Move, marker->center());
                REQUIRE(o->hot());
                CHECK(o->markers()[*o->hot()] == *marker);
                // Its sign is filled at the side that it stands for.
                if (shown == DockSide::Left || shown == DockSide::Right) {
                    const Rect sign = marker->inset({8, 8, 8, 8});
                    const float half = sign.w * 0.5f;
                    const Rect middle{sign.x + (shown == DockSide::Left ? half : 2.f), sign.y + 2, half - 2.f, sign.h - 4};
                    CHECK_FALSE(w.drawn(kHotSign, middle.inset({1, 1, 1, 1})));
                    CHECK(w.drawn(kHotSign, {sign.center().x - 0.5f, sign.y - 1, 1, sign.h + 2}));
                }
                const Rect preview = o->preview();
                CHECK(preview.contains(shown == DockSide::Left     ? Vec2{target.x + 3, target.center().y}
                                       : shown == DockSide::Right  ? Vec2{target.x + target.w - 3, target.center().y}
                                       : shown == DockSide::Top    ? Vec2{target.center().x, target.y + 3}
                                       : shown == DockSide::Bottom ? Vec2{target.center().x, target.y + target.h - 3}
                                                                   : content(stackOf(*w.scene)).center()));
                const auto spot = w.space.dropSpotAt(marker->center(), w.data({"assets"}));
                REQUIRE(spot);
                CHECK(spot->side == (right ? otherSide(shown) : shown));
                CHECK(spot->areaEdge == edge);
                CHECK(spot->preview == preview);
                const std::string saved = w.space.saveLayout();  // saving under way changes nothing
                CHECK(saved == w.text());
                w.pointer(PointerAction::Up, marker->center());
                w.ctx.update(0);
                w.checkNoneLost();
                const Rect landed = stackOf(*w.assets).bounds();
                if (shown == DockSide::Center) {
                    CHECK(&stackOf(*w.assets) == &stackOf(*w.scene));
                } else {
                    // Where the preview was, but for the handle between the two.
                    INFO(show(landed), " in ", show(preview));
                    CHECK(near(landed, preview, 8));
                }
            }
    }
}

TEST_CASE("dock mirror: a zone and the area's edge dock at the side under the pointer") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        World w({.direction = d});
        const Rect all = w.space.bounds();
        const Rect in = content(stackOf(*w.scene));
        const Rect whole = stackOf(*w.scene).bounds();
        const auto preview = [&](Vec2 p) {
            const auto s = w.space.dropSpotAt(p, w.data({"assets"}));
            REQUIRE(s);
            CHECK_FALSE(s->marker);
            return *s;
        };
        const DockDropSpot l = preview({all.x + 5, all.y + 200}), r = preview({all.x + all.w - 5, all.y + 200});
        CHECK(near(l.preview, {all.x, all.y, all.w * 0.25f, all.h}));
        CHECK(near(r.preview, {all.x + all.w * 0.75f, all.y, all.w * 0.25f, all.h}));
        CHECK(l.side == (d == kRtl ? DockSide::Right : DockSide::Left));
        CHECK(r.side == (d == kRtl ? DockSide::Left : DockSide::Right));
        const DockDropSpot zl = preview({in.x + in.w * 0.12f, in.y + in.h * 0.6f}), zr = preview({in.x + in.w * 0.88f, in.y + in.h * 0.6f});
        CHECK(near(zl.preview, {whole.x, whole.y, whole.w * 0.5f, whole.h}));
        CHECK(near(zr.preview, {whole.x + whole.w * 0.5f, whole.y, whole.w * 0.5f, whole.h}));
        CHECK(zl.side == l.side);
        CHECK(zr.side == r.side);
        CHECK(preview({in.x + in.w * 0.5f, in.y + in.h * 0.04f}).side == DockSide::Top);
        CHECK(preview({in.x + in.w * 0.5f, in.y + in.h * 0.96f}).side == DockSide::Bottom);
    }
}

TEST_CASE("dock mirror: a tab dropped in a bar goes before the tab at whose start the caret shows") {
    for (const LayoutDirection d : kBoth) {
        const bool right = d == kRtl;
        CAPTURE(right);
        World w({.direction = d});
        const wb::TabBar& bar = stackOf(*w.console).bar();
        const Rect second = bar.tabRect(1);
        const Vec2 at{right ? second.x + second.w - 4 : second.x + 4, second.center().y};
        w.lift(*w.inspector);
        w.pointer(PointerAction::Move, at);
        CHECK(bar.insertIndicator() == std::optional<std::size_t>(1));
        w.pointer(PointerAction::Up, at);
        const DockNode* n = wb::findDockNode(w.space.dockLayout(), stackOf(*w.console).node());
        REQUIRE(n != nullptr);
        CHECK(n->panels == Strings{"console", "inspector", "assets"});
        // A stack dropped on itself changes nothing.
        const std::string before = w.text();
        w.ctx.update(1);
        w.lift(*w.inspector);
        w.dropAt(content(stackOf(*w.console)).center());
        CHECK(w.text() == before);
        w.checkNoneLost();
    }
}

TEST_CASE("dock mirror: the same calls give the reflected picture") {
    World w({.direction = kRtl});
    // scene | inspector: before is right.
    CHECK(stackOf(*w.scene).bounds().x > stackOf(*w.inspector).bounds().x);
    REQUIRE(w.space.dockPanel(*w.assets, *w.scene, DockSide::Left, 0.4f));
    w.ctx.update(0);
    CHECK(stackOf(*w.assets).bounds().x > stackOf(*w.scene).bounds().x);
    REQUIRE(w.space.dockPanelAtEdge(*w.assets, DockSide::Left, 0.2f));
    w.ctx.update(0);
    const Rect a = stackOf(*w.assets).bounds(), all = w.space.bounds();
    CHECK(close(a.x + a.w, all.x + all.w));
    CHECK(close(a.w, all.w * 0.2f, 3));
    // Closed, it comes back where it was, and so does one that a maximised panel hid.
    for (const LayoutDirection d : {kRtl, kLtr}) {
        w.turn(d);
        const Rect at = stackOf(*w.console).bounds();
        REQUIRE(w.console->close());
        w.ctx.update(0);
        REQUIRE(w.space.showPanel(*w.console));
        w.ctx.update(0);
        w.space.setMaximized(w.inspector);
        w.ctx.update(0);
        CHECK(near(stackOf(*w.inspector).bounds(), w.space.bounds()));
        w.space.setMaximized(nullptr);
        w.ctx.update(0);
        CHECK(w.console->isOpen());
        w.checkNoneLost();
        CHECK(near(stackOf(*w.console).bounds(), at));
    }
    // A stack that stays keeps the place of a closed tab.
    REQUIRE(w.space.dockPanel(*w.assets, *w.inspector, DockSide::Center));
    w.ctx.update(0);
    for (const LayoutDirection d : {kRtl, kLtr}) {
        w.turn(d);
        const std::string before = w.text();
        const Rect tab = stackOf(*w.inspector).bar().tabRect(0);
        REQUIRE(w.inspector->close());
        w.turn(opposite(d));
        REQUIRE(w.space.showPanel(*w.inspector));
        w.turn(d);
        w.space.showPanel(*w.assets);
        w.ctx.update(0);
        CHECK(w.text() == before);
        CHECK(near(stackOf(*w.inspector).bar().tabRect(0), tab));
    }
}

TEST_CASE("dock mirror: one file for both") {
    // The same use of the API in both directions saves the same bytes, floats included.
    std::string saved[2];
    for (const LayoutDirection d : kBoth) {
        World w({.direction = d, .uneven = true});
        w.space.dockPanel(*w.assets, *w.scene, DockSide::Left, 0.3f);
        w.space.floatPanel(*w.console, {120, 90, 260, 180});
        w.space.closePanel(*w.inspector);
        w.ctx.update(0);
        saved[d == kRtl] = w.space.saveLayout();
        // Turning changes nothing in it.
        w.turn(opposite(d));
        CHECK(w.space.saveLayout() == saved[d == kRtl]);
        CHECK(frameOf(*w.console)->bounds() == Rect{120, 90, 260, 180});
        w.checkNoneLost();
    }
    CHECK(saved[0] == saved[1]);
    CHECK(saved[0].find("float x=120 y=90 w=260 h=180") != std::string::npos);
    // Loaded in either, one picture is the reflection of the other, but for the frame, which keeps its place.
    World a({.direction = kLtr}), b({.direction = kRtl});
    for (World* w : {&a, &b}) {
        REQUIRE(w->space.restoreLayout(saved[0]));
        w->ctx.update(0);
        CHECK(w->space.saveLayout() == saved[0]);
        CHECK(frameOf(*w->console)->bounds() == Rect{120, 90, 260, 180});
    }
    CHECK(near(stackOf(*b.assets).bounds(), wb::detail::mirrorIn({0, 0, 1000, 0}, stackOf(*a.assets).bounds())));
    CHECK(near(stackOf(*b.scene).bounds(), wb::detail::mirrorIn({0, 0, 1000, 0}, stackOf(*a.scene).bounds())));
    CHECK(stackOf(*b.assets).bounds().x > stackOf(*b.scene).bounds().x);
    // One written by hand, as before this batch.
    const std::string old =
        "dock 1\nmain\n  split horizontal 0.2000 0.8000\n    tabs current=assets\n      panel assets\n"
        "    tabs current=scene\n      panel scene\n      panel console\nfloat x=700 y=300 w=200 h=150\n"
        "  tabs current=inspector\n    panel inspector\n";
    for (World* w : {&a, &b}) {
        REQUIRE(w->space.restoreLayout(old));
        w->ctx.update(0);
        CHECK(w->text() == old);
        CHECK(frameOf(*w->inspector)->bounds() == Rect{700, 300, 200, 150});
    }
    CHECK(close(stackOf(*b.assets).bounds().x + stackOf(*b.assets).bounds().w, 1000));
}

TEST_CASE("dock mirror: a system window keeps its place on the desktop through a save and a load") {
    std::string saved;
    for (const LayoutDirection d : kBoth) {
        World w({.direction = d, .osWindows = true});
        for (DockPanel* p : w.space.panels()) p->setDetachable(true);
        REQUIRE(w.space.floatPanel(*w.console, {1100, 80, 300, 200}));
        w.ctx.update(0);
        REQUIRE(w.space.floatWindows().size() == 1);
        wb::Window& f = *w.space.floatWindows()[0];
        REQUIRE(!w.plat.createdDescs.empty());
        CHECK(w.plat.createdDescs.back().desktopPos == std::optional<Vec2>({1100, 80}));
        w.plat.origins[f.id()] = {1100, 80};
        w.plat.sizes[f.id()] = {300, 200};
        const std::string text = w.space.saveLayout();
        if (saved.empty()) saved = text;
        CHECK(text == saved);
        CHECK(text.find("os desktop=1100,80") != std::string::npos);
        w.turn(opposite(d));
        CHECK(w.space.saveLayout() == saved);
        REQUIRE(w.space.restoreLayout(saved));
        w.ctx.update(0);
        CHECK(w.plat.origins[w.space.floatWindows()[0]->id()] == Vec2{1100, 80});
    }
}

TEST_CASE("dock mirror: a frame's title bar mirrors and its edges resize where they are") {
    for (const LayoutDirection d : kBoth) {
        const bool right = d == kRtl;
        CAPTURE(right);
        World w({.direction = d, .uneven = true});
        const Rect r{300, 200, 320, 220};
        DockFrame& f = w.floatAt(*w.assets, r);
        CHECK(f.bounds() == r);
        const Rect tab = stackOf(*w.assets).bar().tabRect(0);
        if (right) CHECK(close(tab.x + tab.w, r.x + r.w, 6));
        else CHECK(close(tab.x, r.x, 6));
        const Rect button = w.assets->children()[0]->bounds();
        if (right) CHECK(button.center().x > r.center().x);
        else CHECK(button.center().x < r.center().x);
        struct Edge {
            Vec2 at, by;
            Rect want;
            Cursor cursor;
        };
        const Edge edges[] = {
            {{r.x + 2, r.y + 100}, {-30, 0}, {r.x - 30, r.y, r.w + 30, r.h}, Cursor::ResizeH},
            {{r.x + r.w - 2, r.y + 100}, {40, 0}, {r.x, r.y, r.w + 40, r.h}, Cursor::ResizeH},
            {{r.x + 100, r.y + 2}, {0, -20}, {r.x, r.y - 20, r.w, r.h + 20}, Cursor::ResizeV},
            {{r.x + 2, r.y + 2}, {-10, -10}, {r.x - 10, r.y - 10, r.w + 10, r.h + 10}, Cursor::ResizeNWSE},
            {{r.x + r.w - 2, r.y + 2}, {10, -10}, {r.x, r.y - 10, r.w + 10, r.h + 10}, Cursor::ResizeNESW},
            {{r.x + 2, r.y + r.h - 2}, {-10, 10}, {r.x - 10, r.y, r.w + 10, r.h + 10}, Cursor::ResizeNESW},
        };
        for (const Edge& e : edges) {
            f.setFrameRect(r);
            w.ctx.update(1);
            w.pointer(PointerAction::Move, e.at);
            CHECK(w.plat.cursor == e.cursor);
            w.pointer(PointerAction::Down, e.at);
            // Turned while it is held: the same edge goes on.
            w.turn(opposite(d));
            w.pointer(PointerAction::Move, e.at + e.by);
            CHECK(f.bounds() == e.want);
            w.pointer(PointerAction::Up, e.at + e.by);
            w.turn(d);
            CHECK(f.bounds() == e.want);
        }
        // Moved by the empty part of its strip.
        f.setFrameRect(r);
        w.ctx.update(1);
        const Vec2 strip = w.stripPoint(stackOf(*w.assets));
        w.pointer(PointerAction::Down, strip);
        w.pointer(PointerAction::Move, strip + Vec2{-50, 30});
        w.pointer(PointerAction::Up, strip + Vec2{-50, 30});
        CHECK(f.bounds() == Rect{r.x - 50, r.y + 30, r.w, r.h});
    }
}

TEST_CASE("dock mirror: a frame dragged out hangs from the pointer by the corner where its tabs start") {
    for (const LayoutDirection d : kBoth) {
        const bool right = d == kRtl;
        CAPTURE(right);
        World w({.direction = d});
        const Vec2 at{480, 20};  // over the header
        const auto hangs = [&](Rect r) {
            CHECK(r.contains(at));
            CHECK(close(r.y, at.y - DockFrame::kGrabOffset.y));
            CHECK(close(right ? r.x + r.w - at.x : at.x - r.x, DockFrame::kGrabOffset.x));
        };
        w.lift(*w.assets);
        w.dropAt(at);
        REQUIRE(frameOf(*w.assets) != nullptr);
        hangs(frameOf(*w.assets)->bounds());
        CHECK(stackOf(*w.assets).bar().tabRect(0).contains(at));
        // A whole stack, at its own size.
        REQUIRE(w.space.dockBack(*w.assets));
        w.ctx.update(0);
        const Rect was = stackOf(*w.inspector).bounds();
        w.ctx.update(1);
        const Vec2 strip = w.stripPoint(stackOf(*w.inspector));
        w.pointer(PointerAction::Down, strip);
        w.pointer(PointerAction::Move, strip + Vec2{0, 40});
        REQUIRE(w.ctx.dragActive());
        w.dropAt(at);
        REQUIRE(frameOf(*w.inspector) != nullptr);
        CHECK(close(frameOf(*w.inspector)->bounds().w, was.w));
        hangs(frameOf(*w.inspector)->bounds());
        // One whose content needs more room than the panel was given: it grows away from the tabs.
        w.floatAt(*w.console, {50, 100, 100, 100});  // remembered
        REQUIRE(w.space.dockBack(*w.console));
        w.console->layout().minSize = {420, 100};
        w.ctx.update(0);
        REQUIRE(w.space.dockBack(*w.inspector));
        w.ctx.update(0);
        w.lift(*w.console);
        w.dropAt(at);
        REQUIRE(frameOf(*w.console) != nullptr);
        CHECK(frameOf(*w.console)->bounds().w >= 420);
        hangs(frameOf(*w.console)->bounds());
        w.checkNoneLost();
    }
}

TEST_CASE("dock mirror: a system window torn off hangs from the pointer, also at another scale") {
    for (const LayoutDirection d : kBoth)
        for (const float scale : {1.f, 2.f}) {
            const bool right = d == kRtl;
            CAPTURE(right);
            CAPTURE(scale);
            World w({.direction = d, .osWindows = true});
            w.plat.scales[w.win.id()] = scale;
            w.plat.sizes[w.win.id()] = {1000 * scale, 700 * scale};
            for (DockPanel* p : w.space.panels()) p->setDetachable(true);
            w.lift(*w.assets);
            const Vec2 at{1300, 300};
            w.dropAt(at);
            REQUIRE(w.space.floatWindows().size() == 1);
            wb::Window* f = w.space.floatWindows()[0];
            const wb::WindowDesc desc = w.plat.createdDescs.back();
            REQUIRE(desc.desktopPos);
            const Vec2 grab = DockFrame::kGrabOffset;
            const float left = right ? at.x + grab.x - desc.size.w : at.x - grab.x;
            CHECK(close(desc.desktopPos->x, left * scale));
            CHECK(close(desc.desktopPos->y, (at.y - grab.y) * scale));
            CHECK(f->root().children()[0]->layoutDirection() == d);
            // Its only tab dragged out over nothing moves the window, at the size that it has now.
            w.plat.origins[f->id()] = *desc.desktopPos;
            w.plat.scales[f->id()] = scale;
            w.plat.sizes[f->id()] = {500 * scale, 300 * scale};
            f->resize({500, 300});
            w.ctx.update(0);
            const Vec2 origin = *desc.desktopPos;
            w.lift(*w.assets);
            const Vec2 out{900, 800};  // in the window's units
            w.pointerIn(*f, PointerAction::Move, out);
            w.pointerIn(*f, PointerAction::Up, out);
            REQUIRE(w.space.floatWindows().size() == 1);
            REQUIRE(w.space.floatWindows()[0] == f);
            const Vec2 now = w.plat.origins[f->id()];
            const float x = origin.x + (out.x + (right ? grab.x - 500 : -grab.x)) * scale;
            CHECK(close(now.x, x, 0.6f));
            CHECK(close(now.y, origin.y + (out.y - grab.y) * scale, 0.6f));
            // The layout has the same place, in the main window's units.
            REQUIRE(w.space.dockLayout().floats.size() == 1);
            CHECK(close(w.space.dockLayout().floats[0].rect.x, x / scale, 1));
            w.checkNoneLost();
        }
}

TEST_CASE("dock mirror: Float in the tab menu keeps the corner where the tabs start") {
    for (const LayoutDirection d : kBoth) {
        World w({.direction = d});
        w.floatAt(*w.inspector, {20, 60, 180, 200});  // remembered
        REQUIRE(w.space.dockBack(*w.inspector));
        w.ctx.update(1);
        const Rect was = stackOf(*w.inspector).bounds();
        wb::Menu* m = stackOf(*w.inspector).bar().contextMenu();
        REQUIRE(m != nullptr);
        const Vec2 c = w.tabCentre(*w.inspector);
        w.pointer(PointerAction::Down, c, PointerType::Mouse, 2);
        w.pointer(PointerAction::Up, c, PointerType::Mouse, 2);
        REQUIRE(m->isOpen());
        CHECK(m->layoutDirection() == d);
        const auto find = [&](const auto& self, const wb::Widget& x) -> const wb::MenuItem* {
            if (const auto* it = dynamic_cast<const wb::MenuItem*>(&x); it && it->text() == "Float") return it;
            for (const auto& k : x.children())
                if (const wb::MenuItem* it = self(self, *k)) return it;
            return nullptr;
        };
        const wb::MenuItem* item = find(find, *m);
        REQUIRE(item != nullptr);
        const Vec2 at = item->bounds().center();
        w.pointer(PointerAction::Down, at);
        w.pointer(PointerAction::Up, at);
        w.ctx.update(0);
        REQUIRE(frameOf(*w.inspector) != nullptr);
        const Rect r = frameOf(*w.inspector)->bounds();
        CHECK(close(r.w, 180));
        CHECK(close(r.y, was.y));
        if (d == kRtl) CHECK(close(r.x + r.w, was.x + was.w));
        else CHECK(close(r.x, was.x));
        // A panel that needs more than the remembered width: the frame grows from that corner.
        REQUIRE(w.space.dockBack(*w.inspector));
        w.inspector->layout().minSize = {230, 100};
        w.ctx.update(1);
        const Rect wide = stackOf(*w.inspector).bounds();
        const Vec2 again = w.tabCentre(*w.inspector);
        w.pointer(PointerAction::Down, again, PointerType::Mouse, 2);
        w.pointer(PointerAction::Up, again, PointerType::Mouse, 2);
        item = find(find, *stackOf(*w.inspector).bar().contextMenu());
        REQUIRE(item != nullptr);
        w.pointer(PointerAction::Down, item->bounds().center());
        w.pointer(PointerAction::Up, item->bounds().center());
        w.ctx.update(0);
        REQUIRE(frameOf(*w.inspector) != nullptr);
        const Rect g = frameOf(*w.inspector)->bounds();
        CHECK(g.w >= 230);
        if (d == kRtl) CHECK(close(g.x + g.w, wide.x + wide.w));
        else CHECK(close(g.x, wide.x));
    }
}

TEST_CASE("dock mirror: frames and system windows take the direction of their dock") {
    for (const LayoutDirection outer : kBoth) {
        const LayoutDirection own = opposite(outer);
        CAPTURE(static_cast<int>(outer));
        World w({.direction = outer, .osWindows = true});
        w.assets->setDetachable(true);
        DockFrame& f = w.floatAt(*w.console, {200, 150, 320, 220});
        REQUIRE(w.space.floatPanel(*w.assets, {1100, 80, 300, 200}));
        w.ctx.update(0);
        REQUIRE(w.space.floatWindows().size() == 1);
        wb::Window& os = *w.space.floatWindows()[0];
        const auto check = [&](LayoutDirection d) {
            CAPTURE(static_cast<int>(d));
            for (DockPanel* p : {w.scene, w.console, w.assets}) {
                const wb::TabBar& bar = stackOf(*p).bar();
                CHECK(p->layoutDirection() == d);
                CHECK(bar.layoutDirection() == d);
                const Rect tab = bar.tabRect(0), b = bar.bounds();
                if (d == kRtl) CHECK(close(tab.x + tab.w, b.x + b.w));
                else CHECK(close(tab.x, b.x));
            }
            CHECK(f.bounds() == Rect{200, 150, 320, 220});
        };
        check(outer);
        // Set on the dock, then on a widget around it, then on that widget's window: each is heard at once.
        w.space.setLayoutDirection(own);
        w.ctx.update(0);
        check(own);
        w.space.setLayoutDirection(std::nullopt);
        w.ctx.update(0);
        check(outer);
        w.col.setLayoutDirection(own);
        w.ctx.update(0);
        check(own);
        // A direction that an app sets on a frame itself still counts there.
        f.setLayoutDirection(outer);
        w.ctx.update(0);
        CHECK(w.console->layoutDirection() == outer);
        CHECK(w.assets->layoutDirection() == own);
        f.setLayoutDirection(std::nullopt);
        w.ctx.update(0);
        check(own);
        // The menu of a frame's tabs, open while the dock turns, turns with it.
        wb::Menu* m = stackOf(*w.console).bar().contextMenu();
        REQUIRE(m != nullptr);
        const Vec2 c = w.tabCentre(*w.console);
        w.pointer(PointerAction::Down, c, PointerType::Mouse, 2);
        w.pointer(PointerAction::Up, c, PointerType::Mouse, 2);
        REQUIRE(m->isOpen());
        const Rect at = m->bounds();
        w.col.setLayoutDirection(std::nullopt);
        w.ctx.update(0);
        check(outer);
        REQUIRE(m->isOpen());
        CHECK(m->bounds().x != at.x);
        w.key(Key::Escape);
        // A drop in the frame and in the system window goes by the dock's direction.
        w.space.setLayoutDirection(own);
        w.ctx.update(0);
        const Rect in = f.area().bounds();
        const auto spot = f.area().dropSpotAt({in.x + 4, in.center().y + 30}, w.data({"scene"}));
        REQUIRE(spot);
        CHECK(spot->side == (own == kRtl ? DockSide::Right : DockSide::Left));
        CHECK(close(spot->preview.x, in.x));
        const auto& area = dynamic_cast<const wb::DockArea&>(*os.root().children()[0]);
        const Rect oin = area.bounds();
        w.inspector->setDetachable(true);
        const auto there = area.dropSpotAt({oin.x + 4, oin.center().y + 30}, w.data({"inspector"}));
        REQUIRE(there);
        CHECK(there->side == (own == kRtl ? DockSide::Right : DockSide::Left));
    }
}

TEST_CASE("dock mirror: switching with a panel under the pointer") {
    for (const LayoutDirection d : kBoth)
        for (const bool pick : {false, true}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(pick);
            World w({.direction = d, .uneven = true});
            if (pick) {
                REQUIRE(w.space.beginDockTo(*w.assets));
                w.ctx.update(0);
            } else {
                w.lift(*w.assets);
            }
            // On the left marker of the scene's stack.
            const Vec2 c = content(stackOf(*w.scene)).center();
            const Vec2 p{c.x - 40, c.y};
            w.pointer(PointerAction::Move, p);
            const auto* o = dropOverlay(w.win);
            REQUIRE(o != nullptr);
            REQUIRE(o->hot());
            const Rect before = o->preview();
            w.turn(opposite(d));
            // As if the pointer came here now.
            REQUIRE(dropOverlay(w.win) == o);
            const auto spot = w.space.dropSpotAt(p, w.data({"assets"}));
            REQUIRE(spot);
            CHECK(o->preview() == spot->preview);
            CHECK(o->preview() != before);
            const std::vector<Rect> markers(o->markers().begin(), o->markers().end());
            const auto hot = o->hot();
            w.pointer(PointerAction::Move, p + Vec2{0.25f, 0});
            CHECK(markers == std::vector<Rect>(o->markers().begin(), o->markers().end()));
            CHECK(hot == o->hot());
            w.pointer(PointerAction::Move, p);
            const Rect preview = o->preview();
            // Turned again and back, and dropped without a move: it lands in what shows.
            w.turn(d);
            w.turn(opposite(d));
            CHECK(o->preview() == preview);
            if (pick) w.pointer(PointerAction::Down, p);
            w.pointer(PointerAction::Up, p);
            w.ctx.update(0);
            CHECK_FALSE(w.ctx.dragActive());
            w.checkNoneLost();
            const Rect landed = stackOf(*w.assets).bounds();
            INFO(show(landed), " in ", show(preview));
            CHECK((spot->side == DockSide::Center || near(landed, preview, 8)));
            CHECK(landed.contains(preview.center()));
        }
}

TEST_CASE("dock mirror: a window resized under a dragged panel shows its markers anew") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        World w({.direction = d});
        w.lift(*w.assets);
        const Vec2 p{420, 200};
        w.pointer(PointerAction::Move, p);
        const auto* o = dropOverlay(w.win);
        REQUIRE(o != nullptr);
        const std::vector<Rect> before(o->markers().begin(), o->markers().end());
        w.resize({760, 600});
        const std::vector<Rect> after(o->markers().begin(), o->markers().end());
        CHECK(after != before);
        const auto spot = w.space.dropSpotAt(p, w.data({"assets"}));
        REQUIRE(spot);
        CHECK(o->preview() == spot->preview);
        w.pointer(PointerAction::Move, p + Vec2{0.25f, 0});
        CHECK(after == std::vector<Rect>(o->markers().begin(), o->markers().end()));
        w.pointer(PointerAction::Up, p);
        w.checkNoneLost();
        // A frame held over the dock.
        DockFrame& f = w.floatAt(*w.inspector, {200, 150, 260, 200});
        w.ctx.update(1);
        const Vec2 strip = w.stripPoint(stackOf(*w.inspector));
        w.pointer(PointerAction::Down, strip);
        const auto* pressed = dropOverlay(w.win);
        if (pressed) {  // a turn before the first move
            w.turn(opposite(d));
            const std::vector<Rect> now(pressed->markers().begin(), pressed->markers().end());
            w.pointer(PointerAction::Move, strip);
            CHECK(now == std::vector<Rect>(pressed->markers().begin(), pressed->markers().end()));
            w.turn(d);
        }
        const Vec2 c = content(stackOf(*w.console)).center();  // another stack than the press was over
        w.pointer(PointerAction::Move, c);
        const Rect held = f.bounds();
        const auto* m = dropOverlay(w.win);
        REQUIRE(m != nullptr);
        REQUIRE_FALSE(m->markers().empty());
        const std::vector<Rect> first(m->markers().begin(), m->markers().end());
        w.resize({900, 640});
        CHECK(first != std::vector<Rect>(m->markers().begin(), m->markers().end()));
        w.turn(opposite(d));
        const std::vector<Rect> turned(m->markers().begin(), m->markers().end());
        const Rect preview = m->preview();
        CHECK(f.bounds() == held);
        w.pointer(PointerAction::Move, c);  // the same place: nothing to correct
        CHECK(turned == std::vector<Rect>(m->markers().begin(), m->markers().end()));
        CHECK(preview == m->preview());
        // Onto the left marker of the stack under it, and released there.
        const DockStack* under = w.space.stackAt(c);
        REQUIRE(under != nullptr);
        const Vec2 mid = content(*under).center(), left{mid.x - 40, mid.y};
        w.pointer(PointerAction::Move, left);
        REQUIRE(m->hot());
        const Rect want = m->preview();
        CHECK(close(want.x, under->bounds().x));
        w.pointer(PointerAction::Up, left);
        w.ctx.update(0);
        CHECK(w.space.frames().empty());
        CHECK(near(stackOf(*w.inspector).bounds(), want, 8));
        w.checkNoneLost();
    }
}

TEST_CASE("dock mirror: a frame that a smaller window moves under a dragged panel takes its markers along") {
    // Also with a frame whose inside is laid out anew before the frame is moved.
    for (const bool inside : {false, true})
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        CAPTURE(inside);
        World w({.direction = d});
        DockFrame& f = w.floatAt(*w.inspector, {740, 150, 220, 300});
        w.lift(*w.assets);
        const Vec2 p{625, 260};
        w.pointer(PointerAction::Move, p);
        CHECK_FALSE(f.bounds().contains(p));
        if (inside) w.inspector->add<wb::Label>("more");
        w.resize({640, 640});
        REQUIRE(f.bounds().contains(p));
        const auto* o = dropOverlay(w.win);
        REQUIRE(o != nullptr);
        CHECK(o->area() == &f.area());
        const std::vector<Rect> markers(o->markers().begin(), o->markers().end());
        w.pointer(PointerAction::Move, p);
        CHECK(markers == std::vector<Rect>(o->markers().begin(), o->markers().end()));
        w.pointer(PointerAction::Up, p);
        w.checkNoneLost();
        CHECK(frameOf(*w.assets) == &f);
    }
}

TEST_CASE("dock mirror: a panel closed as the layout turns under a dragged one") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        World w({.direction = d});
        w.lift(*w.assets);
        const Vec2 p{420, 200};
        w.pointer(PointerAction::Move, p);
        const auto* o = dropOverlay(w.win);
        REQUIRE(o != nullptr);
        // Until the next layout a drop goes by what shows.
        const auto shown = w.space.dropSpotAt(p, w.data({"assets"}));
        w.ctx.setLayoutDirection(opposite(d));
        const auto still = w.space.dropSpotAt(p, w.data({"assets"}));
        REQUIRE(shown);
        REQUIRE(still);
        CHECK(shown->side == still->side);
        CHECK(shown->preview == still->preview);
        const Vec2 edge{w.space.bounds().x + 5, 200};
        w.ctx.setLayoutDirection(d);
        const auto edgeShown = w.space.dropSpotAt(edge, w.data({"assets"}));
        w.ctx.setLayoutDirection(opposite(d));
        const auto edgeStill = w.space.dropSpotAt(edge, w.data({"assets"}));
        REQUIRE(edgeShown);
        REQUIRE(edgeStill);
        CHECK(edgeShown->side == edgeStill->side);
        // The inspector's room goes to the scene in the same update.
        REQUIRE(w.inspector->close());
        w.ctx.update(0);
        const std::vector<Rect> markers(o->markers().begin(), o->markers().end());
        const Rect preview = o->preview();
        w.pointer(PointerAction::Move, p);
        CHECK(markers == std::vector<Rect>(o->markers().begin(), o->markers().end()));
        CHECK(preview == o->preview());
        w.pointer(PointerAction::Up, p);
        w.checkNoneLost();
    }
}

TEST_CASE("dock mirror: a panel removed as the layout turns under a dragged one") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        World w({.direction = d});
        w.lift(*w.assets);
        const Vec2 p{420, 200};
        w.pointer(PointerAction::Move, p);
        const auto* o = dropOverlay(w.win);
        REQUIRE(o != nullptr);
        // Its stack goes only after the first layout of the update, in which the dock turns.
        w.ctx.setLayoutDirection(opposite(d));
        w.inspector->remove(wb::Transition::Immediate);
        w.ctx.update(0);
        const std::vector<Rect> markers(o->markers().begin(), o->markers().end());
        w.pointer(PointerAction::Move, p);
        CHECK(markers == std::vector<Rect>(o->markers().begin(), o->markers().end()));
        w.pointer(PointerAction::Up, p);
        w.checkNoneLost();
    }
}

TEST_CASE("dock mirror: a window that turns around a dock with a direction of its own") {
    enum class Turn { Window, Container, Both };
    for (const LayoutDirection d : kBoth)
        for (const Turn turn : {Turn::Window, Turn::Container, Turn::Both})
            for (const bool frame : {false, true})
                for (const bool drop : {false, true}) {
                    CAPTURE(static_cast<int>(d));
                    CAPTURE(static_cast<int>(turn));
                    CAPTURE(frame);
                    World w({.direction = d, .uneven = true, .sidebar = turn != Turn::Both});
                    // Both: the window turns, and the dock is set to go on as before.
                    if (turn != Turn::Both) w.space.setLayoutDirection(d);
                    w.ctx.update(0);
                    DockPanel& held = *w.assets;
                    if (frame) {
                        w.floatAt(held, {420, 420, 260, 200});
                        w.ctx.update(1);
                        w.pointer(PointerAction::Down, w.stripPoint(stackOf(held)));
                    } else {
                        w.lift(held);
                    }
                    // On the marker for a side of the scene.
                    const Vec2 mid = content(stackOf(*w.scene)).center();
                    w.pointer(PointerAction::Move, mid);
                    w.pointer(PointerAction::Move, mid - Vec2{40, 0});
                    const Vec2 at = mid - Vec2{40, 0};
                    const auto* o = dropOverlay(w.win);
                    REQUIRE(o != nullptr);
                    REQUIRE(o->hot());
                    const Rect was = w.space.bounds();
                    if (turn == Turn::Container) w.col.setLayoutDirection(opposite(d));
                    else w.ctx.setLayoutDirection(opposite(d));
                    if (turn == Turn::Both) w.space.setLayoutDirection(d);
                    w.ctx.update(0);
                    REQUIRE(w.space.bounds().x != was.x);
                    REQUIRE(w.space.layoutDirection() == d);
                    const std::vector<Rect> markers(o->markers().begin(), o->markers().end());
                    const Rect preview = o->preview();
                    const auto hot = o->hot();
                    const auto spot = w.space.dropSpotAt(at, w.data({"assets"}));
                    if (!frame) CHECK(preview == (spot ? spot->preview : Rect{}));
                    if (!drop) {
                        w.pointer(PointerAction::Move, at);  // the same place: nothing to correct
                        CHECK(markers == std::vector<Rect>(o->markers().begin(), o->markers().end()));
                        CHECK(preview == o->preview());
                        CHECK(hot == o->hot());
                    }
                    // Released there, or on a renewed marker for a side.
                    Rect want = preview;
                    bool into = !frame && spot && spot->side == DockSide::Center;
                    Vec2 to = at;
                    if (!drop) {
                        REQUIRE(o->markers().size() > 1);
                        to = o->markers()[1].center();
                        w.pointer(PointerAction::Move, to);
                        REQUIRE(o->hot());
                        want = o->preview();
                        into = false;
                    }
                    w.pointer(PointerAction::Up, to);
                    w.ctx.update(0);
                    // Into a stack the preview is the stack's content.
                    if (want.w > 0) CHECK(near(into ? content(stackOf(held)) : stackOf(held).bounds(), want, 8));
                    w.checkNoneLost();
                }
}

TEST_CASE("dock mirror: a system window that cannot be made leaves a frame that hangs from the pointer") {
    for (const LayoutDirection d : kBoth) {
        CAPTURE(static_cast<int>(d));
        World w({.direction = d, .osWindows = true});
        for (DockPanel* p : w.space.panels()) p->setDetachable(true);
        w.assets->layout().minSize = {470, 100};  // wider than a new float
        w.ctx.update(0);
        w.plat.throwOnCreate = true;
        w.lift(*w.assets);
        const Vec2 at{600, 20};  // over the header, where no area is
        w.pointer(PointerAction::Move, at);
        w.pointer(PointerAction::Up, at);
        w.ctx.update(0);
        CHECK(w.space.floatWindows().empty());
        REQUIRE(frameOf(*w.assets) != nullptr);
        const Rect r = frameOf(*w.assets)->bounds();
        CHECK(r.w >= 470);
        const Vec2 grab = DockFrame::kGrabOffset;
        if (d == kRtl) CHECK(close(r.x + r.w, at.x + grab.x));
        else CHECK(close(r.x, at.x - grab.x));
        w.checkNoneLost();
    }
}

TEST_CASE("dock mirror: a panel closed or removed while one is dragged") {
    World w({.direction = kRtl});
    w.lift(*w.assets);
    w.pointer(PointerAction::Move, content(stackOf(*w.inspector)).center() + Vec2{-40, 0});
    REQUIRE(w.inspector->close());  // the one under the pointer
    w.ctx.update(0);
    w.turn(kLtr);
    w.turn(kRtl);
    const auto* o = dropOverlay(w.win);
    REQUIRE(o != nullptr);
    const Vec2 p{300, 300};
    w.pointer(PointerAction::Move, p);
    const Rect preview = o->preview();
    w.pointer(PointerAction::Up, p);
    w.ctx.update(0);
    w.checkNoneLost();
    CHECK(stackOf(*w.assets).bounds().contains(preview.center()));
    // The dragged one itself: the drag ends, turned at the same moment.
    w.ctx.update(1);
    w.lift(*w.assets);
    w.pointer(PointerAction::Move, p);
    REQUIRE(w.assets->close());
    w.turn(kLtr);
    CHECK_FALSE(w.ctx.dragActive());
    CHECK(dropOverlay(w.win) == nullptr);
    w.checkNoneLost();
    REQUIRE(w.space.showPanel(*w.assets));
    w.ctx.update(0);
    w.lift(*w.assets);
    w.assets->remove(wb::Transition::Immediate);
    w.turn(kRtl);
    CHECK_FALSE(w.ctx.dragActive());
    w.checkNoneLost();
}

TEST_CASE("dock mirror: random use with turns loses no panel") {
    for (unsigned seed = 0; seed < 40; ++seed) {
        CAPTURE(seed);
        std::mt19937 rng(seed);
        World w({.direction = seed % 2 ? kRtl : kLtr, .osWindows = seed % 3 == 0, .uneven = seed % 4 == 1});
        if (seed % 3 == 0) w.console->setDetachable(true), w.assets->setDetachable(true);
        std::string saved = w.space.saveLayout();
        const auto anywhere = [&](float over) {
            return Vec2{static_cast<float>(rng() % 1300) - over, static_cast<float>(rng() % 900) - over};
        };
        bool held = false;
        for (int step = 0; step < 120; ++step) {
            CAPTURE(step);
            const auto ps = w.space.panels();
            DockPanel& p = *ps[rng() % ps.size()];
            switch (rng() % 12) {
            case 0: case 1: case 2:
                if (!held && p.isOpen() && p.window() == &w.win && p.parent()->visible()) {
                    w.ctx.update(1);
                    const DockStack& s = stackOf(p);
                    const Vec2 at = rng() % 4 ? w.tabCentre(p) : w.stripPoint(s);
                    w.pointer(PointerAction::Down, at);
                    w.pointer(PointerAction::Move, at + Vec2{0, 40});
                    held = true;
                }
                break;
            case 3: case 4: w.pointer(PointerAction::Move, anywhere(60)); break;
            case 5: case 6: {
                Vec2 at = anywhere(60);
                if (const auto* o = dropOverlay(w.win); o && !o->markers().empty()) at = o->markers()[rng() % o->markers().size()].center();
                w.pointer(PointerAction::Move, at);
                w.pointer(PointerAction::Up, at);
                held = false;
                break;
            }
            case 7: w.turn(rng() % 2 ? kRtl : kLtr); break;
            case 8: w.resize({500 + static_cast<float>(rng() % 700), 400 + static_cast<float>(rng() % 400)}); break;
            case 9: rng() % 2 ? p.close() : w.space.showPanel(p); break;
            case 10:
                if (rng() % 2) saved = w.space.saveLayout();
                else CHECK(w.space.restoreLayout(saved));
                break;
            default: w.space.setLayoutDirection(rng() % 2 ? std::optional(rng() % 2 ? kRtl : kLtr) : std::nullopt); break;
            }
            w.ctx.update(0);
            w.checkNoneLost();
            for (const DockPanel* q : w.space.panels()) CHECK(q->layoutDirection() == w.space.layoutDirection());
        }
    }
}
