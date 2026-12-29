#pragma once

// The mirror test's stage (tests/core/test_mirror.cpp): a right-to-left layout is the exact
// reflection of the left-to-right one.
//
// A scenario builds widgets in Stage::col and calls Stage::check() in each state. It is played twice,
// left to right and then right to left, each time with a Context of its own, and the two plays are
// compared step by step. A check() compares, reflected in the window:
// - bounds() of every visible widget;
// - the rectangle of every accessibility node, parts included;
// - the box of everything drawn, cut to its clip: each connected piece of the draw list's triangles, with
//   its colour, and each run of text with its text. The shape inside a box is not compared, so a
//   tick mark or a word may read the same both ways.
//
//     MIRROR_CASE(slider, "a slider") {
//         auto& w = s.col.add<wb::Slider>(0, 100, 50);
//         s.check("at rest");
//         s.probe("the track", {w.bounds().center()}, [&] { return std::to_string(w.value()); });
//     }
//
// Input is written as for left to right. The first play notes each point, and the second uses the
// reflection of that point, whatever the scenario gives then: a press lands at the reflected
// place even where a widget failed to mirror. Drags, wheel, arrow keys and D-pad are turned round too.
//
// Text is placed on whole pixels, and so are its glyphs. That is no exact reflection where a place
// has a fraction, so a scenario uses whole, even sizes. The stage's font has cells of an even width.
// A text that starts or ends with a blank has a box that leaves it out: avoid it.
//
// A point on the left edge of a box is in the box, and its reflection, on the right edge, is not: give
// points inside a box.
//
// A widget that stands in the middle, or fills the window, passes whether it mirrors or not: give it
// a place at one side, or uneven parts.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "mirror.hpp"
#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widget.hpp"

namespace wb::test::mirror {

struct Setup {
    float width = 640, height = 480;
    float scale = 1;  // physical pixels for a layout unit
    float tolerance = 0.02f;  // layout units
};

// MonoTestFont with cells of a whole, even width, whose glyphs carry as uv which text they are of and
// their place in it. So a draw list says what was drawn.
class StageFont : public MonoTestFont {
public:
    explicit StageFont(std::vector<std::string>* texts) : texts_(texts) {}
    static constexpr float kFirst = 1000;  // real uv are 0 to 1

    FontMetrics metrics(std::string_view family, float size, float scale) override {
        return MonoTestFont::metrics(family, even(size), scale);
    }
    Size measure(std::string_view t, std::string_view family, float size, float scale,
                 const TextOptions& o) override {
        return MonoTestFont::shape(t, family, even(size), scale, o).size;
    }
    GlyphRun shape(std::string_view t, std::string_view family, float size, float scale,
                   const TextOptions& o) override {
        GlyphRun run = MonoTestFont::shape(t, family, even(size), scale, o);
        sign(run, std::string(t));
        return run;
    }
    GlyphRun shapeRunsFor(std::span<const TextRun> runs, float scale, const TextOptions& o) override {
        GlyphRun run = MonoTestFont::shapeRunsFor(runs, scale, o);
        std::string t;
        for (const TextRun& r : runs) t += r.utf8;
        sign(run, std::move(t));
        return run;
    }
    std::vector<CaretStop> caretStops(std::string_view t, std::string_view family, float size,
                                      float scale) override {
        return MonoTestFont::caretStops(t, family, even(size), scale);
    }
    std::vector<CaretStop> caretStopsFor(std::string_view t, const FontKey& font, float size, float scale,
                                         const TextOptions& o) override {
        return MonoTestFont::caretStopsFor(t, font, even(size), scale, o);
    }

private:
    // The size whose cell (0.6 of it) is an even number of units; what is no size stays none.
    static float even(float size) {
        if (!std::isfinite(size) || size <= 0) return size;
        return std::max(1.f, std::round(0.3f * size)) * 2.f / 0.6f;
    }
    void sign(GlyphRun& run, std::string text) {
        const float n = kFirst + static_cast<float>(texts_->size());
        texts_->push_back(std::move(text));
        for (std::size_t i = 0; i < run.uv.size(); ++i) run.uv[i] = {n, static_cast<float>(i), 0, 0};
    }
    std::vector<std::string>* texts_;
};

// One thing with a place: a widget, an accessibility node, or something drawn.
struct Item {
    std::string what;  // the same in both plays
    Rect rect;         // layout units
    std::array<float, 4> color{};  // drawn only: the vertices' mean, 0 to 255 each
    std::string where;             // drawn only: the widget it lies on
};

// What one window showed at a check.
struct Shot {
    float width = 0;  // the window's
    std::vector<Item> widgets, nodes, drawn;
};

// --- comparing ---

inline Rect reflect(Rect r, float width) { return wb::detail::mirrorIn({0, 0, width, 0}, r); }

inline std::string text(Rect r) {
    char out[96];
    std::snprintf(out, sizeof out, "{x %.6g, y %.6g, w %.6g, h %.6g}", static_cast<double>(r.x),
                  static_cast<double>(r.y), static_cast<double>(r.w), static_cast<double>(r.h));
    return out;
}

inline bool sameRect(Rect a, Rect b, float tolerance) {
    const auto close = [&](float x, float y) { return std::abs(x - y) <= tolerance; };
    return close(a.x, b.x) && close(a.y, b.y) && close(a.w, b.w) && close(a.h, b.h);
}

// The same kind of thing, in the same colour (a mean may differ by its rounding).
inline bool alike(const Item& a, const Item& b) {
    if (a.what != b.what) return false;
    for (std::size_t i = 0; i < 4; ++i)
        if (std::abs(a.color[i] - b.color[i]) > 2) return false;
    return true;
}

inline std::string misplaced(const std::string& name, Rect ltr, Rect want, const std::string& got) {
    return name + ": " + text(ltr) + " left to right, so " + text(want) + " right to left, but it is " + got;
}

// Widgets or nodes: both plays have the same ones in the same order.
inline void compareInOrder(const std::vector<Item>& ltr, const std::vector<Item>& rtl, float width, float tolerance,
                           std::string_view kind, std::vector<std::string>& out) {
    const std::size_t n = std::min(ltr.size(), rtl.size());
    for (std::size_t i = 0; i < n; ++i) {
        const Item &a = ltr[i], &b = rtl[i];
        if (a.what != b.what) {
            out.push_back(std::string(kind) + " differ: " + a.what + " left to right, " + b.what +
                          " in its place right to left");
            return;  // the rest are out of step
        }
        if (a.rect.empty() && b.rect.empty() && kind == "nodes") continue;  // out of view in both
        const Rect want = reflect(a.rect, width);
        if (!sameRect(want, b.rect, tolerance)) out.push_back(misplaced(a.what, a.rect, want, "at " + text(b.rect)));
    }
    if (ltr.size() != rtl.size())
        out.push_back(std::to_string(ltr.size()) + " " + std::string(kind) + " left to right, " +
                      std::to_string(rtl.size()) + " right to left; the first without a partner is " +
                      (ltr.size() > n ? ltr[n].what : rtl[n].what));
}

// What is drawn may come in another order: each box needs a partner of its own at the reflected place.
inline void compareDrawn(const std::vector<Item>& ltr, const std::vector<Item>& rtl, float width, float tolerance,
                         std::vector<std::string>& out) {
    std::vector<char> used(rtl.size(), 0);
    const auto partner = [&](const Item& a, const Rect* at) -> const Item* {
        for (std::size_t i = 0; i < rtl.size(); ++i) {
            if (used[i] || !alike(a, rtl[i]) || (at && !sameRect(*at, rtl[i].rect, tolerance))) continue;
            used[i] = 1;
            return &rtl[i];
        }
        return nullptr;
    };
    std::vector<const Item*> alone;
    for (const Item& a : ltr) {
        const Rect want = reflect(a.rect, width);
        if (!partner(a, &want)) alone.push_back(&a);
    }
    for (const Item* a : alone) {
        const Rect want = reflect(a->rect, width);
        const Item* b = partner(*a, nullptr);
        out.push_back(misplaced(a->what + " on " + a->where, a->rect, want,
                                b ? "drawn at " + text(b->rect) : std::string("not drawn, nor another like it")));
    }
    for (std::size_t i = 0; i < rtl.size(); ++i)
        if (!used[i])
            out.push_back(rtl[i].what + " on " + rtl[i].where + ": drawn at " + text(rtl[i].rect) +
                          " right to left, and nothing like it left to right at " + text(reflect(rtl[i].rect, width)));
}

// What is wrong with `rtl` as the reflection of `ltr`: a line for each fault.
inline std::vector<std::string> faults(const Shot& ltr, const Shot& rtl, float tolerance) {
    std::vector<std::string> out;
    compareInOrder(ltr.widgets, rtl.widgets, ltr.width, tolerance, "widgets", out);
    compareInOrder(ltr.nodes, rtl.nodes, ltr.width, tolerance, "nodes", out);
    compareDrawn(ltr.drawn, rtl.drawn, ltr.width, tolerance, out);
    return out;
}

// --- what is drawn ---

// The boxes of a draw list's connected pieces, in layout units. Triangles are connected by a vertex they
// share. Glyphs of `texts` (StageFont's) are one box for each time a text is drawn.
inline std::vector<Item> drawnItems(const DrawList& list, float scale, const std::vector<std::string>& texts) {
    std::vector<std::uint32_t> parent(list.vertices.size());
    std::iota(parent.begin(), parent.end(), 0u);
    const auto root = [&](std::uint32_t v) {
        while (parent[v] != v) v = parent[v] = parent[parent[v]];
        return v;
    };
    // Layer and Backdrop only composite what other commands drew.
    const auto content = [](const DrawCmd& c) { return c.effect != Effect::Layer && c.effect != Effect::Backdrop; };
    for (const DrawCmd& c : list.commands) {
        if (!content(c)) continue;
        for (std::uint32_t i = 0; i + 2 < c.indexCount; i += 3) {
            const std::uint32_t* t = &list.indices[c.indexOffset + i];
            parent[root(t[1])] = root(t[0]);
            parent[root(t[2])] = root(t[0]);
        }
    }
    struct Piece {
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        Rect clip;
        std::array<double, 4> sum{};
        double count = 0;
        Effect effect = Effect::Solid;
        std::uint32_t texture = 0;
        std::optional<Vec2> glyph;  // which text, and the glyph's place in it
    };
    std::vector<Piece> pieces;  // in the order of drawing
    std::map<std::uint32_t, std::size_t> pieceOf;
    std::vector<char> seen(list.vertices.size(), 0);
    for (const DrawCmd& c : list.commands) {
        if (!content(c)) continue;
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            const std::uint32_t at = list.indices[c.indexOffset + i];
            if (std::exchange(seen[at], char{1})) continue;
            const Vertex& v = list.vertices[at];
            const auto [it, isNew] = pieceOf.try_emplace(root(at), pieces.size());
            if (isNew) {
                Piece p;
                p.x0 = p.x1 = v.pos.x;
                p.y0 = p.y1 = v.pos.y;
                p.clip = c.clip;
                p.effect = c.effect;
                p.texture = static_cast<std::uint32_t>(c.texture);
                if (c.effect == Effect::Textured && v.uv.x >= StageFont::kFirst) p.glyph = v.uv;
                pieces.push_back(p);
            }
            Piece& p = pieces[it->second];
            p.x0 = std::min(p.x0, v.pos.x);
            p.y0 = std::min(p.y0, v.pos.y);
            p.x1 = std::max(p.x1, v.pos.x);
            p.y1 = std::max(p.y1, v.pos.y);
            for (std::size_t k = 0; k < 4; ++k) p.sum[k] += (v.color >> (8 * k)) & 0xFFu;
            p.count += 1;
        }
    }
    const auto unite = [](Rect a, Rect b) {
        const float x = std::min(a.x, b.x), y = std::min(a.y, b.y);
        return Rect{x, y, std::max(a.x + a.w, b.x + b.w) - x, std::max(a.y + a.h, b.y + b.h) - y};
    };
    std::vector<Item> out;
    std::vector<double> weights;  // per item: its vertices, for the mean colour
    std::optional<Vec2> glyphBefore;
    for (const Piece& p : pieces) {
        const Rect px = Rect{p.x0, p.y0, p.x1 - p.x0, p.y1 - p.y0}.intersect(p.clip);
        if (px.empty()) continue;  // cut away: this glyph's run goes on after it
        const Rect r{px.x / scale, px.y / scale, px.w / scale, px.h / scale};
        Item item;
        item.rect = r;
        for (std::size_t k = 0; k < 4; ++k) item.color[k] = static_cast<float>(p.sum[k] / p.count);
        if (p.glyph) {
            const bool goesOn = glyphBefore && glyphBefore->x == p.glyph->x && glyphBefore->y < p.glyph->y;
            glyphBefore = p.glyph;
            if (goesOn) {
                Item& run = out.back();
                const double w = weights.back();
                run.rect = unite(run.rect, r);
                for (std::size_t k = 0; k < 4; ++k)
                    run.color[k] = static_cast<float>((run.color[k] * w + p.sum[k]) / (w + p.count));
                weights.back() += p.count;
                continue;
            }
            const auto n = static_cast<std::size_t>(p.glyph->x - StageFont::kFirst);
            item.what = "the text \"" + (n < texts.size() ? texts[n] : std::string("?")) + "\"";
        } else {
            glyphBefore.reset();
            item.what = p.effect == Effect::Shadow  ? "a shadow"
                        : p.effect == Effect::Solid ? "a shape"
                                                    : "a picture (texture " + std::to_string(p.texture) + ")";
        }
        out.push_back(std::move(item));
        weights.push_back(p.count);
    }
    return out;
}

// --- playing ---

// What a play did, step by step: a check() or an input with the state after it.
struct Step {
    std::string name;
    std::vector<Shot> shots;  // a check()'s, one for each window
    std::string state;
};
struct Play {
    std::vector<Step> steps;
    std::vector<Vec2> points;     // the points of its input
    std::set<std::string> types;  // typeName() of every widget that was visible at a check
};

class Stage {
public:
    std::vector<std::string> texts;  // StageFont's; outlives ctx
    FakePlatform platform;
    RecordingAccessBridge bridge;
    Context ctx;
    Window& win;
    Column& col;

    // Plays left to right without `ltr`, and right to left with the play it is compared with.
    Stage(const Setup& setup, Play& play, const Play* ltr)
        : win(ctx.createWindow({.title = "Window", .size = {setup.width, setup.height}})),
          col(win.root().add<Column>()),
          play_(play),
          ltr_(ltr) {
        ctx.setPlatform(&platform);
        ctx.setFontProvider(std::make_unique<StageFont>(&texts));
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        ctx.setAppleModifiers(false);
        ctx.setReducedMotionOverride(true);  // nothing is on its way at a check
        win.setDpiScale(setup.scale);
        if (ltr) ctx.setLayoutDirection(LayoutDirection::RightToLeft);
        frame();
    }
    ~Stage() {
        ctx.setAccessibilityBridge(nullptr);
        ctx.setPlatform(nullptr);
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    bool rtl() const { return ltr_ != nullptr; }

    // --- driving: every point and direction as for left to right ---
    void frame(double dt = 0) {
        ctx.update(dt);
        ctx.update(0);
    }
    void pointer(PointerAction a, Vec2 p, int button = 0, PointerType kind = PointerType::Mouse) {
        ctx.queueEvent(win.id(), PointerEvent{a, kind, at(p), button, 1, 1, {}});
        frame();
    }
    void press(Vec2 p, int button = 0, PointerType kind = PointerType::Mouse) {
        pointer(PointerAction::Down, p, button, kind);
        pointer(PointerAction::Up, p, button, kind);
    }
    void press(const Widget& w, int button = 0) { press(w.bounds().center(), button); }
    void drag(Vec2 from, Vec2 to, PointerType kind = PointerType::Mouse) {
        pointer(PointerAction::Down, from, 0, kind);
        pointer(PointerAction::Move, (from + to) * 0.5f, 0, kind);
        pointer(PointerAction::Move, to, 0, kind);
        pointer(PointerAction::Up, to, 0, kind);
    }
    void wheel(Vec2 p, Vec2 delta) {
        if (rtl()) delta.x = -delta.x;
        ctx.queueEvent(win.id(), ScrollEvent{at(p), delta});
        frame();
    }
    void key(Key k, Modifiers m = {}) {
        k = wb::detail::sided(k, rtl());
        ctx.queueEvent(win.id(), KeyEvent{k, true, false, m});
        ctx.queueEvent(win.id(), KeyEvent{k, false, false, m});
        frame();
    }
    void pad(GamepadButton b) {
        b = wb::detail::sided(b, rtl());
        ctx.queueEvent(win.id(), GamepadEvent{b, true});
        ctx.queueEvent(win.id(), GamepadEvent{b, false});
        frame();
    }
    void type(std::string utf8) {
        ctx.queueEvent(win.id(), TextInputEvent{std::move(utf8)});
        frame();
    }

    // --- comparing ---
    // Everything visible now is the reflection of the left-to-right play's.
    void check(std::string_view state) {
        frame();
        Step step{std::string(state), {}, {}};
        for (Window* w : ctx.windows()) step.shots.push_back(shoot(*w));
        play_.steps.push_back(std::move(step));
    }
    // The scenario's own state is the same now in both plays (a value, a selection, an offset; not
    // a place in the window).
    void same(std::string_view name, std::string state) {
        play_.steps.push_back({std::string(name), {}, std::move(state)});
    }
    // At each point in turn: a press, a drag to each side and a notch of the wheel each way leave
    // the same state() in both plays.
    void probe(std::string_view name, const std::vector<Vec2>& points, const std::function<std::string()>& state) {
        for (std::size_t i = 0; i < points.size(); ++i) {
            const Vec2 p = points[i];
            const auto after = [&](std::string_view deed) {
                frame(1);  // the next press is no double click
                same(std::string(name) + ", point " + std::to_string(i) + ", after " + std::string(deed), state());
            };
            press(p);
            after("a press");
            drag(p, p + Vec2{40, 8});
            after("a drag to the end side");
            drag(p, p + Vec2{-40, 8});
            after("a drag to the start side");
            for (const auto& [delta, deed] : {std::pair<Vec2, std::string_view>{{0, -1}, "the wheel down"},
                                              {{0, 1}, "the wheel up"},
                                              {{1, 0}, "the wheel to the end side"},
                                              {{-1, 0}, "the wheel to the start side"}}) {
                wheel(p, delta);
                after(deed);
            }
        }
    }

private:
    // Where an input at p goes: p, or the reflection of what the first play had here.
    Vec2 at(Vec2 p) {
        const std::size_t i = play_.points.size();
        if (ltr_) {
            REQUIRE_MESSAGE(i < ltr_->points.size(), "the scenario sends more input right to left than left to right");
            p = ltr_->points[i];
            play_.points.push_back(p);
            return {win.layoutSize().w - p.x, p.y};
        }
        play_.points.push_back(p);
        return p;
    }

    static std::string pathOf(const Widget& w) {
        std::string out;
        for (const Widget* x = &w; x->parent(); x = x->parent()) {
            const auto siblings = x->parent()->children();
            std::size_t i = 0;
            while (i < siblings.size() && siblings[i].get() != x) ++i;
            out = std::string(x->typeName()) + "[" + std::to_string(i) + "]" + (out.empty() ? "" : " > ") + out;
        }
        return out;
    }
    // Button "Save" (Column[0] > Button[2])
    static std::string nameOf(const Widget& w, const std::map<std::uint64_t, std::string>& spoken) {
        const auto it = spoken.find(w.serial());
        std::string out(w.typeName());
        if (it != spoken.end() && !it->second.empty()) out += " \"" + it->second + "\"";
        const std::string path = pathOf(w);
        return path.empty() ? "the window's root or overlay" : out + " (" + path + ")";
    }
    // The innermost visible widget at p, topmost first.
    static const Widget* innermost(const Widget& w, Vec2 p) {
        if (!w.visible()) return nullptr;
        const auto children = w.children();
        for (std::size_t i = children.size(); i-- > 0;)
            if (const Widget* found = innermost(*children[i], p)) return found;
        return w.mapRectToWindow(w.bounds()).contains(p) ? &w : nullptr;
    }

    Shot shoot(Window& w) {
        Shot shot;
        shot.width = w.layoutSize().w;
        AccessTree* tree = ctx.accessibilityTree();
        REQUIRE(tree != nullptr);
        std::vector<const AccessNode*> nodes;
        std::map<std::uint64_t, std::string> spoken;  // by the widget's serial
        const std::function<void(const AccessNode&)> visit = [&](const AccessNode& n) {
            nodes.push_back(&n);
            if (n.id.part == 0) spoken[n.id.widget] = n.info.name;
            for (const AccessNodeId& c : n.children)
                if (const AccessNode* child = tree->node(c)) visit(*child);
        };
        if (const AccessNode* root = tree->root(w.id())) visit(*root);
        std::map<std::uint64_t, std::string> names;
        const std::function<void(const Widget&)> walk = [&](const Widget& x) {
            if (!x.visible()) return;
            play_.types.insert(std::string(x.typeName()));
            const std::string& name = names[x.serial()] = nameOf(x, spoken);
            shot.widgets.push_back({name, x.bounds(), {}, {}});
            for (const auto& c : x.children()) walk(*c);
        };
        walk(w.root());
        walk(w.overlay());
        for (const AccessNode* n : nodes) {
            const auto it = names.find(n->id.widget);
            std::string what = "node " + std::string(accessRoleName(n->info.role)) + " \"" + n->info.name + "\"";
            if (n->id.part != 0) what += ", part " + std::to_string(n->id.part);
            if (it != names.end()) what += " of " + it->second;
            shot.nodes.push_back({std::move(what), n->rect, {}, {}});
        }
        const DrawList& list = ctx.paintWindow(w);
        shot.drawn = drawnItems(list, w.dpiScale() * ctx.userScale(), texts);
        for (Item& i : shot.drawn) {
            const Widget* on = innermost(w.overlay(), i.rect.center());
            if (!on || on == &w.overlay()) on = innermost(w.root(), i.rect.center());
            i.where = on ? nameOf(*on, spoken) : std::string("the window");
        }
        return shot;
    }

    Play& play_;
    const Play* ltr_;
};

struct Scenario {
    std::string_view name;
    void (*play)(Stage&);
};
inline std::vector<Scenario>& scenarios() {
    static std::vector<Scenario> list;
    return list;
}

struct Result {
    std::vector<std::string> faults;
    std::set<std::string> types;  // of the widgets that were compared
};

// Plays `scenario` both ways and compares. Fails no test by itself.
inline Result play(const std::function<void(Stage&)>& scenario, const Setup& setup = {}) {
    Play ltr, rtl;
    {
        Stage s(setup, ltr, nullptr);
        scenario(s);
    }
    {
        Stage s(setup, rtl, &ltr);
        scenario(s);
    }
    Result out;
    out.types = ltr.types;
    // A cause low in the tree has many effects: the first lines of each check tell enough.
    constexpr std::size_t kMost = 12;
    std::size_t drawn = 0;
    for (std::size_t i = 0; i < std::min(ltr.steps.size(), rtl.steps.size()); ++i) {
        const Step &a = ltr.steps[i], &b = rtl.steps[i];
        const std::string in = "\"" + a.name + "\": ";
        if (a.name != b.name || a.shots.size() != b.shots.size()) {
            out.faults.push_back(in + "the plays went different ways: right to left it is \"" + b.name + "\" with " +
                                 std::to_string(b.shots.size()) + " windows, not " + std::to_string(a.shots.size()));
            break;
        }
        if (a.state != b.state)
            out.faults.push_back(in + "\"" + a.state + "\" left to right, \"" + b.state + "\" right to left");
        std::vector<std::string> lines;
        for (std::size_t w = 0; w < a.shots.size(); ++w) {
            drawn += a.shots[w].drawn.size();
            for (std::string& f : faults(a.shots[w], b.shots[w], setup.tolerance)) lines.push_back(in + std::move(f));
        }
        const std::size_t more = lines.size() > kMost ? lines.size() - kMost : 0;
        lines.resize(lines.size() - more);
        if (more > 0) lines.push_back(in + "and " + std::to_string(more) + " more");
        out.faults.insert(out.faults.end(), lines.begin(), lines.end());
    }
    if (ltr.steps.size() != rtl.steps.size())
        out.faults.push_back(std::to_string(ltr.steps.size()) + " steps left to right, " +
                             std::to_string(rtl.steps.size()) + " right to left");
    if (ltr.points.size() != rtl.points.size()) out.faults.emplace_back("less input was sent right to left");
    // A stage that sees nothing would pass every widget.
    if (drawn == 0) out.faults.emplace_back("nothing was drawn at any check()");
    return out;
}

// Plays the scenario and fails the test for each fault.
inline Result expectMirrored(const Scenario& s, const Setup& setup = {}) {
    Result r = play(s.play, setup);
    for (const std::string& f : r.faults) FAIL_CHECK(std::string(s.name) << ", " << f);
    return r;
}

// Defines a scenario and its test case: MIRROR_CASE(menu, "a menu") { s.check("..."); }
#define MIRROR_CASE(id, title)                                                                     \
    static void mirror_##id(wb::test::mirror::Stage&);                                             \
    static const bool mirror_##id##_listed = [] {                                                  \
        wb::test::mirror::scenarios().push_back({title, &mirror_##id});                            \
        return true;                                                                               \
    }();                                                                                           \
    TEST_CASE("mirror: " title) {                                                                  \
        CHECK(mirror_##id##_listed);                                                               \
        wb::test::mirror::expectMirrored({title, &mirror_##id});                                   \
    }                                                                                              \
    static void mirror_##id(wb::test::mirror::Stage& s)

}  // namespace wb::test::mirror
