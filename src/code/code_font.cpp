#include "widgetbox/code/code_font.hpp"

#include <cstddef>
#include <span>

#if WB_CODE_HAS_FONT
#include "widgetbox/text.hpp"

namespace wb::code::detail {
extern const unsigned char code_font_regular[];
extern const std::size_t code_font_regular_size;
}  // namespace wb::code::detail
#endif

namespace wb::code {

std::span<const std::byte> codeFontData() {
#if WB_CODE_HAS_FONT
    return {reinterpret_cast<const std::byte*>(detail::code_font_regular), detail::code_font_regular_size};
#else
    return {};
#endif
}

bool installCodeFont(Context& ctx) {
#if WB_CODE_HAS_FONT
    auto* fonts = dynamic_cast<text::FontSystem*>(&ctx.fonts());
    if (!fonts || fonts->hasFamily(kCodeFontFamily)) return false;
    return fonts->addFont(kCodeFontFamily, codeFontData()) >= 0;
#else
    (void)ctx;
    return false;
#endif
}

}  // namespace wb::code
