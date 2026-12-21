#pragma once

#include <functional>
#include <string_view>

namespace wb {

/// @addtogroup widgets
/// @{

/// Ready-made checks for TextField and TextEdit input (setInputFilter and setValidator). A filter
/// sees each code point an edit would insert and keeps it when it returns true; the ASCII ones
/// below accept no other script. Each factory returns a new, independent function.
struct InputFilter {
    /// ASCII digits 0-9.
    static std::function<bool(char32_t)> digits();
    /// ASCII digits, '.', ',' and '-'. It checks characters only: pair it with
    /// decimalValidator(), which allows one separator and a leading minus.
    static std::function<bool(char32_t)> decimal();
    /// ASCII letters and digits.
    static std::function<bool(char32_t)> alphanumeric();
    /// Hexadecimal digits: 0-9, a-f and A-F.
    static std::function<bool(char32_t)> hex();
    /// Everything but Unicode white space (space, tab, line breaks, U+00A0, U+3000 and the rest).
    static std::function<bool(char32_t)> noWhitespace();
    /// A validator for decimal(): an optional leading '-', then digits with at most one '.' or
    /// ','. The partial texts typing passes through ("", "-", "1.", ".5") are accepted.
    static std::function<bool(std::string_view)> decimalValidator();
};

/// @}

}  // namespace wb
