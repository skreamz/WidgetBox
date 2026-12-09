#pragma once

#include <cstdint>

namespace wb {

/// @addtogroup widgets
/// @{

/// A widget's interaction state bits (Widget::state()). Masks of them are std::uint8_t:
/// combine flags with | (WidgetState::Hovered | WidgetState::Pressed), test one with &
/// ((state() & WidgetState::Checked) != 0). Normal is the empty mask.
enum class WidgetState : std::uint8_t {
    Normal = 0, Hovered = 1, Pressed = 2, Focused = 4, Disabled = 8, Checked = 16
};

/// A mask of WidgetState bits where the API takes one (Selector::states, Theme::resolve,
/// Widget::setSkin): converts implicitly from one WidgetState, from a std::uint8_t mask (an integer
/// is truncated to its low 8 bits first, so WidgetState::Hovered | 256 is Hovered) and back to the
/// std::uint8_t mask, so `WidgetState::Hovered`, `WidgetState::Hovered | WidgetState::Pressed` and
/// a stored mask all pass.
class WidgetStates {
public:
    constexpr WidgetStates() = default;
    /// The mask with one flag (Normal: the empty mask).
    constexpr WidgetStates(WidgetState s) : bits_(static_cast<std::uint8_t>(s)) {}
    /// The mask with these bits.
    constexpr WidgetStates(std::uint8_t bits) : bits_(bits) {}
    /// The mask.
    constexpr operator std::uint8_t() const { return bits_; }
    /// The mask, for where a conversion is not applied (std::popcount, a template argument).
    constexpr std::uint8_t bits() const { return bits_; }

private:
    std::uint8_t bits_ = 0;
};

/// Whether a mask is exactly this one flag (Normal: no bits).
constexpr bool operator==(WidgetStates mask, WidgetState flag) {
    return mask.bits() == static_cast<std::uint8_t>(flag);
}

/// Combining flags yields a std::uint8_t mask, never a narrowing int.
constexpr std::uint8_t operator|(WidgetState a, WidgetState b) {
    return static_cast<std::uint8_t>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
}
/// A mask (or an integer, truncated to 8 bits) with a flag added.
constexpr std::uint8_t operator|(WidgetStates a, WidgetState b) {
    return static_cast<std::uint8_t>(a.bits() | static_cast<std::uint8_t>(b));
}
/// A flag added to a mask (or an integer, truncated to 8 bits).
constexpr std::uint8_t operator|(WidgetState a, WidgetStates b) {
    return static_cast<std::uint8_t>(static_cast<std::uint8_t>(a) | b.bits());
}
/// Adds a flag to a stored mask.
constexpr std::uint8_t& operator|=(std::uint8_t& mask, WidgetState flag) {
    mask = static_cast<std::uint8_t>(mask | static_cast<std::uint8_t>(flag));
    return mask;
}
/// Both flags' common bits (0 unless they are the same flag).
constexpr std::uint8_t operator&(WidgetState a, WidgetState b) {
    return static_cast<std::uint8_t>(static_cast<std::uint8_t>(a) & static_cast<std::uint8_t>(b));
}
/// The flag's bit of a mask: nonzero when the mask has it.
constexpr std::uint8_t operator&(WidgetStates mask, WidgetState flag) {
    return static_cast<std::uint8_t>(mask.bits() & static_cast<std::uint8_t>(flag));
}
/// The flag's bit of a mask: nonzero when the mask has it.
constexpr std::uint8_t operator&(WidgetState flag, WidgetStates mask) {
    return static_cast<std::uint8_t>(mask.bits() & static_cast<std::uint8_t>(flag));
}
/// Every bit but the flag's, to clear it from a mask (mask & ~WidgetState::Hovered).
constexpr std::uint8_t operator~(WidgetState flag) {
    return static_cast<std::uint8_t>(~static_cast<std::uint8_t>(flag));
}

/// @}

}  // namespace wb
