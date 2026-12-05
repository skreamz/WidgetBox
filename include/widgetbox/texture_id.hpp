#pragma once

#include <cstdint>

namespace wb {

/// @addtogroup app
/// @{

// Its own header so that effects.hpp (CustomShader::textures) and draw.hpp (which embeds effect
// types in LayerFx) can both name it.
/// A texture registered with the Context (and mirrored by the renderers). `Invalid` (not `None`):
/// X11 defines a `None` macro.
enum class TextureId : std::uint32_t { Invalid = 0 };

/// How a texture is sampled: Linear (bilinear) or Nearest (texel-sharp at integer scales; uneven
/// texel widths at fractional ones).
enum class TextureFilter : std::uint8_t { Linear, Nearest };

/// @}

}  // namespace wb
