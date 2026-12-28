#pragma once
// Reads Unicode's test files (tests/CMakeLists.txt fetches them) and gathers what fails.
#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

#include <doctest/doctest.h>

#include <widgetbox/detail/unicode_text.hpp>

namespace wb::test {

inline void appendUtf8(std::string& s, char32_t cp) {
    auto put = [&](char32_t byte) { s += static_cast<char>(static_cast<unsigned char>(byte)); };
    if (cp < 0x80) return put(cp);
    if (cp < 0x800) {
        put(0xC0 | cp >> 6);
    } else {
        if (cp < 0x10000) {
            put(0xE0 | cp >> 12);
        } else {
            put(0xF0 | cp >> 18);
            put(0x80 | (cp >> 12 & 0x3F));
        }
        put(0x80 | (cp >> 6 & 0x3F));
    }
    put(0x80 | (cp & 0x3F));
}

inline std::string utf8(std::u32string_view s) {
    std::string out;
    for (const char32_t cp : s) appendUtf8(out, cp);
    return out;
}

// Takes the next word off the front of `s`, blanks around it dropped. Empty when none is left.
inline std::string_view nextWord(std::string_view& s) {
    const std::size_t begin = s.find_first_not_of(" \t\r");
    if (begin == std::string_view::npos) return s = {};
    const std::size_t end = std::min(s.find_first_of(" \t\r", begin), s.size());
    const std::string_view word = s.substr(begin, end - begin);
    s.remove_prefix(end);
    return word;
}

inline std::uint32_t number(std::string_view word, int radix) {
    std::uint32_t value = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value, radix);
    CHECK((error == std::errc{} && end == word.data() + word.size()));
    return value;
}

// Calls test(line) for each line of `path` up to any '#', without blank lines. The test returns what is
// wrong, or nothing. Fails with the first ten, and when there were fewer than `atLeast` lines.
template <class Test>
void forEachTestLine(const char* path, std::size_t atLeast, Test test) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), path);
    std::size_t lines = 0, failed = 0, at = 0;
    std::string first;
    for (std::string line; std::getline(in, line);) {
        ++at;
        const std::string_view data = std::string_view(line).substr(0, line.find('#'));
        if (data.find_first_not_of(" \t\r") == std::string_view::npos) continue;
        ++lines;
        const std::string wrong = test(data);
        if (wrong.empty()) continue;
        if (++failed <= 10) first += "\nline " + std::to_string(at) + ": " + line + "\n  " + wrong;
    }
    CHECK_MESSAGE(failed == 0, failed << " of " << lines << " lines fail:" << first);
    CHECK(lines >= atLeast);
}

}  // namespace wb::test
