#pragma once
// The displayed size of a texture name's binding (context.hpp, "Texture names").
#include "widgetbox/context.hpp"

namespace wb::detail {

// In layout units: the region (the whole texture when it is empty) over the density, and nothing
// for an unbound name. `ref` is a sanitised binding.
inline Size textureShownSize(const TextureRef* ref) {
    if (!ref) return {};
    const Size s = ref->region.empty() ? ref->textureSize : Size{ref->region.w, ref->region.h};
    return {s.w / ref->density, s.h / ref->density};
}

}  // namespace wb::detail
