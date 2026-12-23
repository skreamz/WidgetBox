#pragma once

#include <cstdint>

namespace wb {

/// @addtogroup widgets
/// @{

/// One of a widget's interaction state flags (Widget::state()). Flags combine into a WidgetStates
/// mask: WidgetState::Hovered | WidgetState::Pressed. Normal is no flag (the empty mask).
/// ReadOnly is set by a read-only TextField or TextEdit (theme files: `:readonly`). Invalid is
/// set by a widget holding a value it cannot accept (Widget::setInvalidReason: a TextField's
/// text, a DateField's unparsable date, a PropertyGrid editor's refused edit), and by a DateField
/// around its text field (theme files: `:invalid`).
enum class WidgetState : std::uint8_t {
    Normal = 0, Hovered = 1, Pressed = 2, Focused = 4, Disabled = 8, Checked = 16, ReadOnly = 32,
    Invalid = 64
};

/// A set of WidgetState flags: what Widget::state() returns and what Selector::states,
/// Theme::resolve, Widget::setSkin and the other state parameters take. One WidgetState converts
/// to it implicitly, so a single flag passes where a mask is taken; an integer converts only
/// explicitly (WidgetStates{bits}, keeping the defined bits), and back with bits().
/// Combine with |, &, ^ and ~ (~ keeps only the defined flags); test with has() or any().
class WidgetStates {
public:
    /// Every defined flag.
    static constexpr std::uint8_t kAllBits = 0x7F;

    /// The empty mask (Normal).
    constexpr WidgetStates() = default;
    /// The mask with one flag (Normal: the empty mask).
    constexpr WidgetStates(WidgetState s) : bits_(static_cast<std::uint8_t>(s)) {}
    /// The mask with these bits; bits that name no flag are dropped.
    constexpr explicit WidgetStates(std::uint8_t bits) : bits_(static_cast<std::uint8_t>(bits & kAllBits)) {}
    /// The mask's bits (a WidgetState value per flag).
    constexpr explicit operator std::uint8_t() const { return bits_; }
    /// The mask's bits (a WidgetState value per flag).
    constexpr std::uint8_t bits() const { return bits_; }

    /// Whether the mask has the flag (always true for Normal).
    constexpr bool has(WidgetState s) const {
        const auto b = static_cast<std::uint8_t>(s);
        return (bits_ & b) == b;
    }
    /// Whether the mask has every flag of `other`.
    constexpr bool hasAll(WidgetStates other) const { return (bits_ & other.bits_) == other.bits_; }
    /// Whether any flag is set.
    constexpr bool any() const { return bits_ != 0; }

    /// Adds the flags of `o`.
    constexpr WidgetStates& operator|=(WidgetStates o) { bits_ = static_cast<std::uint8_t>(bits_ | o.bits_); return *this; }
    /// Keeps only the flags also in `o`.
    constexpr WidgetStates& operator&=(WidgetStates o) { bits_ = static_cast<std::uint8_t>(bits_ & o.bits_); return *this; }
    /// Toggles the flags of `o`.
    constexpr WidgetStates& operator^=(WidgetStates o) { bits_ = static_cast<std::uint8_t>(bits_ ^ o.bits_); return *this; }

    /// Equal when the same flags are set.
    constexpr bool operator==(const WidgetStates&) const = default;

private:
    std::uint8_t bits_ = 0;
};

/// The flags of either.
constexpr WidgetStates operator|(WidgetStates a, WidgetStates b) { return a |= b; }
/// The flags of both.
constexpr WidgetStates operator&(WidgetStates a, WidgetStates b) { return a &= b; }
/// The flags of exactly one.
constexpr WidgetStates operator^(WidgetStates a, WidgetStates b) { return a ^= b; }
/// Every defined flag not in `a`.
constexpr WidgetStates operator~(WidgetStates a) {
    return WidgetStates{static_cast<std::uint8_t>(~a.bits() & WidgetStates::kAllBits)};
}
/// The flags of either (WidgetState operands, which do not convert implicitly by themselves).
constexpr WidgetStates operator|(WidgetState a, WidgetState b) { return WidgetStates{a} | b; }
/// The flags of both (WidgetState operands).
constexpr WidgetStates operator&(WidgetState a, WidgetState b) { return WidgetStates{a} & b; }
/// Every defined flag but this one.
constexpr WidgetStates operator~(WidgetState a) { return ~WidgetStates{a}; }

/// @}

}  // namespace wb
