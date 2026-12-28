#pragma once
// Steps through UTF-8 that may be invalid, shared by the Unicode rules (not installed).
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "widgetbox/detail/text_layout.hpp"

namespace wb::detail {

// Code points read by the Unicode rules on this thread. Tests read it, to show that hostile text costs
// linear work.
std::uint64_t& unicodeSteps();

// Adds what a call counted when the call ends.
struct StepCount {
    std::uint64_t n = 0;
    StepCount() = default;
    StepCount(const StepCount&) = delete;
    StepCount& operator=(const StepCount&) = delete;
    ~StepCount() { unicodeSteps() += n; }
};

inline bool isContinuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

// `at` when decodeUtf8, stepping from the start of `s`, stops there; else the end of the code point
// that holds `at`. A valid sequence holds no lead byte but its first, so three bytes back decide it.
inline std::size_t nextCodePointStart(std::string_view s, std::size_t at) {
    if (at >= s.size() || !isContinuation(s[at])) return at;
    for (std::size_t back = 1; back <= 3 && back <= at; ++back) {
        if (isContinuation(s[at - back])) continue;
        std::size_t end = at - back;
        decodeUtf8(s, end);
        return end > at ? end : at;
    }
    return at;
}

// The start of the code point that ends at `at`, a code point's start or the end of `s`, above 0.
inline std::size_t previousCodePointStart(std::string_view s, std::size_t at) {
    for (std::size_t back = 1; back <= 4 && back <= at; ++back) {
        if (isContinuation(s[at - back])) continue;
        std::size_t end = at - back;
        decodeUtf8(s, end);
        return end == at ? at - back : at - 1;
    }
    return at - 1;
}

// graphemeBoundary for `at`, a code point's start inside the text, as far as the code points beside it
// tell: 1 for a boundary, 0 for none, -1 when what comes before them decides.
int boundaryByNeighbours(std::string_view text, std::size_t at);

}  // namespace wb::detail
