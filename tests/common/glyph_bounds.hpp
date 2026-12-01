#pragma once
// Test helper: "no glyphs outside bounds". A glyph quad is contained by a widget when its
// vertices lie within the widget's bounds, or when its command's clip (the widget's own, in
// pixels) lies within them: a widget that clips its text cannot paint outside.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb::test {

// `inner` (window pixels) lies within `layout` (layout units) scaled by `k` (dpi * user scale).
inline bool pixelsWithin(const Rect& inner, const Rect& layout, float k) {
    return inner.x >= layout.x * k - 0.5f && inner.y >= layout.y * k - 0.5f &&
           inner.x + inner.w <= (layout.x + layout.w) * k + 0.5f && inner.y + inner.h <= (layout.y + layout.h) * k + 0.5f;
}

// Calls fn(cmd, quadBox) for every glyph quad (six indices) of every text command; quadBox is in
// window pixels. A quad that samples one texel (a flat fill drawn with the white texture: a caret,
// a selection, an underline) is skipped unless `includeFlat`.
template <class F>
void forEachGlyphQuad(const DrawList& dl, F&& fn, bool includeFlat = false) {
    for (const DrawCmd& cmd : dl.commands) {
        if (cmd.effect != Effect::Textured && cmd.effect != Effect::SdfText) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 6 <= cmd.indexOffset + cmd.indexCount; i += 6) {
            Vec2 lo = dl.vertices[dl.indices[i]].pos, hi = lo;
            const Vec2 uv0 = dl.vertices[dl.indices[i]].uv;
            bool flat = true;
            for (std::uint32_t j = i + 1; j < i + 6; ++j) {
                const Vertex& vx = dl.vertices[dl.indices[j]];
                const Vec2 v = vx.pos;
                flat = flat && vx.uv == uv0;
                lo = {std::min(lo.x, v.x), std::min(lo.y, v.y)};
                hi = {std::max(hi.x, v.x), std::max(hi.y, v.y)};
            }
            if (includeFlat || !flat) fn(cmd, Rect{lo.x, lo.y, hi.x - lo.x, hi.y - lo.y});
        }
    }
}

// Whether one glyph quad is contained by `bounds` (layout units).
inline bool glyphContained(const DrawCmd& cmd, const Rect& quad, const Rect& bounds, float k) {
    return pixelsWithin(cmd.clip, bounds, k) || pixelsWithin(quad, bounds, k);
}

// The number of glyph quads in `dl` that escape `bounds`; `quads` receives how many there are.
inline std::size_t glyphEscapes(const DrawList& dl, const Rect& bounds, float k, std::size_t* quads = nullptr) {
    std::size_t escapes = 0, n = 0;
    forEachGlyphQuad(dl, [&](const DrawCmd& cmd, const Rect& q) {
        ++n;
        if (!glyphContained(cmd, q, bounds, k)) ++escapes;
    }, true);
    if (quads) *quads = n;
    return escapes;
}


inline void collectVisible(const Widget& w, std::vector<const Widget*>& out) {
    if (!w.visible()) return;
    out.push_back(&w);
    for (const auto& c : w.children()) collectVisible(*c, out);
}

// The part of `q` inside `clip` (the scissor), or an empty rect.
inline Rect visiblePart(const Rect& q, const Rect& clip) {
    const float x0 = std::max(q.x, clip.x), y0 = std::max(q.y, clip.y);
    const float x1 = std::min(q.x + q.w, clip.x + clip.w), y1 = std::min(q.y + q.h, clip.y + clip.h);
    return x1 > x0 && y1 > y0 ? Rect{x0, y0, x1 - x0, y1 - y0} : Rect{};
}

// The visible glyph quads (those of the default font's atlas, texture 1; the game's nine-slices
// use textures of their own) of `win`'s next frame, in window pixels. A quad the scissor clips
// away entirely paints nothing and is left out.
inline std::vector<Rect> visibleGlyphs(Context& ctx, Window& win) {
    std::vector<Rect> out;
    forEachGlyphQuad(ctx.paintWindow(win), [&](const DrawCmd& cmd, const Rect& quad) {
        if (cmd.texture != TextureId{1}) return;
        const Rect q = visiblePart(quad, cmd.clip);
        if (q.w > 0) out.push_back(q);
    });
    return out;
}

inline void collectLeaves(Widget& w, std::vector<Widget*>& out) {
    if (!w.visible()) return;
    if (w.children().empty()) out.push_back(&w);
    for (const auto& c : w.children()) collectLeaves(*c, out);
}

// Limits: only leaf widgets are attributed (text a container paints itself is not checked), and a
// quad clipped by an ancestor's scissor counts by its visible part only.
// Counts the glyph quads that escape the widget that painted them, for the leaves under `scope`
// (a screen: the world's own quads, drawn rotated and scaled, are out of it). Each leaf is made
// transparent in turn; the quads that vanish with it are its own, and must lie within its
// bounds (a widget that clips its text counts as contained). `quads` receives how many quads
// were attributed. Overlapping widgets cannot confuse it, unlike attribution by position.
inline std::size_t treeGlyphEscapes(Context& ctx, Window& win, Widget& scope, std::size_t* quads = nullptr) {
    std::vector<Widget*> leaves;
    collectLeaves(scope, leaves);
    const std::vector<Rect> base = visibleGlyphs(ctx, win);
    const float k = win.dpiScale() * ctx.userScale();
    std::size_t escapes = 0, n = 0;
    for (Widget* w : leaves) {
        const float opacity = w->opacity();
        w->setOpacity(0);
        const std::vector<Rect> rest = visibleGlyphs(ctx, win);
        w->setOpacity(opacity);
        std::vector<bool> used(rest.size(), false);
        for (const Rect& q : base) {
            bool matched = false;
            for (std::size_t i = 0; i < rest.size() && !matched; ++i)
                if (!used[i] && rest[i] == q) used[i] = matched = true;
            if (matched) continue;
            ++n;
            if (!pixelsWithin(q, w->mapRectToWindow(w->bounds()), k)) ++escapes;
        }
    }
    if (quads) *quads = n;
    return escapes;
}

}  // namespace wb::test
