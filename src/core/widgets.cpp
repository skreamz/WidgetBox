#include "widgetbox/widgets.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include "layout_detail.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "texture_size.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/button_group.hpp"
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

Label& Label::setTextDirection(TextDirection d) {
    if (direction_ == d) return *this;
    direction_ = d;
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

Label& Label::setShrinkToFit(float leastSize) {
    if (detail::setLeastSize(fit_, leastSize)) invalidatePaint();  // the measured size does not depend on it
    return *this;
}

float Label::shrinkToFit() const { return fit_ ? fit_->least : 0.0f; }

Color Label::textColor() const { return style().foreground; }

namespace {
constexpr float kButtonGap = 6;  // between a Button's icons and its text
}  // namespace

Button::Button(std::string text) : text_(std::move(text)) {}

Button::~Button() {
    if (group_) group_->forget(*this);
}

Button& Button::onClick(std::function<void()> fn) {
    clicked.connect(std::move(fn));
    return *this;
}

Button& Button::setText(std::string t) {
    detail::OwnText::appSet(*this, detail::OwnText::Text);
    if (t == text_) return *this;
    text_ = std::move(t);
    invalidateLayout();
    invalidatePaint();
    return *this;
}

Button& Button::setContentAlign(Align a) {
    if (a == contentAlign_) return *this;
    contentAlign_ = a;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

Button& Button::setShrinkToFit(float leastSize) {
    if (!detail::setLeastSize(fit_, leastSize)) return *this;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

float Button::shrinkToFit() const { return fit_ ? fit_->least : 0.0f; }

Button& Button::setTrailing(Widget* child) {
    if (child && child->parent() != this) return *this;
    if (child == trailing_) return *this;
    trailing_ = child;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

void Button::childDetached(Widget& child) {
    if (&child == trailing_) trailing_ = nullptr;
}

Button& Button::setCheckable(bool on) {
    if (on == checkable_) return *this;
    if (!on) {
        setCheckedState(false);
        if (group_) group_->remove(*this);
    }
    checkable_ = on;
    invalidatePaint();
    return *this;
}

Button& Button::setChecked(bool on) {
    if (!checkable_ || on == checked()) return *this;
    setCheckedState(on);
    if (ButtonGroup* g = group_) {
        if (on && g->exclusive()) g->uncheckOthers(*this);
        // Last: a slot may destroy the group or this button.
        g->checkedChanged.emit(g->checked());
    }
    return *this;
}

void Button::activate() {
    Context* const ctx = context();
    // Feedback and signals below run user code: a removal waits (runActivate holds one too).
    std::optional<Context::DispatchGuard> guard;
    if (ctx) guard.emplace(*ctx);
    if (checkable_ && !(group_ && group_->exclusive() && checked())) {
        const bool on = !checked();
        ButtonGroup* const g = group_;
        // The group's liveness: a slot may destroy it (and another may take its address).
        const std::shared_ptr<bool> groupAlive = g ? g->alive_ : nullptr;
        const auto live = [&groupAlive] { return groupAlive && *groupAlive; };
        // As Radio: the others first, then this one, then the signals.
        const std::vector<Button*> others =
            g && on && g->exclusive() ? g->uncheckOthers(*this) : std::vector<Button*>{};
        setCheckedState(on);
        // Toggle (not Activate) for a checkable button, before the signals. runActivate's scope
        // keeps this alive through a handler's removal.
        if (ctx) ctx->emitFeedback(UiFeedback::Toggle, this);
        // Each signal runs user code: a slot may remove a button (the removal waits for
        // runActivate's dispatch scope, so this stays alive), delete a button that is in no
        // window (which takes it out of the group), take a button (this one too) out of the
        // group or destroy the group. Each signal reports the state as it still is when its
        // turn comes, for the buttons still in the group, while the group lives.
        for (Button* other : others) {
            if (!live()) break;  // the group is gone: the others may be too
            const auto& members = g->buttons();
            if (std::find(members.begin(), members.end(), other) == members.end()) continue;
            if (!other->checked() && !removalPendingFor(*other)) other->toggled.emit(false);
        }
        if (removalPendingFor(*this)) return;
        if (checked() == on) toggled.emit(on);
        if (removalPendingFor(*this)) return;
        if (live()) g->checkedChanged.emit(g->checked());
        if (removalPendingFor(*this)) return;
        clicked.emit();
        return;
    }
    if (ctx) ctx->emitFeedback(UiFeedback::Activate, this);
    clicked.emit();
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
    const Size avail{content.w, content.h};
    Widget* const trail = trailing_ && trailing_->visible() ? trailing_ : nullptr;
    // The group's width: the icons, the text and the gaps between them.
    float fixed = 0;
    int items = 0;
    for (const auto& c : children()) {
        if (!c->visible()) continue;
        fixed += detail::preferredSize(*c, avail).w;
        ++items;
    }
    float textW = !text_.empty() && context() ? detail::measureText(*this, text_, {}).w : 0.f;
    if (!text_.empty()) ++items;
    fixed += kButtonGap * static_cast<float>(std::max(0, items - 1));
    const float textSpace = std::max(0.f, content.w - fixed);
    if (fit_) {
        fit_->room = Size{textSpace, content.h};
        const float size = detail::fittedSize(*fit_, *this, text_, {}, *fit_->room);
        if (size < style().fontSize) textW = detail::measureTextAt(*this, size, text_, {}).w;
    }
    const float shown = std::min(textW, textSpace);
    const float spare = std::max(0.f, content.w - fixed - shown);
    const float shift = contentAlign_ == Align::Center ? spare * 0.5f : contentAlign_ == Align::End ? spare : 0.f;

    // Worked out left to right, and each place reflected in r at the end.
    const bool mirror = detail::rtl(*this);
    auto place = [&](Widget& c, float& x) {
        const Size s = detail::preferredSize(c, avail);
        // A no-op once set, so a re-layout does not mark the hover dirty.
        c.setHitTestVisible(false);
        c.arrangeCached(detail::mirrorIf(mirror, r, {x, content.y + (content.h - s.h) * 0.5f, s.w, s.h}));
        x += s.w + kButtonGap;
    };
    // Shifted groups start on a whole layout unit (rounded down, so End never overflows).
    float x = shift > 0.f ? std::floor(content.x + shift) : content.x;
    for (const auto& c : children())
        if (c->visible() && c.get() != trail) place(*c, x);
    // Without a trailing child at Start, the text runs to the content box's end, as it
    // always has; otherwise it takes its own width (elided to what is left).
    const float boxW = !trail && shift <= 0.f ? std::max(0.f, content.x + content.w - x) : shown;
    // Relative to the bounds' origin: a scroll may move the Button without arranging it.
    const Rect text = detail::mirrorIf(mirror, r, {x, content.y, boxW, content.h});
    textBox_ = {text.x - r.x, text.y - r.y, text.w, text.h};
    if (trail) {
        x += text_.empty() ? 0.f : shown + kButtonGap;
        place(*trail, x);
    }
}

void Button::paintContent(Painter& p) {
    const Rect b = bounds();
    // One line in a box that cannot grow (a large system text size): it elides.
    TextOptions opts;
    opts.maxWidth = textBox_.w;
    opts.elide = true;
    const Rect box{b.x + textBox_.x, b.y + textBox_.y, textBox_.w, textBox_.h};
    // The room, not the box: the box is as wide as the text that arrange() found the size of.
    const float size =
        fit_ && fit_->room ? detail::fittedSize(*fit_, *this, text_, {}, *fit_->room) : style().fontSize;
    detail::paintTextAt(p, *this, size, text_, box, style().foreground, opts, Align::Start, box);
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

Image::Image(std::string textureName) : textureName_(std::move(textureName)) {}

Image::Image(const ImageAsset& a) : Image(a.texture(), a.size()) {}

Image& Image::setTexture(TextureId tex, Size natural, Rect uv) {
    const Size n = cleanSize(natural);
    const bool named = !textureName_.empty();
    if (!named && tex == tex_ && n == natural_ && uv == uv_) return *this;
    // The texture and the uv alone do not change the size.
    if (named || n != natural_) invalidateLayout();
    textureName_.clear();
    followName();
    tex_ = tex;
    natural_ = n;
    uv_ = uv;
    invalidatePaint();
    return *this;
}

Image& Image::setTextureName(std::string name) {
    if (!name.empty() && name == textureName_) return *this;
    if (name.empty() && textureName_.empty() && tex_ == TextureId::Invalid && natural_ == Size{}) return *this;
    textureName_ = std::move(name);
    tex_ = TextureId::Invalid;
    natural_ = {};
    uv_ = {0, 0, 1, 1};
    followName();
    invalidateLayout();
    invalidatePaint();
    return *this;
}

void Image::followName() {
    nameId_ = TextureName::Invalid;  // names no change, so a connection may stay
    Context* c = context();
    if (!c || textureName_.empty()) return;
    nameId_ = c->textureName(textureName_);
    if (c->textureNames_[static_cast<std::size_t>(nameId_) - 1].pending) {
        c->imageNamePending_ = true;
        c->requestRedraw();
    }
    if (sizeChanged_.connected()) return;  // to this Context: joinedWindow() drops another's
    sizeChanged_ = c->textureSizeChanged_.connect([this](TextureName changed) {
        if (changed != nameId_) return;
        if (drawn()) invalidateLayout();
        else invalidateUndrawnLayout();
    });
}

Image::Picture Image::picture() const {
    if (textureName_.empty()) return {tex_, natural_, uv_};
    const Context* c = context();
    const TextureRef* ref = c ? c->lookupTexture(nameId_) : nullptr;
    if (!ref) return {TextureId::Invalid, {}, {0, 0, 1, 1}};
    const Rect g = ref->region;
    const Size t = ref->textureSize;
    const Rect uv = g.empty() ? Rect{0, 0, 1, 1} : Rect{g.x / t.w, g.y / t.h, g.w / t.w, g.h / t.h};
    return {ref->texture, detail::textureShownSize(ref), uv};
}

TextureId Image::texture() const { return picture().tex; }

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

Image& Image::setMirrored(bool on) {
    if (on == mirrored_) return *this;
    mirrored_ = on;
    invalidatePaint();
    return *this;
}

Size Image::measure(Size) {
    const Insets pad = style().padding;
    const Size natural = picture().natural;
    return {natural.w + pad.left + pad.right, natural.h + pad.top + pad.bottom};
}

void Image::paintContent(Painter& p) {
    const Rect box = detail::paddedBox(*this, style().padding);
    const bool flip = mirrored_ && detail::rtl(*this);
    const auto [tex, natural, src] = picture();
    if (tex == TextureId::Invalid || tint_.a == 0 || box.empty()) return;
    const TextureFilter filter = style().imageFilter;
    if (fit_ == ImageFit::Fill) {
        p.image(tex, box, flip ? detail::flippedUv(src) : src, tint_, filter);
        return;
    }
    if (natural.w <= 0 || natural.h <= 0) return;
    // The image's displayed size before cropping.
    Size shown = natural;
    if (fit_ != ImageFit::Natural) {
        const float kx = box.w / natural.w, ky = box.h / natural.h;
        const float k = fit_ == ImageFit::Contain ? std::min(kx, ky) : std::max(kx, ky);
        shown = {natural.w * k, natural.h * k};
    }
    // Whatever is larger than the box is cropped from the uv, centred, never clipped.
    const Size vis{std::min(shown.w, box.w), std::min(shown.h, box.h)};
    const float fx = vis.w / shown.w, fy = vis.h / shown.h;
    const Rect uv{src.x + src.w * (1 - fx) * 0.5f, src.y + src.h * (1 - fy) * 0.5f, src.w * fx, src.h * fy};
    const Rect dst{box.x + (box.w - vis.w) * 0.5f, box.y + (box.h - vis.h) * 0.5f, vis.w, vis.h};
    p.image(tex, dst, flip ? detail::flippedUv(uv) : uv, tint_, filter);
}

// --- Accessibility ---------------------------------------------------------------------------

void Label::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = text();
}

void Button::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = text_;
    // The library's tooltip for a cut text says nothing more to a screen reader.
    if (out.description == text_ && !detail::OwnText::isAppSet(*this, detail::OwnText::Tooltip)) out.description.clear();
    if (checkable_) out.states.checkable = true;
}

void Image::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    // Decoration: nothing to say and nothing to do. Generic with no name and no action is a
    // leaf the tree leaves out; an app-set name (applied after this) keeps the Image role.
    if (out.name.empty() && !hasAccessibleNameOverride() && out.actions == AccessActions{})
        out.role = AccessRole::Generic;
}

}  // namespace wb
