// System settings on Linux and the platforms without a source yet: nothing is reported. Linux
// text size and reduced motion need the D-Bus settings portal (Layer 4f's runtime-loaded D-Bus).
#include "native_detail.hpp"

namespace wb::native::detail {

std::unique_ptr<Source> makeSettingsSource(std::shared_ptr<Shared>) { return std::make_unique<Source>(); }

}  // namespace wb::native::detail
