#pragma once
// Which form of a month's name a text takes (internal, not installed).
#include <string>

#include "widgetbox/date_time.hpp"

namespace wb::detail {

// The full name of month 1 to 12: with `inDate`, as it stands beside a day.
const std::string& monthName(const DateNames& n, int month, bool inDate);

}  // namespace wb::detail
