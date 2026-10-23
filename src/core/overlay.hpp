#pragma once
// Internal: the per-window overlay layer (popup.cpp).
#include <memory>

#include "widgetbox/widget.hpp"

namespace wb::detail {

std::unique_ptr<Widget> makeOverlay();

}  // namespace wb::detail
