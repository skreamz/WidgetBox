#include <cstddef>
#include <span>

#include "widgetbox/text.hpp"

namespace wb::text::detail {
extern const unsigned char inter_regular[];
extern const std::size_t inter_regular_size;
extern const unsigned char inter_semibold[];
extern const std::size_t inter_semibold_size;
}  // namespace wb::text::detail

namespace wb::text {
std::span<const std::byte> interRegular() {
    return {reinterpret_cast<const std::byte*>(detail::inter_regular), detail::inter_regular_size};
}
std::span<const std::byte> interSemiBold() {
    return {reinterpret_cast<const std::byte*>(detail::inter_semibold), detail::inter_semibold_size};
}
}  // namespace wb::text
