#include "widgetbox/widgets.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <variant>
#include <vector>

#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {
constexpr float kIndicator = 16;  // the indicator's width and height
constexpr float kGap = 8;         // between the indicator and the text
constexpr float kDot = 6;         // a checked Radio's dot diameter

constexpr float kDashW = 8, kDashH = 2;  // an indeterminate Checkbox's dash

constexpr std::array<std::string_view, 1> kParts{"indicator"};
constexpr std::array<std::string_view, 2> kCheckboxParts{"indicator", "mixed"};

Rect indicatorBox(Rect content) {
    return {content.x, content.y + (content.h - kIndicator) * 0.5f, kIndicator, kIndicator};
}

// A sibling radio that arrows may move to and that keeps the group's Tab stop: enabled and
// visible (siblings share their ancestors, so the own flag decides).
bool usableRadio(const Radio& r) { return r.visible() && r.enabled(); }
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
    const Size t = detail::measureText(*this, text_, {});
    return {kIndicator + kGap + t.w + pad.left + pad.right, std::max(kIndicator, t.h) + pad.top + pad.bottom};
}

void Toggle::paintContent(Painter& p) {
    const Rect content = bounds().inset(style().padding);
    const std::size_t index = indicatorPart();
    const Style& part = partStyle(index);
    const Rect box = indicatorBox(content);
    {
        // The box, then its mark (the tick, dash or dot) over the whole indicator box.
        const auto slot = static_cast<PartSlot>(index + 1);
        PartEffects fx(p, *this, slot, box, part);
        paintSkinOrFill(p, *this, slot, box, part, part.radius);
        if (part.border.a > 0 && part.borderWidth > 0)
            p.strokeRoundedRect(box, part.radius, part.borderWidth, part.border);
        // The mark shows while checked (or in the other parts): a transition into or out of
        // the checked state fades it in or out, never through a look neither end shows.
        const bool always = index != 0;
        const MarkShown shown{.from = always || SkinClocks::transitionFrom(*this).has(WidgetState::Checked),
                              .to = always || checked()};
        paintMark(p, *this, slot, box, part, shown, [&] { paintIndicator(p, box, part); });
    }
    const float x = content.x + kIndicator + kGap;
    TextOptions opts;
    opts.maxWidth = std::max(0.f, content.x + content.w - x);
    opts.elide = true;
    paintText(p, *this, text_, {x, content.y, opts.maxWidth, content.h}, style().foreground, opts);
}

}  // namespace detail

Checkbox::Checkbox(std::string text, bool checked) : Toggle(std::move(text)) { setCheckedState(checked); }

std::span<const std::string_view> Checkbox::styleParts() const { return kCheckboxParts; }

Checkbox& Checkbox::setIndeterminate(bool on) {
    if (on == indeterminate_) return *this;
    indeterminate_ = on;
    invalidatePaint();
    return *this;
}

// An indeterminate box always checks (the mixed value becomes true).
void Checkbox::activate() {
    const bool next = indeterminate_ || !checked();
    indeterminate_ = false;
    setCheckedState(next);
    invalidatePaint();
    toggled.emit(next);
}

void Checkbox::paintIndicator(Painter& p, Rect box, const Style& part) {
    if (indeterminate_) {
        p.fillRect({box.x + (box.w - kDashW) * 0.5f, box.y + (box.h - kDashH) * 0.5f, kDashW, kDashH}, part.foreground);
        return;
    }
    const Vec2 pts[] = {{box.x + 4, box.y + 8.5f}, {box.x + 7, box.y + 11.5f}, {box.x + 12, box.y + 5}};
    p.strokePolyline(pts, 2, part.foreground);
}

Radio::Radio(std::string text, bool checked) : Toggle(std::move(text)) { setCheckedState(checked); }

std::vector<Radio*> Radio::checkedSiblings() const {
    std::vector<Radio*> out;
    if (!parent()) return out;
    for (const auto& c : parent()->children())
        if (auto* r = dynamic_cast<Radio*>(c.get()); r && r != this && r->checked()) out.push_back(r);
    return out;
}

Radio& Radio::setChecked(bool on) {
    if (on)
        for (Radio* other : checkedSiblings()) other->setCheckedState(false);
    setCheckedState(on);
    return *this;
}

void Radio::activate() {
    if (checked()) return;
    // Handlers may remove radios: the removals wait for this scope, so the pointers stay valid.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const std::vector<Radio*> others = checkedSiblings();
    for (Radio* other : others) other->setCheckedState(false);
    setCheckedState(true);
    // A handler may check a radio again (unchecking this one): each signal reports the state
    // as it still is when its turn comes.
    for (Radio* other : others)
        if (!other->checked()) other->toggled.emit(false);
    if (checked()) toggled.emit(true);
}

Radio* Radio::stepSibling(int step) const {
    if (!parent()) return nullptr;
    std::vector<Radio*> group;
    std::size_t self = 0;
    for (const auto& c : parent()->children()) {
        auto* r = dynamic_cast<Radio*>(c.get());
        if (!r) continue;
        if (r == this) self = group.size();
        else if (!usableRadio(*r) || removalPendingFor(*r)) continue;
        group.push_back(r);
    }
    const std::size_t n = group.size();
    if (n < 2) return nullptr;
    return group[step > 0 ? (self + 1) % n : (self + n - 1) % n];
}

bool Radio::handleEvent(const Event& e) {
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down || k->mods.ctrl || k->mods.alt || k->mods.super || k->mods.shift) return false;
    int step = 0;
    switch (k->key) {
    case Key::Left: case Key::Up: step = -1; break;
    case Key::Right: case Key::Down: step = 1; break;
    default: return false;
    }
    Radio* next = stepSibling(step);
    if (!next) return false;
    // Focus handlers may remove radios: the removals wait for this scope.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    next->focus();
    // Used only when focus landed there (a focus handler may have moved it on).
    if (!next->hasFocus()) return false;
    next->scrollIntoView();
    if (!removalPendingFor(*next) && next->enabled()) next->activate();
    return true;
}

// Tab enters a group at its checked radio only.
bool Radio::skipsTab() const {
    if (checked() || !parent()) return false;
    for (const auto& c : parent()->children())
        if (auto* r = dynamic_cast<Radio*>(c.get()); r && r != this && r->checked() && usableRadio(*r))
            return true;
    return false;
}

void Radio::paintIndicator(Painter& p, Rect box, const Style& part) {
    const float o = (kIndicator - kDot) * 0.5f;
    p.fillRoundedRect({box.x + o, box.y + o, kDot, kDot}, kDot * 0.5f, part.foreground);
}

// Activate is Widget's: activate(), as Space and a click run it.
void detail::Toggle::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = text_;
    out.states.checkable = true;
}

void Checkbox::describeAccessibility(AccessInfo& out) const {
    Toggle::describeAccessibility(out);
    // Mixed is neither checked nor unchecked (checked() is kept underneath).
    out.states.mixed = indeterminate_;
    if (indeterminate_) out.states.checked = false;
}

}  // namespace wb
