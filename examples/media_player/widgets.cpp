#include "widgets.hpp"

#include <algorithm>
#include <cmath>

#include <widgetbox/painter.hpp>
#include <widgetbox/theme.hpp>

namespace media_player {

void Spectrum::setLevels(std::span<const float, kBands> levels) {
    bool changed = false;
    for (std::size_t i = 0; i < kBands; ++i) {
        const float v = std::clamp(levels[i] == levels[i] ? levels[i] : 0.f, 0.f, 1.f);
        if (v != levels_[i]) {
            levels_[i] = v;
            changed = true;
        }
    }
    if (changed) invalidatePaint();
}

wb::Size Spectrum::measure(wb::Size available) {
    const float w = std::isfinite(available.w) ? available.w : 240.f;
    return {w, kMinHeight};
}

void Spectrum::paintContent(wb::Painter& p) {
    // The bars take at most kMaxHeight, centred in a taller box.
    wb::Rect b = bounds().inset(style().padding);
    if (!(b.w > 0) || !(b.h > 0)) return;
    if (b.h > kMaxHeight) {
        b.y += (b.h - kMaxHeight) * 0.5f;
        b.h = kMaxHeight;
    }
    const wb::Color accent = theme().tokens().palette.primary;
    wb::Color top = wb::lerp(accent, wb::Color{255, 255, 255, 255}, 0.45f);
    wb::Color dim = theme().tokens().palette.border;
    // The bars stand on a baseline at 80% of the height; the rest is their reflection.
    const float base = b.y + b.h * 0.8f;
    const float gap = std::max(2.f, b.w / static_cast<float>(kBands) * 0.28f);
    const float barW = (b.w - gap * static_cast<float>(kBands - 1)) / static_cast<float>(kBands);
    if (!(barW > 0)) return;
    const float radius = std::min(barW * 0.5f, 3.f);
    for (std::size_t i = 0; i < kBands; ++i) {
        const float x = b.x + static_cast<float>(i) * (barW + gap);
        // A dim stub shows where each bar stands even at rest.
        p.fillRoundedRect({x, base - 3, barW, 3}, radius, dim);
        const float h = (base - b.y) * levels_[i];
        if (h < 1.f) continue;
        const wb::Color mid = wb::lerp(accent, top, levels_[i]);
        p.fillGradient({x, base - h + radius, barW, h - radius}, mid, mid, accent, accent);
        p.fillRoundedRect({x, base - h, barW, std::min(h, 2 * radius)}, radius, mid);
        wb::Color reflect = accent;
        reflect.a = 46;
        wb::Color clear = accent;
        clear.a = 0;
        const float rh = std::min(h * 0.35f, b.y + b.h - base - 1);
        if (rh > 1) p.fillGradient({x, base + 1, barW, rh}, reflect, reflect, clear, clear);
    }
}

void Shell::arrange(wb::Rect r) {
    wb::Column::arrange(r);
    requestAfterLayout();
}

void Shell::afterLayout() {
    if (handler_) handler_();
}

}  // namespace media_player
