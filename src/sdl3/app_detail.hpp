#pragma once

namespace wb {
class Context;
}

namespace wb::detail {

// Installs wb::text as ctx's font provider when it is built (app_text.cpp); otherwise a no-op
// (app_notext.cpp). Returns whether it installed one.
bool installDefaultText(Context& ctx);

}  // namespace wb::detail
