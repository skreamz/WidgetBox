#include "widgets.hpp"

#include <algorithm>
#include <cmath>
#include <variant>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/event.hpp>
#include <widgetbox/texture_id.hpp>

namespace inventory {

SlotView::SlotView(Place place, std::size_t index, float size) : place_(place), index_(index), size_(size) {
    icon_ = &add<wb::Image>(wb::TextureId::Invalid, wb::Size{48, 48});
    icon_->setTag("icon");
    icon_->setHitTestVisible(false);
    count_ = &add<wb::Label>("");
    count_->setTag("count");
    count_->setHitTestVisible(false);
    count_->setVisible(false, wb::Transition::Immediate);
    setAccessibleRole(wb::AccessRole::Button);
}

void SlotView::arrange(wb::Rect r) {
    wb::Widget::arrange(r);
    // The icon: 48 units (24 texels at two units each) centred; the count at the bottom right.
    const float icon = std::floor(std::min(48.f, r.w - 12));
    icon_->arrange({std::round(r.x + (r.w - icon) * 0.5f), std::round(r.y + (r.h - icon) * 0.5f), icon, icon});
    if (count_->visible()) {
        const wb::Size c = count_->measure({r.w, r.h});
        count_->arrange({r.x + r.w - c.w - 4, r.y + r.h - c.h - 3, c.w, c.h});
    }
}

bool SlotView::handleEvent(const wb::Event& e) {
    const auto* p = std::get_if<wb::PointerEvent>(&e);
    if (!p || p->action != wb::PointerAction::Down) return false;
    if (p->button == 0) {
        pointerPress_ = true;
        doublePress_ = p->clicks >= 2;
        return true;
    }
    if (p->button == 2 && p->type == wb::PointerType::Mouse) {
        if (onAction) onAction(*this);
        return true;
    }
    return false;
}

void SlotView::activate() {
    // A click completes, or Enter, Space or A on the focused slot.
    const bool fromPointer = pointerPress_, twice = doublePress_;
    pointerPress_ = doublePress_ = false;
    if ((!fromPointer || twice) && onAction) onAction(*this);
}

void SlotView::hoverWithinChanged(bool inside) {
    hovered_ = inside;
    hoverDirty_ = true;
    requestAfterLayout();
}

void SlotView::afterLayout() {
    if (!hoverDirty_) return;
    hoverDirty_ = false;
    if (onHover) onHover(*this, hovered_);
}

int SlotGrid::columnsFor(float width) const {
    if (!std::isfinite(width)) return max_;
    const int fit = static_cast<int>(std::floor((width - 2 * margin_ + gap_) / (cell_ + gap_)));
    return std::clamp(fit, min_, max_);
}

wb::Size SlotGrid::measure(wb::Size available) {
    const int cols = columnsFor(available.w);
    const auto n = static_cast<int>(children().size());
    const int rows = (n + cols - 1) / cols;
    const float w = static_cast<float>(cols) * cell_ + static_cast<float>(cols - 1) * gap_ + 2 * margin_;
    const float h = static_cast<float>(rows) * cell_ + static_cast<float>(std::max(rows - 1, 0)) * gap_ + 2 * margin_;
    return {w, h};
}

void SlotGrid::arrange(wb::Rect r) {
    wb::Widget::arrange(r);
    columns_ = columnsFor(r.w);
    const float gridW = static_cast<float>(columns_) * cell_ + static_cast<float>(columns_ - 1) * gap_;
    const float left = std::floor(r.x + (r.w - gridW) * 0.5f);
    std::size_t i = 0;
    for (const auto& c : children()) {
        const auto col = static_cast<int>(i % static_cast<std::size_t>(columns_));
        const auto row = static_cast<int>(i / static_cast<std::size_t>(columns_));
        c->arrange({left + static_cast<float>(col) * (cell_ + gap_), r.y + margin_ + static_cast<float>(row) * (cell_ + gap_),
                    cell_, cell_});
        ++i;
    }
}

void Shell::arrange(wb::Rect r) {
    wb::Column::arrange(r);
    requestAfterLayout();
}

void Shell::afterLayout() {
    if (handler_) handler_();
}

}  // namespace inventory
