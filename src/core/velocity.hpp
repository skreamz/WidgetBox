#pragma once
// Internal: a pointer's velocity from its recent samples (pan, swipe, pinch, rotate; ScrollArea's fling).
#include <algorithm>
#include <array>
#include <cstddef>

#include "widgetbox/geometry.hpp"
#include "widgetbox/scroll_area.hpp"

namespace wb::detail {

// The last 64 (time, position) samples, oldest overwritten. velocity() is ScrollArea's 2b-1 fling
// formula: from the first sample in the last ScrollArea::kFlingSampleWindow seconds to the
// newest, over their time span plus the rest before lifting (now - newest) less one
// ScrollArea::kFlingFrame (the lift's own delivery delay). Fewer than two samples in the window,
// or no span: {}. Units per second, in the samples' frame. No allocation.
struct VelocityTracker {
    void reset() { size_ = 0; }
    void add(double t, Vec2 p) {
        samples_[(head_ + size_) % kCapacity] = {t, p};
        if (size_ < kCapacity) ++size_;
        else head_ = (head_ + 1) % kCapacity;
    }
    // As add, but a sample at the newest one's time replaces it: several pointers moving in one
    // frame (a pinch's two fingers) give one sample, their latest.
    void set(double t, Vec2 p) {
        if (size_ > 0 && at(size_ - 1).t == t) samples_[(head_ + size_ - 1) % kCapacity] = {t, p};
        else add(t, p);
    }
    Vec2 velocity(double now) const {
        std::size_t first = size_;
        for (std::size_t i = 0; i < size_; ++i)
            if (at(i).t >= now - ScrollArea::kFlingSampleWindow - 1e-9) {
                first = i;
                break;
            }
        if (size_ - first < 2) return {};
        const Sample& a = at(first);
        const Sample& z = at(size_ - 1);
        const double span = z.t - a.t + std::max(0.0, now - z.t - ScrollArea::kFlingFrame);
        if (!(span > 0)) return {};
        return {static_cast<float>((z.pos.x - a.pos.x) / span), static_cast<float>((z.pos.y - a.pos.y) / span)};
    }

private:
    // ScrollArea's fling kept 64 before it used this: as many, so a high input rate truncates
    // the sample window no sooner than it did.
    static constexpr std::size_t kCapacity = 64;
    struct Sample {
        double t;
        Vec2 pos;
    };
    const Sample& at(std::size_t i) const { return samples_[(head_ + i) % kCapacity]; }
    std::array<Sample, kCapacity> samples_{};
    std::size_t head_ = 0, size_ = 0;
};

}  // namespace wb::detail
