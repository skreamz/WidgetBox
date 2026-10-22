#include <widgetbox/context.hpp>
#include <widgetbox/text.hpp>

#include "app_detail.hpp"

namespace wb::detail {

bool installDefaultText(Context& ctx) {
  wb::text::install(ctx);
  return true;
}

}  // namespace wb::detail
