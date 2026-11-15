#pragma once

#include <cstdint>

namespace wb {

// A texture registered with the Context (and mirrored by the renderers). Its own header so that
// effects.hpp (CustomShader::textures) and draw.hpp (which embeds effect types in LayerFx) can
// both name it. `Invalid` (not `None`): X11 defines a `None` macro.
enum class TextureId : std::uint32_t { Invalid = 0 };

}  // namespace wb
