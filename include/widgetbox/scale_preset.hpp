#pragma once

#include <string>

#include "widgetbox/geometry.hpp"

namespace wb {

/// @addtogroup game
/// @{

/// A device-class scaling preset. Context::setScalePreset applies one; the default
/// is presets::desktop(), the identity.
/// - scale multiplies the host's setUserScale value (Context::userScale() is the product).
/// - fontScale multiplies the fontSize of every resolved widget and part style (Widget::style(),
///   partStyle(); ItemView rows are such widgets) and the font ItemView sizes its rows by.
///   Direct theme lookups such as TextEdit's span and decoration styles keep the theme's size.
/// - minTargetSize, in layout units, is the least size on both axes of a focusable() widget,
///   and the least height of an ItemView row and a TabBar tab. 0 turns it off.
/// - overscan is the fraction of each window dimension reserved on every edge.
/// - safeMargin, in layout units, is added to every edge on top of the safe inset or overscan.
struct ScalePreset {
    std::string name;
    float scale = 1;
    float fontScale = 1;
    float minTargetSize = 0;
    float overscan = 0;
    Insets safeMargin{};
};

/// p with its values made valid: a non-finite value becomes its default; scale is clamped to
/// [0.25, 8], fontScale to [0.5, 4], minTargetSize to [0, 256] and overscan to [0, 0.2];
/// negative margins become 0. The name is kept.
ScalePreset sanitizedPreset(ScalePreset p);

namespace presets {
ScalePreset desktop();   ///< scale 1, fontScale 1, no minimum, no overscan, no margin
ScalePreset tv();        ///< 1.5, 1.25, 48, overscan 0.05, no margin
ScalePreset handheld();  ///< 1.25, 1.1, 40, no overscan, margin 8
ScalePreset phone();     ///< 1, 1, 48, no overscan, margin 8
}  // namespace presets

/// @}

}  // namespace wb
