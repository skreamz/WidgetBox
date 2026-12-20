#include "widgetbox/widgets.hpp"

#include <algorithm>
#include <cmath>

#include "layout_detail.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/image.hpp"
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
    if (t == text_) return *this;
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

Label& Label::setMaxLines(int lines) {
    lines = std::max(lines, 0);
    if (maxLines_ == lines) return *this;
    maxLines_ = lines;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

Label& Label::setTextAlign(Align a) {
    if (textAlign_ == a) return *this;
    textAlign_ = a;
    invalidatePaint();  // the measured size does not depend on the alignment
    return *this;
}

Size Label::measure(Size available) {
    if (!context()) return {0, 0};
    const Style& s = style();
    TextOptions opts;
    if ((wrap_ || elide_ || maxLines_ > 0) && std::isfinite(available.w)) {
        opts.maxWidth = std::max(0.f, available.w - s.padding.left - s.padding.right);
        opts.wrap = wrap_;
        opts.elide = elide_ && !wrap_;
    }
    opts.maxLines = maxLines_;
    Size t = detail::measureText(*this, text_, detail::multiLineOptions(s, opts));
    return {t.w + s.padding.left + s.padding.right, t.h + s.padding.top + s.padding.bottom};
}

void Label::paintContent(Painter& p) {
    Rect content = bounds().inset(style().padding);
    TextOptions opts;
    if (wrap_ || elide_ || maxLines_ > 0) {
        opts.maxWidth = std::max(0.f, content.w);
        opts.wrap = wrap_;
        opts.elide = elide_ && !wrap_;
    }
    opts.maxLines = maxLines_;
    // An overflowing run clips to the bounds, not the content box. Fill draws like Start.
    const Align h = textAlign_ == Align::Fill ? Align::Start : textAlign_;
    detail::paintText(p, *this, text_, content, textColor(), detail::multiLineOptions(style(), opts), h, bounds());
}

Color Label::textColor() const { return style().foreground; }

namespace {
constexpr float kButtonGap = 6;  // between a Button's icons and its text
}  // namespace

Button& Button::onClick(std::function<void()> fn) {
    clicked.connect(std::move(fn));
    return *this;
}

Button& Button::setText(std::string t) {
    if (t == text_) return *this;
    text_ = std::move(t);
    invalidateLayout();
    invalidatePaint();
    return *this;
}

Size Button::measure(Size available) {
    const Insets pad = style().padding;
    const Size inner{std::max(0.f, available.w - pad.left - pad.right),
                     std::max(0.f, available.h - pad.top - pad.bottom)};
    float w = 0, h = 0;
    int items = 0;
    for (const auto& c : children()) {
        if (!c->visible()) continue;
        const Size s = detail::preferredSize(*c, inner);
        w += s.w;
        h = std::max(h, s.h);
        ++items;
    }
    if (!context()) return {w + pad.left + pad.right, h + pad.top + pad.bottom};
    // The text's height counts even when it is empty, so an empty Button keeps a line's height.
    const Size t = detail::measureText(*this, text_, {});
    if (!text_.empty()) ++items;
    w += t.w + kButtonGap * static_cast<float>(std::max(0, items - 1));
    h = std::max(h, t.h);
    return {w + pad.left + pad.right, h + pad.top + pad.bottom};
}

void Button::arrange(Rect r) {
    Widget::arrange(r);
    const Rect content = r.inset(style().padding);
    float x = content.x;
    for (const auto& c : children()) {
        if (!c->visible()) continue;
        const Size s = detail::preferredSize(*c, {content.w, content.h});
        // A no-op once set, so a re-layout does not mark the hover dirty.
        c->setHitTestVisible(false);
        c->arrangeCached({x, content.y + (content.h - s.h) * 0.5f, s.w, s.h});
        x += s.w + kButtonGap;
    }
    // Relative to the bounds' origin: a scroll may move the Button without arranging it.
    textBox_ = {x - r.x, content.y - r.y, std::max(0.f, content.x + content.w - x), content.h};
}

void Button::paintContent(Painter& p) {
    const Rect b = bounds();
    // One line in a box that cannot grow (a large system text size): it elides.
    TextOptions opts;
    opts.maxWidth = textBox_.w;
    opts.elide = true;
    detail::paintText(p, *this, text_, {b.x + textBox_.x, b.y + textBox_.y, textBox_.w, textBox_.h},
                      style().foreground, opts);
}

Spacer::Spacer(float size) : size_(std::isfinite(size) && size > 0 ? size : 0.f) {
    setHitTestVisible(false);
    if (size_ == 0) layout().stretch = 1;
}

Size Spacer::measure(Size) { return {size_, size_}; }

Size Separator::measure(Size) {
    const float bw = style().borderWidth;
    const float t = std::isfinite(bw) && bw > 0 ? bw : 0.f;
    return orientation_ == Orientation::Horizontal ? Size{0, t} : Size{t, 0};
}

void Separator::paint(Painter& p) {
    const Style& s = style();
    if (s.border.a > 0 && !bounds().empty()) p.fillRect(bounds(), s.border);
}

namespace {
Size cleanSize(Size s) {
    auto f = [](float v) { return std::isfinite(v) && v > 0 ? v : 0.f; };
    return {f(s.w), f(s.h)};
}
}  // namespace

Image::Image(TextureId tex, Size natural, Rect uv) : tex_(tex), natural_(cleanSize(natural)), uv_(uv) {}

Image::Image(const ImageAsset& a) : Image(a.texture(), a.size()) {}

Image& Image::setTexture(TextureId tex, Size natural, Rect uv) {
    const Size n = cleanSize(natural);
    if (tex == tex_ && n == natural_ && uv == uv_) return *this;
    if (n != natural_) invalidateLayout();  // the texture and the uv alone do not change the size
    tex_ = tex;
    natural_ = n;
    uv_ = uv;
    invalidatePaint();
    return *this;
}

Image& Image::setFit(ImageFit f) {
    if (fit_ == f) return *this;
    fit_ = f;
    invalidatePaint();
    return *this;
}

Image& Image::setTint(Color c) {
    if (c == tint_) return *this;
    tint_ = c;
    invalidatePaint();
    return *this;
}

Size Image::measure(Size) {
    const Insets pad = style().padding;
    return {natural_.w + pad.left + pad.right, natural_.h + pad.top + pad.bottom};
}

void Image::paintContent(Painter& p) {
    const Rect box = bounds().inset(style().padding);
    if (tex_ == TextureId::Invalid || tint_.a == 0 || box.empty()) return;
    const TextureFilter filter = style().imageFilter;
    if (fit_ == ImageFit::Fill) {
        p.image(tex_, box, uv_, tint_, filter);
        return;
    }
    if (natural_.w <= 0 || natural_.h <= 0) return;
    // The image's displayed size before cropping.
    Size shown = natural_;
    if (fit_ != ImageFit::Natural) {
        const float kx = box.w / natural_.w, ky = box.h / natural_.h;
        const float k = fit_ == ImageFit::Contain ? std::min(kx, ky) : std::max(kx, ky);
        shown = {natural_.w * k, natural_.h * k};
    }
    // Whatever is larger than the box is cropped from the uv, centred, never clipped.
    const Size vis{std::min(shown.w, box.w), std::min(shown.h, box.h)};
    const float fx = vis.w / shown.w, fy = vis.h / shown.h;
    const Rect uv{uv_.x + uv_.w * (1 - fx) * 0.5f, uv_.y + uv_.h * (1 - fy) * 0.5f, uv_.w * fx, uv_.h * fy};
    const Rect dst{box.x + (box.w - vis.w) * 0.5f, box.y + (box.h - vis.h) * 0.5f, vis.w, vis.h};
    p.image(tex_, dst, uv, tint_, filter);
}

// --- Accessibility ---------------------------------------------------------------------------

void Label::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = text_;
}

void Button::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = text_;
}

void Image::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    // Decoration: nothing to say and nothing to do. Generic with no name and no action is a
    // leaf the tree leaves out; an app-set name (applied after this) keeps the Image role.
    if (out.name.empty() && !hasAccessibleNameOverride() && out.actions == AccessActions{})
        out.role = AccessRole::Generic;
}

}  // namespace wb
