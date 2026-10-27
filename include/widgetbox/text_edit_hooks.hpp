#pragma once
// The data hosts push into a TextEdit through its extension hooks (styled ranges so far).

#include <cstdint>
#include <optional>
#include <string>

#include "widgetbox/color.hpp"

namespace wb {

// A styled range of one line: the byte columns [begin, end) and a span class from
// TextEdit::spanClass (0 is "no class" and paints nothing).
struct TextSpan {
    std::uint32_t begin = 0, end = 0;
    std::uint16_t cls = 0;
    friend bool operator==(const TextSpan&, const TextSpan&) = default;
};

// A span class's look set in code (TextEdit::setSpanStyle), overriding the theme's
// TextSpan.<class> rule field by field: a set field wins, an unset one leaves the theme's.
struct TextSpanStyle {
    std::optional<Color> foreground{}, background{};
    // Weights by family name, as everywhere ("Inter SemiBold").
    std::optional<std::string> fontFamily{};
};

// A span layer (TextEdit::spanLayer).
using SpanLayerId = std::uint16_t;

}  // namespace wb
