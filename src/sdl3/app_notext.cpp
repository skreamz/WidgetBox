#include "app_detail.hpp"

namespace wb::detail {

// Built without wb::text: the Context keeps its default font provider.
bool installDefaultText(Context&) { return false; }

// No FontSystem to add the face to.
std::optional<std::string> addThemeFont(Context&, const ThemeFontRef&, std::span<const std::byte>) {
  return "fonts need a loader";
}

}  // namespace wb::detail
