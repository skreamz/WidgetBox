#pragma once
// widgetbox::text: real text (FreeType + HarfBuzz) as an opt-in add-on to widgetbox::core.
#include <cstddef>
#include <span>

namespace wb::text {
// The embedded Inter 4.1 faces (SIL OFL 1.1, see third_party/inter/OFL.txt).
std::span<const std::byte> interRegular();
std::span<const std::byte> interSemiBold();
}  // namespace wb::text
