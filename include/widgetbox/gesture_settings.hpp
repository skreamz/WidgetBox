#pragma once

#include <cstdint>

namespace wb {

// How a scroll container behaves at the end of its content under a touch pan.
// Platform: in a Style, read GestureSettings::overscroll; in the settings themselves, Off.
enum class Overscroll : std::uint8_t { Platform, Off, Bounce, Stretch };

// The feedback a HapticsBackend is asked to perform.
enum class HapticFeedback : std::uint8_t { Selection, Light, Medium, Heavy };

// Context-level gesture tuning (Context::gestureSettings). The defaults equal the Layer 3
// constants (kLongPressSeconds, ScrollArea::kTouchSlop, Window::kDoubleClickTouchSlop), so a bare
// Context behaves as before. A platform's defaults come from PlatformBackend::gestureDefaults().
struct GestureSettings {
    double longPressSeconds = 0.5;
    double doubleTapSeconds = 0.3;
    float touchSlop = 8;
    float doubleTapSlop = 16;
    Overscroll overscroll = Overscroll::Off;
    bool haptics = true;

    friend bool operator==(const GestureSettings&, const GestureSettings&) = default;
};

}  // namespace wb
