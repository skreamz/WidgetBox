#pragma once

/// @file
/// How numbers and dates are written where the user lives: Region.
#include <string>

namespace wb {

/// @addtogroup languages
/// @{

/// How the built-in widgets write numbers and dates; given to Context::setRegion. A widget's own
/// setter wins over it. The defaults are the library's formats without a region.
///
/// setRegion keeps the default of a field whose value can't be used, as each field says.
struct Region {
    /// Between the whole part and the decimals: one punctuation character (one code point, of any
    /// length in UTF-8) such as ".", ",", an apostrophe or the Arabic U+066B. Not one that a typed
    /// sum uses in another way: a digit, a letter, + - * / ( or ), and no control character or
    /// white space but U+00A0, U+202F and U+2009.
    std::string decimalSeparator = ".";
    /// Between groups of three digits, with the same rule, or a plain space: "," or "." or
    /// U+202F.
    /// When it ends up equal to decimalSeparator, it becomes "." (or "," when decimalSeparator is
    /// "."), so an app that only sets a decimal comma gets "1.234,5".
    std::string groupSeparator = ",";
    /// The first day of the week, 0 (Monday) to 6 (Sunday), as Calendar::setFirstWeekday.
    int firstWeekday = 0;
    /// A Date::format pattern that Date::parse can read back: it has the year, the month and the
    /// day once each, and no field runs into the next ("DMYYYY" does). Month names are those of
    /// dateNames() when setRegion is called.
    std::string dateFormat = "YYYY-MM-DD";

    /// Equal in every field.
    bool operator==(const Region&) const = default;
};

/// @}

}  // namespace wb
