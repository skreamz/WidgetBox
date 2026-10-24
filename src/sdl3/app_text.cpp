#include <widgetbox/context.hpp>
#include <widgetbox/text.hpp>

#include "app_detail.hpp"

namespace wb::detail {

bool installDefaultText(Context& ctx) {
  wb::text::install(ctx);
  return true;
}

std::optional<std::string> addThemeFont(Context& ctx, const ThemeFontRef& font, std::span<const std::byte> data) {
  auto* fonts = dynamic_cast<text::FontSystem*>(&ctx.fonts());
  if (!fonts) return "fonts need a loader: '" + font.path + "' is not loaded";
  if (fonts->addFont(font.family, data) < 0) return "the font file '" + font.path + "' was rejected";
  return std::nullopt;
}

}  // namespace wb::detail
