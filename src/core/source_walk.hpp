#pragma once
// Internal: the way theme() and layoutDirection() search, shared by every loop that follows it.
#include <cstdint>

#include "widgetbox/popup.hpp"
#include "widgetbox/widget.hpp"

namespace wb::detail {

/// Goes from a widget up to the top of its window. At a widget with a source (themeSource() for Theme,
/// directionSource() for Direction) it goes on from that one, else from the parent. The chain can
/// lead back to itself: a popup holds a dock, and its anchor is in one of that dock's floats. It then
/// ends as if that popup had no anchor: on from its parent, and by the parents alone from there.
class SourceWalk {
public:
    enum class By { Theme, Direction };

    SourceWalk(const Widget& from, By by) : at_(&from), by_(by) {}

    /// The widget the walk is at; null at the end.
    const Widget* at() const { return at_; }

    void next() {
        const Widget* source = left_ ? nullptr : sourceOf(*at_);
        if (!source) {
            at_ = at_->parent();
            return;
        }
        // Brent's way to find a loop, over the widgets with a source: one is kept to compare with, each
        // time for twice as long.
        if (at_ == mark_) {
            at_ = &wayOut(*at_);
            left_ = true;
            at_ = at_->parent();
            return;
        }
        if (++jumps_ == limit_) {
            mark_ = at_;
            limit_ *= 2;
        }
        at_ = source;
    }

private:
    const Widget* sourceOf(const Widget& w) const { return by_ == By::Theme ? w.themeSource() : w.directionSource(); }

    /// Where the loop through `in` is left, the same for every widget of the loop: at its oldest popup, or
    /// with none (docks in each other's floats) at the oldest widget with a source.
    const Widget& wayOut(const Widget& in) const {
        const Widget* best = &in;
        bool popup = dynamic_cast<const Popup*>(best) != nullptr;
        for (const Widget* w = sourceOf(in); w != &in;) {
            const Widget* source = sourceOf(*w);
            if (source) {
                const bool isPopup = dynamic_cast<const Popup*>(w) != nullptr;
                if (isPopup != popup ? isPopup : w->serial() < best->serial()) {
                    best = w;
                    popup = isPopup;
                }
            }
            w = source ? source : w->parent();
        }
        return *best;
    }

    const Widget* at_;
    const Widget* mark_ = nullptr;
    std::uint32_t jumps_ = 0, limit_ = 1;
    By by_;
    bool left_ = false;  ///< a loop was left: no source is followed any more
};

}  // namespace wb::detail
