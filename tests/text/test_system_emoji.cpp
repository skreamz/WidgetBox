// Fonts from files, and the search for the system's emoji font. Everything is read from a folder that the
// test makes, never from the machine's fonts.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if defined(__linux__) && !defined(__ANDROID__)
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

// A sanitizer needs far more address space than the case with little memory allows, and ends the process
// where an allocation fails instead of throwing.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define WB_TEST_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define WB_TEST_SANITIZED 1
#endif
#endif

#include "color_fonts.hpp"
#include "system_fonts.hpp"
#include "text_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using namespace wb::test;
namespace files = std::filesystem;
using wb::text::detail::FontPlace;
using wb::text::detail::SystemFonts;

constexpr std::string_view kGrin = "\xF0\x9F\x98\x80";

// A folder of this process alone, gone at the end.
struct Folder {
    files::path path;
    Folder() : path(files::temp_directory_path() / ("wb-fonts-" + std::to_string(std::random_device{}()))) {
        files::create_directories(path);
    }
    ~Folder() {
        std::error_code ignored;
        files::remove_all(path, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
    files::path write(const files::path& name, std::span<const std::byte> data) const {
        const files::path file = path / name;
        files::create_directories(file.parent_path());
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        REQUIRE(out.good());
        return file;
    }
};

struct System {
    RecordingRenderer r;
    wb::Context ctx;
    std::unique_ptr<wb::text::FontSystem> fs;
    explicit System(bool inter = false) {
        ctx.setRenderer(&r);
        fs = std::make_unique<wb::text::FontSystem>(ctx, wb::text::FontSystemOptions{.pageSize = 512, .embeddedInter = inter});
    }
    // The face and the glyph of `text`, which is one glyph.
    std::pair<int, std::uint32_t> glyph(std::string_view text, std::string_view family = "F") {
        const auto line = fs->shapeLine(text, family, 32, 1);
        REQUIRE(line.size() == 1);
        return {line[0].face, line[0].glyph};
    }
};
using Glyph = std::pair<int, std::uint32_t>;

bool addFrom(wb::text::FontSystem& fs, std::vector<FontPlace> places) {
    return SystemFonts::addEmoji(fs, [&] { return places; });
}

}  // namespace

TEST_CASE("font files") {
    const Folder folder;
    const auto plain = colorFont(kPlainEmoji), emoji = colorFont(kEmoji);
    System s;
    SUBCASE("what is no font is refused") {
        const files::path empty = folder.write("empty.ttf", {});
        const files::path text = folder.write("text.ttf", std::vector<std::byte>(5000, std::byte{'x'}));
        const files::path cut = folder.write("cut.ttf", std::span(plain).first(40));
        for (const files::path& file : {folder.path / "missing.ttf", folder.path, empty, text, cut, files::path{}}) {
            CAPTURE(file.string());
            CHECK(s.fs->addFontFile("F", file) == -1);
            CHECK(s.fs->addFallbackFontFile(file) == -1);
        }
        CHECK_FALSE(s.fs->hasFamily("F"));
        CHECK(s.fs->fontsGeneration() == 0);
    }
    SUBCASE("a file is a font as its bytes are") {
        CHECK(s.fs->addFontFile("F", folder.write("plain.ttf", plain)) == 0);
        CHECK(s.fs->addFallbackFontFile(folder.write(files::path(u8"\u05E9 \u5B57.ttf"), emoji)) == 1);
        CHECK(s.fs->hasFamily("F"));
        CHECK(s.fs->fontsGeneration() == 2);
        CHECK(s.glyph("A") == Glyph{0, kPA});
        CHECK(s.glyph(kGrin) == Glyph{1, kEGrin});
    }
    SUBCASE("a collection's faces") {
        const files::path file = folder.write("both.ttc", collection({plain, emoji}));
        CHECK(s.fs->addFontFile("F", file, 1) == 0);
        CHECK(s.glyph(kGrin) == Glyph{0, kEGrin});
        CHECK(s.fs->shape(kGrin, "F", 32, 1, {}).colorGlyphs == std::vector<std::uint8_t>{1});
        CHECK(s.fs->addFontFile("F", file) == 1);
        CHECK(s.glyph("A") == Glyph{1, kPA});
        // Past the last face. FreeType takes the bits from 16 up for something else.
        for (const int index : {-1, 2, 0x10000, 0x10001, -0x7FFFFFFF - 1}) {
            CAPTURE(index);
            CHECK(s.fs->addFontFile("F", file, index) == -1);
            CHECK(s.fs->addFallbackFontFile(file, index) == -1);
        }
        CHECK(s.fs->addFontFile("F", folder.write("plain.ttf", plain), 1) == -1);
        CHECK(s.fs->fontsGeneration() == 2);
    }
#ifndef _WIN32
    SUBCASE("a file can be deleted or replaced while its font is used") {
        const files::path file = folder.write("emoji.ttf", emoji);
        REQUIRE(s.fs->addFontFile("F", file) == 0);
        SUBCASE("deleted") { files::remove(file); }
        SUBCASE("replaced") { files::rename(folder.write("new.ttf", plain), file); }
        CHECK(s.glyph(kGrin) == Glyph{0, kEGrin});
        CHECK(s.fs->shape(kGrin, "F", 32, 1, {}).colorGlyphs == std::vector<std::uint8_t>{1});
    }
#endif
}

#if defined(__linux__) && !defined(__ANDROID__) && !defined(WB_TEST_SANITIZED)
TEST_CASE("a font file too big to hold is refused, not thrown") {
    const Folder folder;
    const files::path open = folder.write("open.ttf", {}), closed = folder.write("closed.ttf", {});
    // The largest size taken, without a block on the disk.
    for (const files::path& file : {open, closed}) files::resize_file(file, 0x7FFFFFFF);
    files::permissions(closed, files::perms::none);
    System s;
    // In a process of its own that may have less memory than that, mapped or not.
    const pid_t child = ::fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        int code = 1;
        try {
            // The hard limit stays, and may be lower already.
            rlimit little{};
            const bool known = ::getrlimit(RLIMIT_AS, &little) == 0;
            little.rlim_cur = std::min<rlim_t>(rlim_t{1} << 30, little.rlim_max);
            if (known && ::setrlimit(RLIMIT_AS, &little) == 0 && s.fs->addFontFile("F", open) == -1 &&
                s.fs->addFontFile("F", closed) == -1)
                code = 0;
        } catch (...) {
            code = 2;
        }
        ::_exit(code);
    }
    int status = 0;
    REQUIRE(::waitpid(child, &status, 0) == child);
    REQUIRE(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 0);  // 2: it threw
}
#endif

TEST_CASE("the system's emoji font is found where it should be") {
    const Folder folder;
    const files::path missing = folder.path / "missing.ttf";
    const files::path plain = folder.write("plain.ttf", colorFont(kPlainEmoji));
    const files::path hand = folder.write("hand.ttf", colorFont(kSbix));  // in colour, without U+1F600
    const files::path emoji = folder.write("emoji.ttf", colorFont(kEmoji));
    System s(true);
    const std::uint64_t before = s.fs->fontsGeneration();
    SUBCASE("none") {
        CHECK_FALSE(addFrom(*s.fs, {}));
        // U+1F600 as another picture format: the only strike is not a PNG.
        auto other = colorFont(kEmoji);
        const FontTable sbix = *fontTable(other, "sbix");
        for (std::size_t i = sbix.begin; i + 4 <= sbix.begin + sbix.size; ++i)
            if (be(other, i, 4) == 0x706E6720) putBe(other, i, 4, 0x656D6A63);  // 'png ' to 'emjc'
        const std::vector<FontPlace> places{{missing}, {folder.path}, {plain}, {hand}, {folder.write("emjc.ttf", other)},
                                            {emoji, 1}, {emoji, -1}};
        CHECK_FALSE(addFrom(*s.fs, places));
        CHECK(s.fs->fontsGeneration() == before);
        CHECK(s.fs->addFont("F", colorFont(kPlainEmoji)) == 2);  // no face was added
    }
    SUBCASE("the first that draws it") {
        const files::path both = folder.write("both.ttc", collection({colorFont(kPlainEmoji), colorFont(kEmoji)}));
        const std::vector<FontPlace> places{{missing}, {plain}, {both, 1}, {emoji}};
        CHECK(addFrom(*s.fs, places));
        CHECK(s.fs->fontsGeneration() == before + 1);
        CHECK(s.glyph(kGrin, "Inter") == Glyph{2, kEGrin});
        CHECK_FALSE(s.fs->hasFamily("Test Emoji"));
        // Again: nothing more, wherever it looks.
        CHECK(addFrom(*s.fs, places));
        CHECK(addFrom(*s.fs, {}));
        CHECK(s.fs->fontsGeneration() == before + 1);
        // It does not even ask where to look.
        int asked = 0;
        CHECK(SystemFonts::addEmoji(*s.fs, [&] {
            ++asked;
            return places;
        }));
        CHECK(asked == 0);
    }
    SUBCASE("a later call can find what an earlier one did not") {
        CHECK_FALSE(addFrom(*s.fs, {}));
        CHECK(addFrom(*s.fs, std::vector<FontPlace>{{emoji}}));
    }
    // The public function links. It is not called: it would look at this machine's fonts.
    bool (*const search)(wb::text::FontSystem&) = &wb::text::addSystemEmoji;
    CHECK(search != nullptr);
}

TEST_CASE("the files of a folder by the ends of their names") {
    const Folder folder;
    for (const char* name : {"AppleColorEmoji@2x.ttc", "AppleColorEmoji-160px.ttc", "AppleColorEmoji.txt", "Other.ttc"})
        folder.write(name, {});
    const auto found = wb::text::detail::filesNamed(folder.path, "AppleColorEmoji", ".ttc");
    REQUIRE(found.size() == 2);
    CHECK(found[0].file.filename() == "AppleColorEmoji-160px.ttc");
    CHECK(found[1].file.filename() == "AppleColorEmoji@2x.ttc");
    CHECK(wb::text::detail::filesNamed(folder.path / "missing", "", "").empty());
    // A name shorter than its two ends together.
    CHECK(wb::text::detail::filesNamed(folder.path, "Other.t", ".ttc").empty());
}

TEST_CASE("the emoji fonts in Android's list") {
    using wb::text::detail::emojiFontsNamed;
    using Names = std::vector<std::string>;
    CHECK(emojiFontsNamed(R"(<familyset>
      <family lang="und-Arab"><font weight="400">Arabic.ttf</font></family>
      <family lang="und-Zsye">
        <font weight="400" style="normal">MakerColorEmoji.ttf</font>
      </family>
      <family lang="und-Zsye" ignore="true"><font weight="400" style="normal">
         NotoColorEmojiFlags.ttf
         <axis tag="wght" stylevalue="400"/></font></family>
      <family lang="und-Zsym"><font>Symbols.ttf</font></family></familyset>)") ==
          Names{"MakerColorEmoji.ttf", "NotoColorEmojiFlags.ttf"});
    // Broken, or a path that leads elsewhere.
    CHECK(emojiFontsNamed("").empty());
    CHECK(emojiFontsNamed("<family lang=\"und-Zsye\"").empty());
    CHECK(emojiFontsNamed("<family lang=\"und-Zsye\"><font").empty());
    CHECK(emojiFontsNamed("<family lang=\"und-Zsye\"><font>a.ttf").empty());
    CHECK(emojiFontsNamed("<family lang=\"und-Zsye\"><font></font><font>../a.ttf</font><font>\\a.ttf</font></family>").empty());
    CHECK(emojiFontsNamed("<family lang=\"und-Zsye\"></family><family><font>a.ttf</font></family>").empty());
}
