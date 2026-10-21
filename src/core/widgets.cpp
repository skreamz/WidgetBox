#include "widgetbox/widgets.hpp"

#include <algorithm>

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
    Size t = ctx->fonts().measure(text_, theme().tokens().fontFamily, s.fontSize, scale, {});
    return {t.w + s.padding.left + s.padding.right, t.h + s.padding.top + s.padding.bottom};
}

void Label::paintContent(Painter& p) {
    Context* ctx = context();
    const Style& s = style();
    Color color = textColor();
    if (!ctx || text_.empty() || color.a == 0) return;
    GlyphRun run = ctx->fonts().shape(text_, theme().tokens().fontFamily, s.fontSize, p.scale(), {});
    Rect content = bounds().inset(s.padding);
    Vec2 origin{content.x, content.y + (content.h - run.size.h) * 0.5f};
    for (auto& d : run.dst) {
        d.x += origin.x;
        d.y += origin.y;
    }
    p.glyphs(run.atlas, run.dst, run.uv, color, run.effect);
}

Color Label::textColor() const { return style().foreground; }

namespace {
// Paints in its parent's foreground, so the text follows the Button's state.
class ButtonLabel final : public Label {
public:
    using Label::Label;

protected:
    Color textColor() const override { return parent() ? parent()->style().foreground : Label::textColor(); }
};
}  // namespace

Button::Button(std::string text) : label_(&add<ButtonLabel>(std::move(text))) {
    label_->setHitTestVisible(false);
}

Button& Button::onClick(std::function<void()> fn) {
    clicked.connect(std::move(fn));
    return *this;
}

Button& Button::setText(std::string t) {
    label_->setText(std::move(t));
    return *this;
}

Size Button::measure(Size available) {
    const Insets pad = style().padding;
    Size inner{std::max(0.f, available.w - pad.left - pad.right),
               std::max(0.f, available.h - pad.top - pad.bottom)};
    Size l = label_->measure(inner);
    return {l.w + pad.left + pad.right, l.h + pad.top + pad.bottom};
}

void Button::arrange(Rect r) {
    Widget::arrange(r);
    label_->arrange(r.inset(style().padding));
}

}  // namespace wb
