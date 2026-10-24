#include "widget_text.hpp"

#include <memory>

#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb::detail {

std::string_view fontFamilyOf(const Widget& w) {
    const std::string& f = w.style().fontFamily;
    return f.empty() ? std::string_view{w.theme().tokens().fontFamily} : std::string_view{f};
}

namespace {
std::string_view familyOf(const Widget& w, const Style& font) {
    return font.fontFamily.empty() ? std::string_view{w.theme().tokens().fontFamily}
                                   : std::string_view{font.fontFamily};
}

void paintRun(Painter& p, const Widget& w, std::string_view family, float size, std::string_view text, Rect box,
              Color c, const TextOptions& o, Align h, Rect overflowClip) {
    Context* ctx = w.context();
    if (!ctx || text.empty() || c.a == 0) return;
    const std::shared_ptr<const GlyphRun> shaped = ctx->textCache().shape(ctx->fonts(), text, family, size, p.scale(), o);
    const GlyphRun& run = *shaped;
    float x = box.x;
    if (h == Align::Center) x += (box.w - run.size.w) * 0.5f;
    else if (h == Align::End) x += box.w - run.size.w;
    const Vec2 origin{x, box.y + (box.h - run.size.h) * 0.5f};
    constexpr float kEps = 1e-3f;
    const bool overflow = run.size.w > box.w + kEps || run.size.h > box.h + kEps;
    if (overflow) p.pushClip(overflowClip);
    p.glyphRun(run, origin, c);
    if (overflow) p.popClip();
}
}  // namespace

Size measureText(const Widget& w, std::string_view text, const TextOptions& o) {
    return measureText(w, w.style(), text, o);
}

Size measureText(const Widget& w, const Style& font, std::string_view text, const TextOptions& o) {
    Context* ctx = w.context();
    if (!ctx) return {0, 0};
    const float scale = ctx->userScale() * (w.window() ? w.window()->dpiScale() : 1.0f);
    return ctx->textCache().measure(ctx->fonts(), text, familyOf(w, font), font.fontSize, scale, o);
}

void paintText(Painter& p, const Widget& w, const Style& font, std::string_view text, Rect box, Color c,
               const TextOptions& o, Align h) {
    paintRun(p, w, familyOf(w, font), font.fontSize, text, box, c, o, h, box);
}

void paintText(Painter& p, const Widget& w, std::string_view text, Rect box, Color c, const TextOptions& o,
               Align h) {
    paintText(p, w, text, box, c, o, h, box);
}

void paintText(Painter& p, const Widget& w, std::string_view text, Rect box, Color c, const TextOptions& o,
               Align h, Rect overflowClip) {
    paintRun(p, w, fontFamilyOf(w), w.style().fontSize, text, box, c, o, h, overflowClip);
}

}  // namespace wb::detail
