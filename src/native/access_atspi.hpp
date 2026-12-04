// The Linux AT-SPI bridge's test hooks (access_atspi.cpp; makeAtspiAccessOut is in
// access_source.hpp). Internal; Linux only (not Android). No D-Bus header.
#pragma once

#include <string>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/native.hpp>

namespace wb::native::detail {

// The bridge's unique name on the a11y bus, empty until registered (any thread).
std::string atspiBusNameForTesting(Platform& p);
// The object path of a node, or "" (host thread, after a flush).
std::string atspiPathForTesting(Platform& p, WindowId w, AccessNodeId id);

}  // namespace wb::native::detail
