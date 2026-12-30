#pragma once

// The mirror test's stage (tests/core/test_mirror.cpp): a right-to-left layout is the exact
// reflection of the left-to-right one.
//
// A scenario builds widgets in Stage::col and calls Stage::check() in each state. It is played twice,
// left to right and then right to left, each time with a Context of its own, and the two plays are
// compared step by step. A check() compares, reflected in the window:
// - bounds() of every visible widget;
// - the rectangle of every accessibility node, parts included;
// - the box of everything drawn: each connected piece of the draw list's triangles, with its mean
//   colour, and each line of a text with its text. What a clip cuts is compared twice: what is left of it,
//   and the whole of it. So a row too wide for its box, cut at the right, must be cut at the left.
//   A single text (a label, a button's, a cell's) is an exception: too wide for its own box it shows the
//   start of its paragraph in both layouts, an English one its left end. A scenario says so for each such
//   text before the check(), with Stage::keepsStart("the text"). Then what is left of it must be reflected
//   as ever, and the whole of it must stand to that as it does left to right.
//   What a widget named by Stage::keepsInside() draws is another one (a colour area, which is a scale of its
//   own): the widget is reflected, and what it draws stands in it as it does left to right. What is drawn
//   around it is reflected as ever.
//
// Not compared, so a widget that has one of these needs a test of its own:
// - the shape in a box: which way an arrow points, a tick mark, which corners are round;
// - which way a gradient runs, or a picture is turned;
// - the order of drawing, and so what covers what.
//
//     MIRROR_CASE(slider, "a slider", "Slider") {
//         auto& w = s.col.add<wb::Slider>(0, 100, 50);
//         s.check("at rest");
//         s.probe("the track", {w.bounds().center()}, [&] { return std::to_string(w.value()); });
//     }
//
// After the title come the typeName()s of the widgets that the scenario is about. Each must be visible at a
// check(); the stage's own column is not counted. What only stands around them is not covered.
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
// A widget that stands in the middle, or fills the window, looks the same whether it mirrors or not. A
// scenario in which no check() differs between the plays fails: give it a place at one side, or
// uneven parts.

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

class Stage;

struct Setup {
    float width = 640, height = 480;
    float scale = 1;  // physical pixels for a layout unit
    float tolerance = 0.02f;  // layout units
};

// How a scenario is played.
struct Mode {
    LayoutDirection direction = LayoutDirection::LeftToRight;  // the scenario's
    std::optional<LayoutDirection> window{};  // the window's, where that is another one
    // At each check() the direction is changed and changed back, and Play::turns tells what was drawn.
    bool turns = false;
    std::vector<std::string> still{};  // the check()s where the pointer does not go to the reflected place then
    // At check() number n in place of comparing: random(stage) runs, and the play ends there.
    std::size_t randomAt = static_cast<std::size_t>(-1);
    std::function<void(Stage&)> random{};
};

// MonoTestFont with cells of a whole, even width, whose glyphs carry as uv which line of which text
// they are of, and their place in it. So a draw list says what was drawn.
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
        // Two glyphs are on one line when the middle of one is within the other's height: glyphs of
        // several sizes on a line are, those of the next line are not.
        const auto within = [](const Rect& a, const Rect& b) {
            const float middle = a.y + a.h * 0.5f;
            return middle > b.y && middle < b.y + b.h;
        };
        std::size_t line = 0;
        for (std::size_t i = 0; i < run.uv.size(); ++i) {
            const bool next = i > 0 && !within(run.dst[i], run.dst[i - 1]) && !within(run.dst[i - 1], run.dst[i]);
            if (i == 0 || next) {
                ++line;
                texts_->push_back("\"" + text + "\"" + (line > 1 ? ", line " + std::to_string(line) : ""));
            }
            const float n = kFirst + static_cast<float>(texts_->size() - 1);
            run.uv[i] = {n, static_cast<float>(i), 0, 0};
        }
    }
    std::vector<std::string>* texts_;  // each line of each text, as a fault names it
};

// One thing with a place: a widget, an accessibility node, or something drawn.
struct Item {
    std::string what;  // the same in both plays
    Rect rect;         // layout units
    std::array<float, 4> color{};  // drawn only: the vertices' mean, 0 to 255 each
    std::string where{};             // drawn only: the widget it lies on
    std::optional<Rect> whole{};     // drawn only: the box without the clip, where that cuts it
    bool keepsStart = false;       // drawn only: a text named by Stage::keepsStart
    std::optional<Rect> inside{};  // drawn only: the box of the widget named by Stage::keepsInside it is on
};

// What one window showed at a check.
struct Shot {
    float width = 0;  // the window's
    std::vector<Item> widgets, nodes, drawn;
};

// --- comparing ---

// How the second play should compare: as the first one's reflection, or place for place the same.
enum class As { Reflection, Same };
inline Rect placed(Rect r, float width, As as) { return wb::detail::mirrorIf(as == As::Reflection, {0, 0, width, 0}, r); }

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

// Where the visible box of a drawn thing should be.
inline Rect visiblePlaced(const Item& a, float width, As as) {
    if (!a.inside) return placed(a.rect, width, as);
    return {placed(*a.inside, width, as).x + (a.rect.x - a.inside->x), a.rect.y, a.rect.w, a.rect.h};
}
// Where the whole of a drawn thing should be; that is its visible box unless a clip cuts it.
inline Rect wholePlaced(const Item& a, float width, As as) {
    const Rect whole = a.whole.value_or(a.rect);
    if (!a.keepsStart && !a.inside) return placed(whole, width, as);
    const Rect visible = visiblePlaced(a, width, as);
    return {visible.x + (whole.x - a.rect.x), whole.y, whole.w, whole.h};
}
// A drawn thing's place in both of its boxes.
inline bool drawnThere(const Item& a, const Item& b, float width, float tolerance, As as) {
    return sameRect(visiblePlaced(a, width, as), b.rect, tolerance) &&
           sameRect(wholePlaced(a, width, as), b.whole.value_or(b.rect), tolerance);
}

// Widgets or nodes: both plays have the same ones in the same order.
inline void compareInOrder(const std::vector<Item>& ltr, const std::vector<Item>& rtl, float width, float tolerance,
                           As as, std::string_view kind, std::vector<std::string>& out) {
    const std::size_t n = std::min(ltr.size(), rtl.size());
    for (std::size_t i = 0; i < n; ++i) {
        const Item &a = ltr[i], &b = rtl[i];
        if (a.what != b.what) {
            out.push_back(std::string(kind) + " differ: " + a.what + " left to right, " + b.what +
                          " in its place right to left");
            return;  // the rest are out of step
        }
        if (a.rect.empty() && b.rect.empty() && kind == "nodes") continue;  // out of view in both
        const Rect want = placed(a.rect, width, as);
        if (!sameRect(want, b.rect, tolerance)) out.push_back(misplaced(a.what, a.rect, want, "at " + text(b.rect)));
    }
    if (ltr.size() != rtl.size())
        out.push_back(std::to_string(ltr.size()) + " " + std::string(kind) + " left to right, " +
                      std::to_string(rtl.size()) + " right to left; the first without a partner is " +
                      (ltr.size() > n ? ltr[n].what : rtl[n].what));
}

// What is drawn may come in another order: each box needs a partner of its own at the reflected place.
inline void compareDrawn(const std::vector<Item>& ltr, const std::vector<Item>& rtl, float width, float tolerance,
                         As as, std::vector<std::string>& out) {
    std::vector<char> used(rtl.size(), 0);
    const auto partner = [&](const Item& a, bool anywhere) -> const Item* {
        for (std::size_t i = 0; i < rtl.size(); ++i) {
            if (used[i] || !alike(a, rtl[i]) || !(anywhere || drawnThere(a, rtl[i], width, tolerance, as))) continue;
            used[i] = 1;
            return &rtl[i];
        }
        return nullptr;
    };
    std::vector<const Item*> alone;
    for (const Item& a : ltr)
        if (!partner(a, false)) alone.push_back(&a);
    for (const Item* a : alone) {
        const std::string name = a->what + " on " + a->where;
        const Rect want = visiblePlaced(*a, width, as);
        const Item* b = partner(*a, true);
        if (!b) {
            out.push_back(misplaced(name, a->rect, want, "not drawn, nor another like it"));
        } else if (!sameRect(want, b->rect, tolerance)) {
            out.push_back(misplaced(name, a->rect, want, "drawn at " + text(b->rect)));
        } else {  // the clip hides it
            out.push_back(misplaced(name + ", with what its clip cuts away" +
                                        (a->keepsStart ? " (it keeps its start)" : ""),
                                    a->whole.value_or(a->rect), wholePlaced(*a, width, as),
                                    "drawn at " + text(b->whole.value_or(b->rect))));
        }
    }
    for (std::size_t i = 0; i < rtl.size(); ++i)
        if (!used[i])
            out.push_back(rtl[i].what + " on " + rtl[i].where + ": drawn at " + text(rtl[i].rect) +
                          " right to left, and nothing like it left to right at " + text(placed(rtl[i].rect, width, as)));
}

// What is wrong with `rtl` as the reflection of `ltr`: a line for each fault.
inline std::vector<std::string> faults(const Shot& ltr, const Shot& rtl, float tolerance, As as = As::Reflection) {
    std::vector<std::string> out;
    compareInOrder(ltr.widgets, rtl.widgets, ltr.width, tolerance, as, "widgets", out);
    compareInOrder(ltr.nodes, rtl.nodes, ltr.width, tolerance, as, "nodes", out);
    compareDrawn(ltr.drawn, rtl.drawn, ltr.width, tolerance, as, out);
    return out;
}

// --- what is drawn ---

// The boxes of a draw list's connected pieces, in layout units. Triangles are connected by a vertex they
// share. Glyphs of `texts` (StageFont's) are one box for each line, each time a text is drawn.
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
        std::optional<Vec2> glyph;  // which line of a text, and the glyph's place in it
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
    // One thing drawn: a piece, or the glyphs of a line.
    struct Drawn {
        std::string what;
        Rect whole;
        Rect clip;  // of all its pieces
        std::array<double, 4> sum{};
        double count = 0;
    };
    std::vector<Drawn> all;
    std::optional<Vec2> glyphBefore;
    for (const Piece& p : pieces) {
        const Rect whole{p.x0, p.y0, p.x1 - p.x0, p.y1 - p.y0};
        const bool goesOn = p.glyph && glyphBefore && glyphBefore->x == p.glyph->x && glyphBefore->y < p.glyph->y;
        glyphBefore = p.glyph;
        if (!goesOn) {
            Drawn d;
            d.whole = whole;
            d.clip = p.clip;
            if (p.glyph) {
                const auto n = static_cast<std::size_t>(p.glyph->x - StageFont::kFirst);
                d.what = "the text " + (n < texts.size() ? texts[n] : std::string("?"));
            } else {
                d.what = p.effect == Effect::Shadow  ? "a shadow"
                         : p.effect == Effect::Solid ? "a shape"
                                                     : "a picture (texture " + std::to_string(p.texture) + ")";
            }
            all.push_back(std::move(d));
        }
        Drawn& d = all.back();
        d.whole = unite(d.whole, whole);
        d.clip = unite(d.clip, p.clip);
        for (std::size_t k = 0; k < 4; ++k) d.sum[k] += p.sum[k];
        d.count += p.count;
    }
    const auto units = [scale](Rect r) { return Rect{r.x / scale, r.y / scale, r.w / scale, r.h / scale}; };
    std::vector<Item> out;
    for (Drawn& d : all) {
        // Of the line, not of its glyphs: a blank at the cut would count at one side only.
        const Rect visible = d.whole.intersect(d.clip);
        if (visible.empty()) continue;
        Item item;
        item.what = std::move(d.what);
        item.rect = units(visible);
        if (visible != d.whole) item.whole = units(d.whole);
        for (std::size_t k = 0; k < 4; ++k) item.color[k] = static_cast<float>(d.sum[k] / d.count);
        out.push_back(std::move(item));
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
// What a window drew, with each text named by itself and not by when it was shaped: two of them are equal
// when the same was drawn, in the same order.
struct Drawing {
    DrawList list;
    std::vector<std::string> texts;  // for each vertex of a glyph, which line of which text; else empty
};
// A check() of a play with Mode::turns: every window as it was, after the change and after the change back.
struct Turn {
    std::string name;
    std::vector<Drawing> before, turned, back;
};
struct Play {
    std::vector<Step> steps;
    std::size_t checks = 0;     // how many check()s it came to
    bool ranRandom = false;     // Mode::random ran, and ended it
    std::vector<Turn> turns;
    std::vector<Vec2> points;     // the points of its input
    std::set<std::string> types;  // typeName() of every widget of the scenario that was visible at a check
    std::vector<std::string> faults;  // of the scenario itself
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
        : Stage(setup, play, ltr, {.direction = ltr ? LayoutDirection::RightToLeft : LayoutDirection::LeftToRight}) {}
    // `ltr` gives the points of a play right to left. A play left to right needs none.
    Stage(const Setup& setup, Play& play, const Play* ltr, Mode mode)
        : win(ctx.createWindow({.title = "Window", .size = {setup.width, setup.height}})),
          col(win.root().add<Column>()),
          play_(play),
          ltr_(ltr),
          mode_(std::move(mode)) {
        ctx.setPlatform(&platform);
        ctx.setFontProvider(std::make_unique<StageFont>(&texts));
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        ctx.setAppleModifiers(false);
        ctx.setReducedMotionOverride(true);  // nothing is on its way at a check
        win.setDpiScale(setup.scale);
        ctx.setLayoutDirection(mode_.window.value_or(mode_.direction));
        if (mode_.window) col.setLayoutDirection(mode_.direction);
        frame();
    }
    ~Stage() {
        ctx.setAccessibilityBridge(nullptr);
        ctx.setPlatform(nullptr);
    }
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;

    bool rtl() const { return mode_.direction == LayoutDirection::RightToLeft; }

    // --- driving: every point and direction as for left to right ---
    void frame(double dt = 0) {
        ctx.update(dt);
        ctx.update(0);
    }
    // The window that input goes to from now on: `win` until this is called. Points are in its units.
    void inputTo(const Window& w) { target_ = w.id(); }
    void pointer(PointerAction a, Vec2 p, int button = 0, PointerType kind = PointerType::Mouse, Modifiers m = {}) {
        send(a, at(p), button, kind, m);
    }
    void press(Vec2 p, int button = 0, PointerType kind = PointerType::Mouse, Modifiers m = {}) {
        pointer(PointerAction::Down, p, button, kind, m);
        pointer(PointerAction::Up, p, button, kind, m);
    }
    void press(const Widget& w, int button = 0) { press(w.bounds().center(), button); }
    void drag(Vec2 from, Vec2 to, PointerType kind = PointerType::Mouse, Modifiers m = {}) {
        pointer(PointerAction::Down, from, 0, kind, m);
        pointer(PointerAction::Move, (from + to) * 0.5f, 0, kind, m);
        pointer(PointerAction::Move, to, 0, kind, m);
        pointer(PointerAction::Up, to, 0, kind, m);
    }
    // The pointer event itself, at a point of the window as it is.
    void send(PointerAction a, Vec2 p, int button = 0, PointerType kind = PointerType::Mouse, Modifiers m = {}) {
        if (kind == PointerType::Mouse) mouse_ = a == PointerAction::Leave ? std::nullopt : std::optional(p);
        ctx.queueEvent(target_, PointerEvent{a, kind, p, button, 1, 1, m});
        frame();
    }
    // Where an input at p goes: p, or the reflection of what the first play had here.
    Vec2 at(Vec2 p) {
        const std::size_t i = play_.points.size();
        if (ltr_) {
            REQUIRE_MESSAGE(i < ltr_->points.size(), "the scenario sends more input right to left than left to right");
            p = ltr_->points[i];
            play_.points.push_back(p);
            const auto windows = ctx.windows();
            const auto to = std::ranges::find(windows, target_, [](const Window* w) { return w->id(); });
            REQUIRE_MESSAGE(to != windows.end(), "the window that input goes to is closed");
            return {(*to)->layoutSize().w - p.x, p.y};
        }
        play_.points.push_back(p);
        return p;
    }
    // Changes the direction, with the mouse at the reflected place as it would be in a window built so:
    // what it lights or holds waits for its next move. `still`: it stays.
    void turn(bool still = false) {
        const LayoutDirection now = ctx.layoutDirection();
        ctx.setLayoutDirection(now == LayoutDirection::RightToLeft ? LayoutDirection::LeftToRight : LayoutDirection::RightToLeft);
        frame();
        if (!mouse_ || still) return;
        const auto windows = ctx.windows();
        const auto w = std::ranges::find(windows, target_, [](const Window* x) { return x->id(); });
        REQUIRE_MESSAGE(w != windows.end(), "the window that the mouse is in is closed");
        send(PointerAction::Move, {(*w)->layoutSize().w - mouse_->x, mouse_->y});
    }
    std::vector<Drawing> drawings() {
        std::vector<Drawing> out;
        for (Window* w : ctx.windows()) {
            Drawing d{ctx.paintWindow(*w), {}};
            d.texts.resize(d.list.vertices.size());
            for (const DrawCmd& c : d.list.commands) {
                if (c.effect != Effect::Textured) continue;
                for (std::uint32_t i = c.indexOffset; i < c.indexOffset + c.indexCount; ++i) {
                    const std::uint32_t v = d.list.indices[i];
                    Vec2& uv = d.list.vertices[v].uv;
                    if (uv.x < StageFont::kFirst) continue;
                    d.texts[v] = texts[static_cast<std::size_t>(uv.x - StageFont::kFirst)];
                    uv.x = 0;
                }
            }
            out.push_back(std::move(d));
        }
        return out;
    }
    void wheel(Vec2 p, Vec2 delta) {  // a wheel event has no modifiers
        if (rtl()) delta.x = -delta.x;
        ctx.queueEvent(target_, ScrollEvent{at(p), delta});
        frame();
    }
    void key(Key k, Modifiers m = {}) {
        k = wb::detail::sided(k, rtl());
        ctx.queueEvent(target_, KeyEvent{k, true, false, m});
        ctx.queueEvent(target_, KeyEvent{k, false, false, m});
        frame();
    }
    void pad(GamepadButton b) {
        b = wb::detail::sided(b, rtl());
        ctx.queueEvent(target_, GamepadEvent{b, true});
        ctx.queueEvent(target_, GamepadEvent{b, false});
        frame();
    }
    void type(std::string utf8) {
        ctx.queueEvent(target_, TextInputEvent{std::move(utf8)});
        frame();
    }

    // --- comparing ---
    // Everything visible now is the reflection of the left-to-right play's.
    void check(std::string_view state) {
        frame();
        if (play_.checks++ == mode_.randomAt) {
            mode_.random(*this);
            play_.ranRandom = true;
            throw Ended{};
        }
        if (mode_.turns) {
            // What the pointer lights waits for its next move.
            const bool still = std::ranges::contains(mode_.still, state);
            if (mouse_ && !still) send(PointerAction::Move, *mouse_);
            Turn t{std::string(state), drawings(), {}, {}};
            turn(still);
            t.turned = drawings();
            turn(still);
            t.back = drawings();
            play_.turns.push_back(std::move(t));
            return;
        }
        Step step{std::string(state), {}, {}};
        for (Window* w : ctx.windows()) step.shots.push_back(shoot(*w));
        play_.steps.push_back(std::move(step));
    }
    // `utf8` is a single text too wide for its own box, which shows its paragraph's start in both layouts.
    // To be called before the check() that shows it cut; a text that no check() shows cut is a fault.
    void keepsStart(std::string_view utf8) { keepsStart_.try_emplace("the text \"" + std::string(utf8) + "\"", false); }
    // `w` draws the same in both layouts, wherever it stands: a scale that is not turned. What its parent
    // draws around it is not meant: only what lies wholly in w, or up to kInsideMargin past it.
    // One that draws nothing at any check() is a fault.
    void keepsInside(const Widget& w) {
        keepsInside_.try_emplace(w.serial(), Inside{std::string(w.typeName()) + " (" + pathOf(w) + ")", false});
    }
    // `w`, in the window's overlay, belongs to no widget of the scenario (a dialog, a stack of toasts), so
    // it would take the window's direction where a play gives the scenario another one.
    void standsAlone(Widget& w) {
        if (mode_.window) w.setLayoutDirection(mode_.direction);
    }
    // The scenario's own state is the same now in both plays (a value, a selection, an offset; not
    // a place in the window).
    void same(std::string_view name, std::string state) {
        play_.steps.push_back({std::string(name), {}, std::move(state)});
    }
    // At each point in turn: a press, a drag to each side and a notch of the wheel each way leave
    // the same state() in both plays. Something of it must change the state, or the points miss.
    void probe(std::string_view name, const std::vector<Vec2>& points, const std::function<std::string()>& state) {
        if (!tryAll(name, points, state) && !rtl())
            play_.faults.push_back("\"" + std::string(name) + "\": no input at its points changed the state from \"" +
                                   state() + "\", so nothing was tested (probeNothing() says that nothing should)");
    }
    // The same input where it should do nothing: the state stays as it is.
    void probeNothing(std::string_view name, const std::vector<Vec2>& points,
                      const std::function<std::string()>& state) {
        const std::string before = state();
        if (tryAll(name, points, state) && !rtl())
            play_.faults.push_back("\"" + std::string(name) + "\": input that should do nothing changed the state, " +
                                   "which was \"" + before + "\"");
    }

    struct Ended {};  // thrown by the check() that Mode::randomAt names, after its random input

    // After the scenario: what it announced and never showed. play() calls it.
    void finish() {
        for (const auto& [name, cut] : keepsStart_)
            if (!cut && !rtl())
                play_.faults.push_back("keepsStart(): " + name + " is cut at the side at no check(): take it out");
        for (const auto& [serial, inside] : keepsInside_)
            if (!inside.drawn && !rtl())
                play_.faults.push_back("keepsInside(): " + inside.name + " draws nothing at any check(): take it out");
    }

private:
    // Whether the state was ever another than before the first input.
    bool tryAll(std::string_view name, const std::vector<Vec2>& points, const std::function<std::string()>& state) {
        const std::string before = state();
        same(std::string(name) + ", before any input", before);
        bool changed = false;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const Vec2 p = points[i];
            const auto after = [&](std::string_view deed) {
                frame(1);  // the next press is no double click
                const std::string now = state();
                changed = changed || now != before;
                same(std::string(name) + ", point " + std::to_string(i) + ", after " + std::string(deed), now);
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
        return changed;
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
            // The stage's own column and the windows' tops are not the scenario's.
            if (&x != &col && x.parent()) play_.types.insert(std::string(x.typeName()));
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
            for (auto& [name, cut] : keepsStart_) {
                if (i.what != name && !i.what.starts_with(name + ", line ")) continue;
                i.keepsStart = true;
                cut = cut || (i.whole && i.whole->w > i.rect.w);
            }
            const Widget* on = innermost(w.overlay(), i.rect.center());
            if (!on || on == &w.overlay()) on = innermost(w.root(), i.rect.center());
            i.where = on ? nameOf(*on, spoken) : std::string("the window");
            if (!on) continue;
            const auto it = keepsInside_.find(on->serial());
            if (it == keepsInside_.end()) continue;
            const Rect box = on->mapRectToWindow(on->bounds()), whole = i.whole.value_or(i.rect);
            if (whole.x < box.x - kInsideMargin || whole.y < box.y - kInsideMargin ||
                whole.x + whole.w > box.x + box.w + kInsideMargin || whole.y + whole.h > box.y + box.h + kInsideMargin)
                continue;  // drawn around it
            i.inside = box;
            it->second.drawn = true;
        }
        return shot;
    }

    Play& play_;
    const Play* ltr_;
    Mode mode_;
    WindowId target_ = win.id();
    std::optional<Vec2> mouse_;  // where the mouse is, in the window as it is
    static constexpr float kInsideMargin = 6;  // a thumb's shadow on a colour strip reaches 5.5
    struct Inside {
        std::string name;
        bool drawn = false;  // something of it, at a check()
    };
    std::map<std::uint64_t, Inside> keepsInside_;  // widgets, by their serial
    std::map<std::string, bool> keepsStart_;  // the texts as Item::what names them, and whether one was cut
};

struct Scenario {
    std::string_view name;
    void (*play)(Stage&);
    std::vector<std::string_view> covers{};  // the typeName()s it is about
};
inline std::vector<Scenario>& scenarios() {
    static std::vector<Scenario> list;
    return list;
}

struct Result {
    std::vector<std::string> faults;
    std::set<std::string> types;  // of the scenario's widgets that were compared
};

// Plays `scenario` once.
inline Play playOnce(const std::function<void(Stage&)>& scenario, const Setup& setup, const Play* ltr, Mode mode) {
    Play out;
    Stage s(setup, out, ltr, std::move(mode));
    try {
        scenario(s);
        s.finish();
    } catch (const Stage::Ended&) {
    }
    return out;
}

// What is wrong with `b` as the reflection of the left-to-right play `a`, or as the same play. `turned`: whether
// some check() shows another picture in the two.
inline std::vector<std::string> compare(const Play& a, const Play& b, float tolerance, As as, bool* turned = nullptr) {
    std::vector<std::string> out;
    // A cause low in the tree has many effects: the first lines of each check tell enough.
    constexpr std::size_t kMost = 12;
    for (std::size_t i = 0; i < std::min(a.steps.size(), b.steps.size()); ++i) {
        const Step &x = a.steps[i], &y = b.steps[i];
        const std::string in = "\"" + x.name + "\": ";
        if (x.name != y.name || x.shots.size() != y.shots.size()) {
            out.push_back(in + "the plays went different ways: right to left it is \"" + y.name + "\" with " +
                          std::to_string(y.shots.size()) + " windows, not " + std::to_string(x.shots.size()));
            break;
        }
        if (x.state != y.state) out.push_back(in + "\"" + x.state + "\" left to right, \"" + y.state + "\" right to left");
        std::vector<std::string> lines;
        for (std::size_t w = 0; w < x.shots.size(); ++w) {
            if (turned) *turned = *turned || !faults(x.shots[w], y.shots[w], tolerance, As::Same).empty();
            for (std::string& f : faults(x.shots[w], y.shots[w], tolerance, as)) lines.push_back(in + std::move(f));
        }
        const std::size_t more = lines.size() > kMost ? lines.size() - kMost : 0;
        lines.resize(lines.size() - more);
        if (more > 0) lines.push_back(in + "and " + std::to_string(more) + " more");
        out.insert(out.end(), lines.begin(), lines.end());
    }
    if (a.steps.size() != b.steps.size())
        out.push_back(std::to_string(a.steps.size()) + " steps left to right, " + std::to_string(b.steps.size()) +
                      " right to left");
    if (a.points.size() != b.points.size()) out.emplace_back("less input was sent right to left");
    return out;
}

// Plays `scenario` both ways and compares. Fails no test by itself.
inline Result play(const std::function<void(Stage&)>& scenario, const Setup& setup = {}) {
    const Play ltr = playOnce(scenario, setup, nullptr, {});
    const Play rtl = playOnce(scenario, setup, &ltr, {.direction = LayoutDirection::RightToLeft});
    Result out;
    out.types = ltr.types;
    out.faults = ltr.faults;
    bool turned = false;  // some check() shows another picture right to left
    for (std::string& f : compare(ltr, rtl, setup.tolerance, As::Reflection, &turned)) out.faults.push_back(std::move(f));
    // A stage that sees nothing would pass every widget.
    const bool drew = std::ranges::any_of(ltr.steps, [](const Step& s) {
        return std::ranges::any_of(s.shots, [](const Shot& shot) { return !shot.drawn.empty(); });
    });
    if (!drew) out.faults.emplace_back("nothing was drawn at any check()");
    // Only where nothing else is wrong: it would add nothing to a real fault.
    if (out.faults.empty() && !turned)
        out.faults.emplace_back("every check() looks the same in both directions, so it would pass without mirroring "
                                "too: give the widget a place at one side, or uneven parts");
    return out;
}

// What differs when `scenario` is played in one direction inside a window of the other one.
inline std::vector<std::string> nestedFaults(const std::function<void(Stage&)>& scenario, const Setup& setup = {}) {
    constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;
    const Play plain = playOnce(scenario, setup, nullptr, {});
    std::vector<std::string> out;
    if (plain.checks == 0) out.emplace_back("it has no check(), so nothing was compared");
    for (std::string& f : compare(plain, playOnce(scenario, setup, &plain, {.direction = kRtl, .window = kLtr}),
                                  setup.tolerance, As::Reflection))
        out.push_back("right to left inside left to right, " + std::move(f));
    for (std::string& f : compare(plain, playOnce(scenario, setup, nullptr, {.direction = kLtr, .window = kRtl}),
                                  setup.tolerance, As::Same))
        out.push_back("left to right inside right to left (told as \"right to left\"), " + std::move(f));
    return out;
}

// A check() that a change of direction leaves otherwise than a scenario built in that direction, and why.
struct Otherwise {
    static constexpr float kRests = 0, kStill = -1, kApart = -2;
    std::string_view scenario;
    std::string_view check;  // how its name begins
    // What was put at a place of the window stays there: this far from where the other play has it, to either
    // side. kRests: what was moving is at rest instead, as at the next check(). kStill: the pointer does not go
    // to the reflected place, as what it holds would go by that way too. kApart: only the change back is compared.
    float stays = 0;
    std::string_view reason;
};

// The first difference between two drawings, empty when they are the same. What is `stays` further left or
// right is the same too.
inline std::string difference(const Drawing& a, const Drawing& b, float stays = 0) {
    const DrawList &x = a.list, &y = b.list;
    const auto same = [&](float u, float v) {
        if (u == v) return true;
        return stays > 0 && std::abs(std::abs(u - v) - stays) < 0.01f;
    };
    // A clip or a shadow may be cut by the window or by what stands still: its sides are looked at one by one.
    const auto alike = [&](const Rect& u, const Rect& v) {
        return u == v || (stays > 0 && u.y == v.y && u.h == v.h && (same(u.x, v.x) || same(u.x + u.w, v.x + v.w)));
    };
    for (std::size_t i = 0; i < std::min(x.vertices.size(), y.vertices.size()); ++i) {
        const Vertex &v = x.vertices[i], &w = y.vertices[i];
        // What stands elsewhere may be off by a float's rounding upwards too.
        const bool level = v.pos.y == w.pos.y || (stays > 0 && std::abs(v.pos.y - w.pos.y) < 0.01f);
        if (level && same(v.pos.x, w.pos.x) && v.uv == w.uv && v.color == w.color && a.texts[i] == b.texts[i]) continue;
        char out[200];
        std::snprintf(out, sizeof out, "vertex %u of %u and %u: at %.9g, %.9g in %08x, not at %.9g, %.9g in %08x ",
                      static_cast<unsigned>(i), static_cast<unsigned>(x.vertices.size()),
                      static_cast<unsigned>(y.vertices.size()), static_cast<double>(w.pos.x), static_cast<double>(w.pos.y),
                      w.color, static_cast<double>(v.pos.x), static_cast<double>(v.pos.y), v.color);
        return out + b.texts[i] + (a.texts[i] == b.texts[i] ? "" : ", not " + a.texts[i]);
    }
    if (x.vertices.size() != y.vertices.size())
        return std::to_string(y.vertices.size()) + " vertices, not " + std::to_string(x.vertices.size());
    if (x.indices != y.indices) return "other triangles";
    if (x.commands.size() != y.commands.size()) return "other commands";
    for (std::size_t i = 0; i < x.commands.size(); ++i) {
        const DrawCmd &c = x.commands[i], &d = y.commands[i];
        if (c.texture != d.texture || c.effect != d.effect || !alike(c.clip, d.clip) || c.indexOffset != d.indexOffset ||
            c.indexCount != d.indexCount || c.shadowParams != d.shadowParams || !alike(c.shadowRect, d.shadowRect) ||
            c.layer != d.layer || c.ref != d.ref || c.filter != d.filter)
            return "command " + std::to_string(i) + " has another clip, texture or shadow";
    }
    if (x.layers.size() != y.layers.size()) return "other layers";
    return {};
}

// What differs at one check() of a scenario whose direction is changed there.
struct SwitchFault {
    std::string check, text;
};
inline std::vector<SwitchFault> switchFaultsAt(std::string_view name, const std::function<void(Stage&)>& scenario,
                                               std::span<const Otherwise> otherwise) {
    const Setup setup;
    std::vector<std::string> still;
    for (const Otherwise& o : otherwise)
        if (o.scenario == name && o.stays == Otherwise::kStill) still.emplace_back(o.check);
    const Play ltr = playOnce(scenario, setup, nullptr, {.turns = true, .still = still});
    const Play rtl =
        playOnce(scenario, setup, &ltr, {.direction = LayoutDirection::RightToLeft, .turns = true, .still = still});
    std::vector<SwitchFault> out;
    if (ltr.turns.empty()) return {{"", "it has no check(), so the direction was never changed"}};
    if (ltr.turns.size() != rtl.turns.size()) return {{"", "the plays went different ways"}};
    for (std::size_t i = 0; i < ltr.turns.size(); ++i) {
        const Turn &l = ltr.turns[i], &r = rtl.turns[i];
        const auto it = std::ranges::find_if(
            otherwise, [&](const Otherwise& o) { return o.scenario == name && l.name.starts_with(o.check); });
        const float stays = it == otherwise.end() ? 0 : it->stays;
        const bool rests = it != otherwise.end() && stays == Otherwise::kRests;
        const auto add = [&](std::string text) { out.push_back({l.name, "\"" + l.name + "\", " + std::move(text)}); };
        if (l.name != r.name) {
            add("the plays went different ways");
            return out;
        }
        if (rests && i + 1 == ltr.turns.size()) {
            add("no check() after it, at rest");
            return out;
        }
        const auto same = [&](const std::vector<Drawing>& want, const std::vector<Drawing>& got, float by, std::string_view how) {
            if (by == Otherwise::kApart) return;
            if (want.size() != got.size()) return add(std::string(how) + ": other windows");
            if (want.empty()) return add(std::string(how) + ": no window");
            for (std::size_t w = 0; w < want.size(); ++w)
                if (const std::string d = difference(want[w], got[w], by); !d.empty())
                    return add(std::string(how) + ": " + d);
        };
        const Turn &wantL = rests ? ltr.turns[i + 1] : l, &wantR = rests ? rtl.turns[i + 1] : r;
        same(wantR.before, l.turned, stays, "changed to right to left, against one built so");
        same(wantL.before, l.back, 0, "changed to right to left and back");
        same(wantL.before, r.turned, stays, "changed to left to right, against one built so");
        same(wantR.before, r.back, 0, "changed to left to right and back");
    }
    return out;
}

// What differs when the direction of the running scenario `name` is changed at each check(), and changed back:
// it draws as one that was built in that direction, and then as it did. `otherwise` names what does not.
// `used` counts, for each of them, the faults that there are at its check() without it.
inline std::vector<std::string> switchFaults(std::string_view name, const std::function<void(Stage&)>& scenario,
                                             std::span<const Otherwise> otherwise = {}, std::span<int> used = {}) {
    std::vector<std::string> out;
    for (SwitchFault& f : switchFaultsAt(name, scenario, otherwise)) out.push_back(std::move(f.text));
    if (std::ranges::contains(otherwise, name, &Otherwise::scenario))
        for (const SwitchFault& f : switchFaultsAt(name, scenario, {}))
            for (std::size_t i = 0; i < otherwise.size(); ++i) {
                const Otherwise& o = otherwise[i];
                if (o.scenario == name && (o.stays == Otherwise::kStill ? f.check == o.check : f.check.starts_with(o.check)))
                    ++used[i];
            }
    return out;
}

// play(), and a fault for each widget the scenario is about that it does not show.
inline std::vector<std::string> judge(const Scenario& s, const Setup& setup = {}) {
    Result r = play(s.play, setup);
    for (const std::string_view type : s.covers)
        if (!r.types.contains(std::string(type)))
            r.faults.push_back("it is about " + std::string(type) + ", which is visible at no check()");
    return std::move(r.faults);
}
// The same, and each fault fails the test.
inline void expectMirrored(const Scenario& s, const Setup& setup = {}) {
    for (const std::string& f : judge(s, setup)) FAIL_CHECK(std::string(s.name) << ", " << f);
}

// Defines a scenario and its test case, with the typeName()s of the widgets it is about:
// MIRROR_CASE(menu, "a menu", "Menu", "MenuItem") { s.check("open"); }
#define MIRROR_CASE(id, title, ...)                                                                \
    static void mirror_##id(wb::test::mirror::Stage&);                                             \
    static const wb::test::mirror::Scenario& mirror_##id##_scenario() {                            \
        static const wb::test::mirror::Scenario s{title, &mirror_##id, {__VA_ARGS__}};             \
        return s;                                                                                  \
    }                                                                                              \
    static const bool mirror_##id##_listed = [] {                                                  \
        wb::test::mirror::scenarios().push_back(mirror_##id##_scenario());                         \
        return true;                                                                               \
    }();                                                                                           \
    TEST_CASE("mirror: " title) {                                                                  \
        CHECK(mirror_##id##_listed);                                                               \
        wb::test::mirror::expectMirrored(mirror_##id##_scenario());                                \
    }                                                                                              \
    static void mirror_##id(wb::test::mirror::Stage& s)

}  // namespace wb::test::mirror
