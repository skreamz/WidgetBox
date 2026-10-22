#include "app_detail.hpp"

namespace wb::detail {

// Built without wb::text: the Context keeps its default font provider.
bool installDefaultText(Context&) { return false; }

}  // namespace wb::detail
