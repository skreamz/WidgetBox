#pragma once
/// @file
/// widgetbox::code's monospace font: JetBrains Mono Regular 2.304 (SIL OFL 1.1, see
/// third_party/jetbrains-mono/OFL.txt), embedded when widgetbox::text is built
/// (WB_CODE_HAS_FONT). The built-in themes give TextEdit.code and Label.code-hover-code this
/// family; CodeEditor registers it automatically.

#include <cstddef>
#include <span>
#include <string_view>

#include "widgetbox/context.hpp"

namespace wb::code {

/// @addtogroup editor
/// @{

/// The family name the face is registered under (and the themes' rules name).
inline constexpr std::string_view kCodeFontFamily = "JetBrains Mono";

/// The embedded font file; empty when the module was built without widgetbox::text.
std::span<const std::byte> codeFontData();

/// Registers the embedded face as kCodeFontFamily when ctx.fonts() is a wb::text::FontSystem
/// without that family yet (the fonts' generation bump lays the windows out again). Returns
/// whether it registered it now: false when the family is already there, when the provider is
/// another one (a test font, a host's), or without the font.
bool installCodeFont(Context& ctx);

/// @}

}  // namespace wb::code
