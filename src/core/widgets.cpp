#include "widgetbox/widgets.hpp"

#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

Size Panel::measure(Size available) {
    padding_ = style().padding;
    return BoxLayout::measure(available);
}

void Panel::arrange(Rect r) {
    padding_ = style().padding;
    BoxLayout::arrange(r);
}

Label& Label::setText(std::string t) {
    text_ = std::move(t);
    invalidateLayout();
    invalidatePaint();
    return *this;
}

Size Label::measure(Size) {
    Context* ctx = context();
    if (!ctx) return {0, 0};
    const Style& s = style();
    float scale = ctx->userScale() * (window() ? window()->dpiScale() : 1.0f);
    Size t = ctx->fonts().measure(text_, theme().tokens().fontFamily, s.fontSize, scale);
    return {t.w + s.padding.left + s.padding.right, t.h + s.padding.top + s.padding.bottom};
}

void Label::paintContent(Painter& p) {
    Context* ctx = context();
    const Style& s = style();
    if (!ctx || text_.empty() || s.foreground.a == 0) return;
    GlyphRun run = ctx->fonts().shape(text_, theme().tokens().fontFamily, s.fontSize, p.scale());
    Rect content = bounds().inset(s.padding);
    Vec2 origin{content.x, content.y + (content.h - run.size.h) * 0.5f};
    for (auto& d : run.dst) {
        d.x += origin.x;
        d.y += origin.y;
    }
    p.glyphs(run.atlas, run.dst, run.uv, s.foreground, run.effect);
}

}  // namespace wb
