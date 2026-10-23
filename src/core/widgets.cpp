#include "widgetbox/widgets.hpp"

#include <algorithm>
#include <cmath>

#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {
// The style's family, else the theme's token family.
std::string_view fontFamilyOf(const Widget& w) {
    const std::string& f = w.style().fontFamily;
    return f.empty() ? std::string_view{w.theme().tokens().fontFamily} : std::string_view{f};
}
}  // namespace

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

Label& Label::setWrap(bool on) {
    if (wrap_ == on) return *this;
    wrap_ = on;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

Label& Label::setElide(bool on) {
    if (elide_ == on) return *this;
    elide_ = on;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

Size Label::measure(Size available) {
    Context* ctx = context();
    if (!ctx) return {0, 0};
    const Style& s = style();
    float scale = ctx->userScale() * (window() ? window()->dpiScale() : 1.0f);
    TextOptions opts;
    if ((wrap_ || elide_) && std::isfinite(available.w)) {
        opts.maxWidth = std::max(0.f, available.w - s.padding.left - s.padding.right);
        opts.wrap = wrap_;
        opts.elide = elide_ && !wrap_;
    }
    Size t = ctx->fonts().measure(text_, fontFamilyOf(*this), s.fontSize, scale, opts);
    return {t.w + s.padding.left + s.padding.right, t.h + s.padding.top + s.padding.bottom};
}

void Label::paintContent(Painter& p) {
    Context* ctx = context();
    const Style& s = style();
    Color color = textColor();
    if (!ctx || text_.empty() || color.a == 0) return;
    Rect content = bounds().inset(s.padding);
    TextOptions opts;
    if (wrap_ || elide_) {
        opts.maxWidth = std::max(0.f, content.w);
        opts.wrap = wrap_;
        opts.elide = elide_ && !wrap_;
    }
    GlyphRun run = ctx->fonts().shape(text_, fontFamilyOf(*this), s.fontSize, p.scale(), opts);
    Vec2 origin{content.x, content.y + (content.h - run.size.h) * 0.5f};
    constexpr float kEps = 1e-3f;
    bool overflow = run.size.w > content.w + kEps || run.size.h > content.h + kEps;
    if (overflow) p.pushClip(bounds());
    p.glyphRun(run, origin, color);
    if (overflow) p.popClip();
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
