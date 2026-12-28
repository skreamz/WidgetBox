#include "system_fonts.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

#include "widgetbox/text.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__ANDROID__)
#include <fstream>
#elif defined(__linux__)
#include <dlfcn.h>

#include <cstdlib>
#endif

namespace wb::text {
namespace detail {
namespace {

#if defined(__linux__) && !defined(__ANDROID__)

// The part of fontconfig that is used, loaded when it is there: no header of it and no link to it.
struct Fontconfig {
    // Its names for a char32 and for the values of FcResult, FcMatchKind and FcBool.
    using Char32 = unsigned int;
    static constexpr int kMatch = 0, kNoMatch = 1, kMatchPattern = 0, kTrue = 1;

    void* (*initLoadConfigAndFonts)();
    void (*configDestroy)(void*);
    void* (*patternCreate)();
    void (*patternDestroy)(void*);
    int (*patternAddString)(void*, const char*, const unsigned char*);
    int (*patternAddInteger)(void*, const char*, int);
    int (*patternAddBool)(void*, const char*, int);
    int (*patternAddCharSet)(void*, const char*, const void*);
    int (*patternGetString)(const void*, const char*, int, unsigned char**);
    int (*patternGetInteger)(const void*, const char*, int, int*);
    void* (*charSetCreate)();
    void (*charSetDestroy)(void*);
    int (*charSetAddChar)(void*, Char32);
    int (*configSubstitute)(void*, void*, int);
    void (*configSetDefaultSubstitute)(void*, void*);  // null in older versions
    void* (*fontMatch)(void*, void*, int*);

    bool load() {
        // Never closed: it may keep things of its own.
        void* const lib = ::dlopen("libfontconfig.so.1", RTLD_NOW | RTLD_LOCAL);
        const auto find = [&](const char* name, auto& f) {
            void* const p = ::dlsym(lib, name);
            f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(p);
            return p != nullptr;
        };
        if (!lib) return false;
        find("FcConfigSetDefaultSubstitute", configSetDefaultSubstitute);
        return find("FcInitLoadConfigAndFonts", initLoadConfigAndFonts) &&
               find("FcConfigDestroy", configDestroy) && find("FcPatternCreate", patternCreate) &&
               find("FcPatternDestroy", patternDestroy) && find("FcPatternAddString", patternAddString) &&
               find("FcPatternAddInteger", patternAddInteger) && find("FcPatternAddBool", patternAddBool) &&
               find("FcPatternAddCharSet", patternAddCharSet) &&
               find("FcPatternGetString", patternGetString) && find("FcPatternGetInteger", patternGetInteger) &&
               find("FcCharSetCreate", charSetCreate) && find("FcCharSetDestroy", charSetDestroy) &&
               find("FcCharSetAddChar", charSetAddChar) && find("FcConfigSubstitute", configSubstitute) &&
               find("FcFontMatch", fontMatch);
    }

    // The defaults of a match. FcDefaultSubstitute would load the global configuration for them, so in a
    // version without the call that takes one, what chooses between the faces of a font is set here.
    void setDefaults(void* config, void* pattern) const {
        if (configSetDefaultSubstitute) return configSetDefaultSubstitute(config, pattern);
        const auto add = [&](const char* name, int value) {
            int there = 0;
            if (patternGetInteger(pattern, name, 0, &there) == kNoMatch) patternAddInteger(pattern, name, value);
        };
        add("weight", 80);  // FC_WEIGHT_NORMAL
        add("slant", 0);    // FC_SLANT_ROMAN
        add("width", 100);  // FC_WIDTH_NORMAL
    }
};

// Fontconfig's choice of a colour font with U+1F600 for the family "emoji". It may still be another font.
void askFontconfig(std::vector<FontPlace>& out) {
    Fontconfig fc{};
    if (!fc.load()) return;
    // A configuration of our own, given to every call that takes one. The global one is the app's: a call that
    // has to do without would load it, before the app has set it up.
    void* const config = fc.initLoadConfigAndFonts();
    if (!config) return;
    void* const wanted = fc.patternCreate();
    void* const chars = fc.charSetCreate();
    if (wanted && chars) {
        fc.charSetAddChar(chars, 0x1F600);
        fc.patternAddString(wanted, "family", reinterpret_cast<const unsigned char*>("emoji"));
        fc.patternAddCharSet(wanted, "charset", chars);
        fc.patternAddBool(wanted, "color", Fontconfig::kTrue);
        fc.configSubstitute(config, wanted, Fontconfig::kMatchPattern);
        fc.setDefaults(config, wanted);
        int result = 0;
        if (void* const font = fc.fontMatch(config, wanted, &result)) {
            unsigned char* file = nullptr;
            int index = 0;
            if (fc.patternGetString(font, "file", 0, &file) == Fontconfig::kMatch && file) {
                if (fc.patternGetInteger(font, "index", 0, &index) != Fontconfig::kMatch) index = 0;
                // The upper bits are an instance of a variable font.
                out.push_back({reinterpret_cast<const char*>(file), index & 0xFFFF});
            }
            fc.patternDestroy(font);
        }
    }
    if (chars) fc.charSetDestroy(chars);
    if (wanted) fc.patternDestroy(wanted);
    fc.configDestroy(config);
}

#endif

}  // namespace

std::vector<FontPlace> filesNamed(const std::filesystem::path& folder, std::string_view start, std::string_view end) {
    std::vector<FontPlace> out;
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder, error), last; !error && it != last; it.increment(error)) {
        const std::u8string name = it->path().filename().u8string();
        const std::string_view n(reinterpret_cast<const char*>(name.data()), name.size());
        if (n.size() >= start.size() + end.size() && n.starts_with(start) && n.ends_with(end))
            out.push_back({it->path()});
    }
    std::ranges::sort(out, {}, &FontPlace::file);
    return out;
}

std::vector<std::string> emojiFontsNamed(std::string_view fontsXml) {
    std::vector<std::string> out;
    constexpr std::string_view kEmoji = "lang=\"und-Zsye\"", kFamilyEnd = "</family>", kFont = "<font";
    constexpr std::string_view kBlanks = " \t\r\n";
    for (std::size_t at = 0; (at = fontsXml.find(kEmoji, at)) != std::string_view::npos;) {
        const std::size_t end = fontsXml.find(kFamilyEnd, at);
        if (end == std::string_view::npos) break;
        const std::string_view family = fontsXml.substr(at, end - at);
        at = end;
        for (std::size_t i = 0; (i = family.find(kFont, i)) != std::string_view::npos;) {
            // The name is the text up to the next tag.
            const std::size_t begin = family.find('>', i);
            if (begin == std::string_view::npos) break;
            i = std::min(family.find('<', begin), family.size());
            std::string_view name = family.substr(begin + 1, i - begin - 1);
            name.remove_prefix(std::min(name.find_first_not_of(kBlanks), name.size()));
            name = name.substr(0, name.find_last_not_of(kBlanks) + 1);
            if (!name.empty() && name.find_first_of("/\\") == std::string_view::npos) out.emplace_back(name);
        }
    }
    return out;
}

std::vector<FontPlace> systemEmojiPlaces() {
    std::vector<FontPlace> out;
#if defined(_WIN32)
    // The system's folder even in a session of a terminal server, which has a Windows folder per user.
    std::wstring folder(MAX_PATH, L'\0');
    UINT n = GetSystemWindowsDirectoryW(folder.data(), static_cast<UINT>(folder.size()));
    if (n > folder.size()) {
        folder.resize(n);
        n = GetSystemWindowsDirectoryW(folder.data(), n);
    }
    if (n == 0 || n > folder.size()) return out;
    folder.resize(n);
    out.push_back({std::filesystem::path(folder) / L"Fonts" / L"seguiemj.ttf"});
#elif defined(__APPLE__)
    out.push_back({"/System/Library/Fonts/Apple Color Emoji.ttc"});
    const std::vector<FontPlace> phone = filesNamed("/System/Library/Fonts/Core", "AppleColorEmoji", ".ttc");
    out.insert(out.end(), phone.begin(), phone.end());
#elif defined(__ANDROID__)
    const std::filesystem::path folder("/system/fonts");
    out.push_back({folder / "NotoColorEmoji.ttf"});
    // Makers of phones have fonts of their own under other names.
    std::ifstream in("/system/etc/fonts.xml", std::ios::binary);
    std::string xml(std::size_t{1} << 20, '\0');
    in.read(xml.data(), static_cast<std::streamsize>(xml.size()));
    xml.resize(static_cast<std::size_t>(in.gcount()));
    for (const std::string& name : emojiFontsNamed(xml)) out.push_back({folder / name});
#elif defined(__linux__)
    askFontconfig(out);
    std::vector<std::filesystem::path> folders;
    if (const char* const data = std::getenv("XDG_DATA_HOME"); data && *data)
        folders.push_back(std::filesystem::path(data) / "fonts");
    if (const char* const home = std::getenv("HOME"); home && *home) {
        folders.push_back(std::filesystem::path(home) / ".local/share/fonts");
        folders.push_back(std::filesystem::path(home) / ".fonts");
    }
    for (const char* folder : {"/usr/local/share/fonts", "/usr/share/fonts", "/usr/share/fonts/noto",
                               "/usr/share/fonts/noto-emoji", "/usr/share/fonts/truetype",
                               "/usr/share/fonts/truetype/noto",
                               "/usr/share/fonts/google-noto-emoji", "/usr/share/fonts/google-noto-color-emoji-fonts"})
        folders.emplace_back(folder);
    for (const std::filesystem::path& folder : folders)
        for (const char* name : {"NotoColorEmoji.ttf", "Noto-COLRv1.ttf"}) out.push_back({folder / name});
#endif
    return out;
}

}  // namespace detail

bool addSystemEmoji(FontSystem& fonts) { return detail::SystemFonts::addEmoji(fonts, &detail::systemEmojiPlaces); }

}  // namespace wb::text
