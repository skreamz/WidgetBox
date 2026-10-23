#include <algorithm>
#include <array>

#include "widget_text.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace {
constexpr float kIndicator = 16;  // the indicator's width and height
constexpr float kGap = 8;         // between the indicator and the text
constexpr float kDot = 6;         // a checked Radio's dot diameter

constexpr std::array<std::string_view, 1> kParts{"indicator"};

Rect indicatorBox(Rect content) {
    return {content.x, content.y + (content.h - kIndicator) * 0.5f, kIndicator, kIndicator};
}
}  // namespace

namespace detail {

std::span<const std::string_view> Toggle::styleParts() const { return kParts; }

void Toggle::setTextImpl(std::string t) {
    text_ = std::move(t);
    invalidateLayout();
    invalidatePaint();
}

Size Toggle::measure(Size) {
    const Insets pad = style().padding;
    const Size t = measureText(*this, text_, {});
    return {kIndicator + kGap + t.w + pad.left + pad.right, std::max(kIndicator, t.h) + pad.top + pad.bottom};
}

void Toggle::paintContent(Painter& p) {
    const Rect content = bounds().inset(style().padding);
    const Style& part = partStyle(0);
    const Rect box = indicatorBox(content);
    if (part.background.a > 0) p.fillRoundedRect(box, part.radius, part.background);
    if (part.border.a > 0 && part.borderWidth > 0) p.strokeRoundedRect(box, part.radius, part.borderWidth, part.border);
    if (checked()) paintIndicator(p, box, part);
    const float x = content.x + kIndicator + kGap;
    paintText(p, *this, text_, {x, content.y, std::max(0.f, content.x + content.w - x), content.h},
              style().foreground, {});
}

}  // namespace detail

Checkbox::Checkbox(std::string text, bool checked) : Toggle(std::move(text)) { setCheckedState(checked); }

void Checkbox::activate() {
    const bool next = !checked();
    setCheckedState(next);
    toggled.emit(next);
}

void Checkbox::paintIndicator(Painter& p, Rect box, const Style& part) {
    const Vec2 pts[] = {{box.x + 4, box.y + 8.5f}, {box.x + 7, box.y + 11.5f}, {box.x + 12, box.y + 5}};
    p.strokePolyline(pts, 2, part.foreground);
}

Radio::Radio(std::string text, bool checked) : Toggle(std::move(text)) { setCheckedState(checked); }

Radio* Radio::checkedSibling() const {
    if (!parent()) return nullptr;
    for (const auto& c : parent()->children())
        if (auto* r = dynamic_cast<Radio*>(c.get()); r && r != this && r->checked()) return r;
    return nullptr;
}

Radio& Radio::setChecked(bool on) {
    if (on)
        if (Radio* other = checkedSibling()) other->setCheckedState(false);
    setCheckedState(on);
    return *this;
}

void Radio::activate() {
    if (checked()) return;
    Radio* other = checkedSibling();
    if (other) other->setCheckedState(false);
    setCheckedState(true);
    if (other) other->toggled.emit(false);
    toggled.emit(true);
}

void Radio::paintIndicator(Painter& p, Rect box, const Style& part) {
    const float o = (kIndicator - kDot) * 0.5f;
    p.fillRoundedRect({box.x + o, box.y + o, kDot, kDot}, kDot * 0.5f, part.foreground);
}

}  // namespace wb
