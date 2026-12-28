#pragma once
// Private: where the system keeps its emoji font.
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wb::text {

class FontSystem;

namespace detail {

struct FontPlace {
    std::filesystem::path file;
    int faceIndex = 0;  // in a collection
};

// Where this system's emoji font may be, the best place first. Reads what the system has to tell it: the
// names in a folder, Android's list of fonts, or fontconfig.
std::vector<FontPlace> systemEmojiPlaces();

// The files that Android's fonts.xml names for emoji (lang="und-Zsye"), in its order. Only plain file names.
std::vector<std::string> emojiFontsNamed(std::string_view fontsXml);

// The files of `folder` whose names start and end so, by name. None when it cannot be read.
std::vector<FontPlace> filesNamed(const std::filesystem::path& folder, std::string_view start, std::string_view end);

struct SystemFonts {
    // Adds the first of `places` whose face draws U+1F600 in colour as a fallback font. True when there is
    // one, or when an earlier call added one.
    static bool addEmoji(FontSystem& fonts, std::span<const FontPlace> places);
};

}  // namespace detail
}  // namespace wb::text
