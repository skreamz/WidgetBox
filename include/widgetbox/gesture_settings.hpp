#pragma once

#include <cstdint>

namespace wb {

/// How a scroll container behaves at the end of its content under a touch pan.
/// Platform: in a Style, read GestureSettings::overscroll; in the settings themselves, Off.
enum class Overscroll : std::uint8_t { Platform, Off, Bounce, Stretch };

/// The feedback a HapticsBackend is asked to perform.
enum class HapticFeedback : std::uint8_t { Selection, Light, Medium, Heavy };

/// How a touch text selection draws its two end handles. Teardrop: a drop under each end, the
/// Android look. Lollipop: a stem with a knob, the iOS look.
enum class SelectionHandles : std::uint8_t { Teardrop, Lollipop };

/// Context-level gesture tuning (Context::gestureSettings). The defaults equal the Layer 3
/// constants (kLongPressSeconds, ScrollArea::kTouchSlop, Window::kDoubleClickTouchSlop), so a bare
/// Context behaves as before. A platform's defaults come from PlatformBackend::gestureDefaults().
struct GestureSettings {
    double longPressSeconds = 0.5;
    double doubleTapSeconds = 0.3;
    float touchSlop = 8;
    float doubleTapSlop = 16;
    Overscroll overscroll = Overscroll::Off;
    bool haptics = true;
    SelectionHandles selectionHandles = SelectionHandles::Teardrop;

    friend bool operator==(const GestureSettings&, const GestureSettings&) = default;
};

}  // namespace wb
