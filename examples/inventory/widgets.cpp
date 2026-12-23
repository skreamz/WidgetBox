#include "widgets.hpp"

#include <algorithm>
#include <cmath>

#include <widgetbox/accessibility.hpp>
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
    setInteractive(true);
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

}  // namespace inventory
