#pragma once
#include <cstddef>
#include <fstream>
#include <iterator>
#include <vector>

namespace wb::test {
inline std::vector<std::byte> readFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<std::byte> out;
    std::istreambuf_iterator<char> it(in), end;
    for (; it != end; ++it) out.push_back(static_cast<std::byte>(*it));
    return out;
}
// Noto Sans Hebrew Regular, test-only fallback font.
inline std::vector<std::byte> hebrewFont() { return readFile(WB_TEST_HEBREW_FONT); }
}  // namespace wb::test
