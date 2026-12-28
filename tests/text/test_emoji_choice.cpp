// Which font an emoji comes from, and the fonts that serve every family. The fonts are in tests/fonts:
// the plain one and the emoji one have some characters in common.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <ft2build.h>
#include FT_FREETYPE_H

#include "color_fonts.hpp"
#include "face.hpp"
#include "shaper.hpp"
#include "text_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using namespace wb::test;
using wb::text::ShapedGlyph;

constexpr std::string_view kGrin = "\xF0\x9F\x98\x80", kHeart = "\xE2\x9D\xA4", kFire = "\xF0\x9F\x94\xA5";
constexpr std::string_view kWave = "\xF0\x9F\x91\x8B", kTone = "\xF0\x9F\x8F\xBD";
constexpr std::string_view kMan = "\xF0\x9F\x91\xA8", kWoman = "\xF0\x9F\x91\xA9", kJoiner = "\xE2\x80\x8D";
constexpr std::string_view kFlagF = "\xF0\x9F\x87\xAB", kFlagI = "\xF0\x9F\x87\xAE", kKey = "\xE2\x83\xA3";
constexpr std::string_view kColour = "\xEF\xB8\x8F", kPlain = "\xEF\xB8\x8E";  // U+FE0F and U+FE0E
constexpr std::string_view kShin = "\xD7\xA9";
constexpr const char* kInter = "";  // stands for Inter Regular among the files

std::string operator+(std::string_view a, std::string_view b) { return std::string(a).append(b); }

struct Got {
    int face;
    std::uint32_t glyph;
    bool operator==(const Got&) const = default;
};
std::string listed(const std::vector<Got>& v) {
    std::string out;
    for (const Got& g : v) out += std::to_string(g.face) + ":" + std::to_string(g.glyph) + " ";
    return out;
}
#define CHECK_GLYPHS(got, ...)                                                       \
    do {                                                                             \
        const std::vector<Got> wbGot = (got), wbWant = __VA_ARGS__;                  \
        CHECK_MESSAGE(wbGot == wbWant, listed(wbGot), "is not ", listed(wbWant)); \
    } while (false)

std::vector<std::byte> bytesOf(const char* file) {
    if (*file) return colorFont(file);
    const auto inter = wb::text::interRegular();
    return {inter.begin(), inter.end()};
}

// A FontSystem without Inter whose family "F" has `files`, faces 0 and up.
struct Fonts {
    RecordingRenderer r;
    wb::Context ctx;
    std::unique_ptr<wb::text::FontSystem> own;
    wb::text::FontSystem& fs;

    explicit Fonts(const std::vector<const char*>& files) : own(make()), fs(*own) {
        for (const char* f : files) REQUIRE(fs.addFont("F", bytesOf(f)) >= 0);
    }
    std::unique_ptr<wb::text::FontSystem> make() {
        ctx.setRenderer(&r);
        return std::make_unique<wb::text::FontSystem>(ctx,
                                                      wb::text::FontSystemOptions{.pageSize = 512, .embeddedInter = false});
    }
    std::vector<ShapedGlyph> line(std::string_view text, std::string_view family = "F") {
        return fs.shapeLine(text, family, 32, 1);
    }
    // The glyphs that show: without those of no width, which a selector or a joiner may leave.
    std::vector<Got> shown(std::string_view text, std::string_view family = "F") {
        std::vector<Got> out;
        for (const ShapedGlyph& g : line(text, family))
            if (g.advance != 0) out.push_back({g.face, g.glyph});
        return out;
    }
};

bool same(const std::vector<ShapedGlyph>& a, const std::vector<ShapedGlyph>& b) {
    return std::ranges::equal(a, b, [](const ShapedGlyph& x, const ShapedGlyph& y) {
        return x.face == y.face && x.glyph == y.glyph && x.cluster == y.cluster && x.advance == y.advance &&
               x.dx == y.dx && x.dy == y.dy;
    });
}

}  // namespace

TEST_CASE("emoji come from the colour font") {
    // The order in the family makes no difference.
    for (const bool emojiFirst : {false, true}) {
        CAPTURE(emojiFirst);
        Fonts f(emojiFirst ? std::vector{kEmoji, kPlainEmoji} : std::vector{kPlainEmoji, kEmoji});
        const int e = emojiFirst ? 0 : 1, p = 1 - e;
        SUBCASE("by default, or asked for with a selector") {
            CHECK_GLYPHS(f.shown(kGrin), {{e, kEGrin}});
            CHECK_GLYPHS(f.shown(kGrin + kColour), {{e, kEGrin}});
            CHECK_GLYPHS(f.shown(kGrin + kPlain), {{p, kPGrin}});
            CHECK_GLYPHS(f.shown(kHeart), {{p, kPHeart}});
            CHECK_GLYPHS(f.shown(kHeart + kPlain), {{p, kPHeart}});
            CHECK_GLYPHS(f.shown(kHeart + kColour), {{e, kEHeart}});
            // Side by side, each its own way.
            CHECK_GLYPHS(f.shown(kHeart + kHeart + kColour + kHeart + kGrin + kGrin + kPlain),
                         {{p, kPHeart}, {e, kEHeart}, {p, kPHeart}, {e, kEGrin}, {p, kPGrin}});
            // The plain font lacks it, so asking for plain changes nothing.
            CHECK_GLYPHS(f.shown(kFire + kPlain), {{e, kEFire}});
        }
        SUBCASE("digits, # and * only in a keycap") {
            CHECK_GLYPHS(f.shown("1#*"), {{p, kPOne}, {p, kPHash}, {p, kPStar}});
            CHECK_GLYPHS(f.shown(kGrin + "1" + kGrin), {{e, kEGrin}, {p, kPOne}, {e, kEGrin}});
            CHECK_GLYPHS(f.shown("1" + kColour), {{p, kPOne}});
            CHECK_GLYPHS(f.shown("1" + kColour + kKey), {{e, kEOneKey}});
            CHECK_GLYPHS(f.shown("1" + kKey), {{e, kEOneKey}});
            CHECK_GLYPHS(f.shown("11" + kColour + kKey + "1"), {{p, kPOne}, {e, kEOneKey}, {p, kPOne}});
            // A keycap that the font has in two glyphs.
            CHECK_GLYPHS(f.shown("*" + kColour + kKey), {{e, kEStar}, {e, kEKey}});
            // One whose cap no font has: its digit is not the emoji font's.
            auto capless = colorFont(kEmoji);
            const FontTable cmap = *fontTable(capless, "cmap");
            for (std::size_t i = cmap.begin; i + 2 <= cmap.begin + cmap.size; i += 2)
                if (be(capless, i, 2) == 0x20E3) putBe(capless, i, 2, 0x20E4);
            REQUIRE(f.fs.addFont("Capless", capless) == 2);
            REQUIRE(f.fs.addFont("Capless", colorFont(kPlainEmoji)) == 3);
            CHECK(f.shown(kGrin, "Capless") == std::vector<Got>{{2, kEGrin}});
            CHECK(f.shown("1" + kColour + kKey, "Capless").at(0) == Got{3, kPOne});
        }
        SUBCASE("a sequence is one glyph") {
            CHECK_GLYPHS(f.shown(kFlagF + kFlagI), {{e, kEFlag}});
            CHECK_GLYPHS(f.shown(kWave + kTone), {{e, kEWaveTone}});
            CHECK_GLYPHS(f.shown(kMan + kJoiner + kWoman), {{e, kECouple}});
            CHECK_GLYPHS(f.shown(kMan + kJoiner + kWoman + kFlagF + kFlagI + kWave + kTone),
                         {{e, kECouple}, {e, kEFlag}, {e, kEWaveTone}});
        }
        SUBCASE("a sequence the font lacks shows its parts") {
            CHECK_GLYPHS(f.shown(kFlagI + kFlagF), {{e, kEFlagI}, {e, kEFlagF}});
            CHECK_GLYPHS(f.shown(kMan + kTone), {{e, kEMan}, {e, kETone}});
            CHECK_GLYPHS(f.shown(kMan + kJoiner + kFire), {{e, kEMan}, {e, kEFire}});
            // A heart that is part of an emoji needs no selector, and one with it no glyph for it.
            CHECK_GLYPHS(f.shown(kHeart + kJoiner + kFire), {{e, kEHeart}, {e, kEFire}});
            CHECK_GLYPHS(f.shown(kHeart + kColour + kJoiner + kFire), {{e, kEHeart}, {e, kEFire}});
            // The parts are one character.
            for (const ShapedGlyph& g : f.line(kMan + kJoiner + kFire)) CHECK(g.cluster == 0);
            CHECK_GLYPHS(f.shown(kGrin + kGrin), {{e, kEGrin}, {e, kEGrin}});
        }
    }
}

TEST_CASE("the parts of a sequence come from the fonts that have them") {
    // The hand's font has U+270D and the skin tones, joined, but neither the man nor the fire.
    Fonts f({kPlainEmoji, kSbix, kEmoji});
    CHECK_GLYPHS(f.shown(kHand + kColour), {{1, kHandGlyph}});
    // Man (2), joiner, hand (1): one character of two fonts.
    const std::vector<ShapedGlyph> parts = f.line(kMan + kJoiner + kHand);
    CHECK_GLYPHS(f.shown(kMan + kJoiner + kHand), {{2, kEMan}, {1, kHandGlyph}});
    for (const ShapedGlyph& g : parts) CHECK(g.cluster == 0);
    const std::vector<wb::CaretStop> stops = f.fs.caretStops(kMan + kJoiner + kHand, "F", 32, 1);
    REQUIRE(stops.size() == 2);
    CHECK(stops[1].x == doctest::Approx(parts.front().advance + parts.back().advance));
    // A part that no font has shows the primary's box.
    CHECK_GLYPHS(f.shown(kMan + kJoiner + "\xE2\x9A\x95"), {{2, kEMan}, {0, 0}});
    // A font that has the sequence as one glyph wins over an earlier one with all of its parts. This one is
    // the emoji font with an empty table of substitutions.
    std::vector<std::byte> none(10);
    none[1] = std::byte{1};
    Fonts g({});
    REQUIRE(g.fs.addFont("F", setTable(colorFont(kEmoji), "GSUB", none)) == 0);
    CHECK_GLYPHS(g.shown(kWave + kTone), {{0, kEWave}, {0, kETone}});
    REQUIRE(g.fs.addFont("F", colorFont(kEmoji)) == 1);
    CHECK_GLYPHS(g.shown(kWave + kTone), {{1, kEWaveTone}});
    CHECK_GLYPHS(g.shown(kGrin + "1" + kKey + kMan + kJoiner + kWoman), {{0, kEGrin}, {1, kEOneKey}, {1, kECouple}});
    // Skin tone 1F3FD: the hand's font joins them, the emoji font has the tone alone.
    Fonts h({kEmoji, kSbix});
    const std::vector<Got> hand = h.shown(kHand + kTone);
    REQUIRE(hand.size() == 1);
    CHECK(hand[0].face == 1);
}

TEST_CASE("emoji in a right-to-left line stand in its order") {
    Fonts f({kPlainEmoji, kEmoji});
    REQUIRE(f.fs.addFont("F", hebrewFont()) == 2);
    const std::string text = kShin + kGrin + "1" + kColour + kKey + kMan + kJoiner + kFire + kHeart + kShin;
    const std::vector<Got> got = f.shown(text);
    REQUIRE(got.size() == 7);
    CHECK(got[0].face == 2);
    CHECK_GLYPHS(std::vector<Got>(got.begin() + 1, got.end() - 1),
                 {{0, kPHeart}, {1, kEFire}, {1, kEMan}, {1, kEOneKey}, {1, kEGrin}});
    CHECK(got[6].face == 2);
}

TEST_CASE("without a colour font an emoji is a character as any other") {
    // All in one run of the plain font: a selector or a joiner shows no box.
    Fonts f({kPlainEmoji});
    CHECK_GLYPHS(f.shown(kGrin + kColour + "A" + kHeart + kPlain), {{0, kPGrin}, {0, kPA}, {0, kPHeart}});
    const std::vector<Got> pair = f.shown(kMan + kJoiner + kMan);
    CHECK_GLYPHS(pair, {{0, kPMan}, {0, kPMan}});
    // A colour font that has none of them changes nothing, wherever it stands. The hand's has no letters.
    Fonts g({kPlainEmoji, kSbix});
    for (const std::string& t : {kGrin + kColour + "A" + kHeart + kPlain, kMan + kJoiner + kMan, "A" + kFire + "B"})
        CHECK(same(f.line(t), g.line(t)));
}

TEST_CASE("an emoji font first in the chain leaves letters alone") {
    Fonts plain({kPlainEmoji}), both({kEmoji, kPlainEmoji});
    CHECK_GLYPHS(both.shown("A B"), {{1, kPA}, {1, 1}, {1, kPB}});

    SUBCASE("and the lines, tabs and blanks too") {
        Fonts inter({kInter}), first({kEmoji, kInter});
        const wb::FontMetrics want = inter.fs.metrics("F", 20, 1), got = first.fs.metrics("F", 20, 1);
        CHECK(got.ascent == want.ascent);
        CHECK(got.descent == want.descent);
        CHECK(got.lineHeight == want.lineHeight);
        const Fonts alone({kEmoji});
        CHECK(const_cast<Fonts&>(alone).fs.metrics("F", 20, 1).ascent != want.ascent);
        for (const char* t : {"Ay\tb c", "a -> b fi", "one two three four"}) {
            CHECK(inter.fs.measure(t, "F", 20, 1, {}) == first.fs.measure(t, "F", 20, 1, {}));
            const wb::TextOptions narrow{.maxWidth = 50, .elide = true};
            const wb::GlyphRun a = inter.fs.shape(t, "F", 20, 1, narrow), b = first.fs.shape(t, "F", 20, 1, narrow);
            CHECK(a.elided == b.elided);
            CHECK(a.size == b.size);
            CHECK(a.dst == b.dst);
        }
    }
    SUBCASE("a bold request finds the bold face behind it") {
        Fonts f({kEmoji, kInter});
        REQUIRE(f.fs.addFont("F", wb::text::interSemiBold()) == 2);
        const wb::GlyphRun bold = f.fs.shapeFor("AV", {"F", 600}, 20, 1, {});
        Fonts semi({});
        REQUIRE(semi.fs.addFont("F", wb::text::interSemiBold()) == 0);
        CHECK(bold.size == semi.fs.shapeFor("AV", {"F", 600}, 20, 1, {}).size);
        // Neither weight nor slant changes where an emoji comes from, or its place.
        const wb::GlyphRun a = f.fs.shapeFor(kGrin, {"F"}, 20, 1, {}), b = f.fs.shapeFor(kGrin, {"F", 700, true}, 20, 1, {});
        CHECK(a.colorGlyphs == std::vector<std::uint8_t>{1});
        CHECK(b.colorGlyphs == a.colorGlyphs);
        CHECK(b.dst == a.dst);
    }
    SUBCASE("as the only font it is used for what it has") {
        Fonts f({kEmoji});
        CHECK_GLYPHS(f.shown(kGrin + "1" + kHeart), {{0, kEGrin}, {0, kEOne}, {0, kEHeart}});
        CHECK_GLYPHS(f.shown("A"), {{0, 0}});
        CHECK(f.fs.metrics("F", 20, 1).lineHeight > 0);
    }
}

TEST_CASE("a text font with some pictures keeps its letters") {
    // hand-colr0.ttf has a letter A without colour. Where COLR is not drawn it has no pictures at all.
    Fonts f({kColr0, kPlainEmoji});
    CHECK_GLYPHS(f.shown("AB"), {{0, 15}, {1, kPB}});
    // The hand is plain unless asked for in colour, as in any other font.
    if (wb::text::detail::ColorGlyphs::kVectors) {
        CHECK_GLYPHS(f.shown(kHand), {{1, kPHand}});
        CHECK_GLYPHS(f.shown(kHand + kColour), {{0, kHandGlyph}});
    }
    // Without a plain one it shows what there is: nothing where COLR is not drawn, as the hand has no outline.
    Fonts alone({kColr0});
    CHECK_GLYPHS(alone.shown("A" + kHand), {{0, 15}, {0, wb::text::detail::ColorGlyphs::kVectors ? kHandGlyph : 0}});
}

TEST_CASE("text beside emoji is shaped as it was") {
    Fonts inter({kInter}), f({kInter, kEmoji});
    // No emoji: the same glyphs, advances and clusters.
    for (const char* t : {"AVAVA -> fi 12:30 *1#", "\xC2\xA9 \xE2\x84\xA2 \xE2\x9D\xA4 \xE2\x80\xA6", "", "\t\x01x"})
        CHECK(same(inter.line(t), f.line(t)));
    // A plain heart is Inter's and in one run with its neighbours, and so is one that asks for colour where
    // no font has it in colour: the arrow is still one glyph and AV still kerned.
    Fonts none({kInter, kSbix});
    for (const std::string& t : {"AV" + kHeart + kColour + "AV->", "AV" + kHeart + "AV->"})
        CHECK(same(inter.line(t), none.line(t)));
    const std::vector<ShapedGlyph> av = inter.line("AV->"), both = f.line("AV->" + kGrin + "AV->");
    REQUIRE(both.size() == av.size() * 2 + 1);
    for (std::size_t i = 0; i < av.size(); ++i) {
        CHECK(both[i].glyph == av[i].glyph);
        CHECK(both[i].advance == av[i].advance);
        CHECK(both[av.size() + 1 + i].advance == av[i].advance);
    }
}

TEST_CASE("measure, carets and rich text choose the same font") {
    Fonts f({kPlainEmoji, kEmoji});
    const std::string text = "A" + kGrin + "1" + kColour + kKey + "1" + kHeart + kMan + kJoiner + kFire + kHeart + kColour;
    float width = 0;
    for (const ShapedGlyph& g : f.line(text)) width += g.advance;
    CHECK(f.fs.measure(text, "F", 32, 1, {}).w == std::ceil(width));
    const std::vector<wb::CaretStop> stops = f.fs.caretStops(text, "F", 32, 1);
    REQUIRE(stops.size() == 8);  // one a character, and the end
    CHECK(stops.back().x == doctest::Approx(width));
    const wb::GlyphRun plain = f.fs.shape(text, "F", 32, 1, {});
    CHECK(plain.colorGlyphs == std::vector<std::uint8_t>{0, 1, 1, 0, 0, 1, 1, 1});
    // Two runs, the cut between two characters.
    const std::size_t cut = 1 + kGrin.size();
    const std::vector<wb::TextRun> runs{{.utf8 = std::string_view(text).substr(0, cut), .font = {"F"}, .size = 32},
                                        {.utf8 = std::string_view(text).substr(cut), .font = {"F", 700}, .size = 32}};
    const wb::GlyphRun rich = f.fs.shapeRunsFor(runs, 1, {});
    CHECK(rich.colorGlyphs == plain.colorGlyphs);
    CHECK(rich.clusters == plain.clusters);
}

TEST_CASE("letters do not ask a colour font for pictures") {
    FT_Library lib = nullptr;
    REQUIRE(FT_Init_FreeType(&lib) == 0);
    {
        const auto plainBytes = colorFont(kPlainEmoji), emojiBytes = colorFont(kEmoji);
        const auto plain = wb::text::detail::Face::load(lib, plainBytes), emoji = wb::text::detail::Face::load(lib, emojiBytes);
        REQUIRE(plain);
        REQUIRE(emoji);
        REQUIRE(emoji->color());
        const std::vector<wb::text::detail::Face*> chain{emoji.get(), plain.get()};
        const auto shape = [&](std::string_view t) {
            return wb::text::detail::shapeParagraph(chain, t, 0, t.size(), 32).glyphs;
        };
        shape("A B 1 # " + kHeart + kGrin + kPlain);
        CHECK(emoji->color()->tries() == 0);
        shape("A" + kGrin);
        CHECK(emoji->color()->tries() == 1);
    }
    FT_Done_FreeType(lib);
}

TEST_CASE("choosing fonts takes linear time and keeps every character") {
    // Characters of very many parts, and very many characters: some 20 s when a step looks at all of the text.
    Fonts f({kInter, kSbix, kEmoji});
    std::string parts, many, tones(kMan), selectors(kHeart);
    for (int i = 0; i < 20000; ++i) {
        parts += kMan + kJoiner;
        many += (i % 3 == 0 ? kGrin : i % 3 == 1 ? kFlagI : std::string_view("a"));
        tones += kTone;
        selectors += kColour;
    }
    CHECK(f.shown(parts + kFire).size() == 20001);
    CHECK(f.line(many).size() >= 20000);
    CHECK(f.shown(tones).size() == 20001);
    CHECK(f.shown(selectors).size() == 1);

    // Random mixes: the glyphs' clusters are characters' starts, in order, and none is missing.
    const std::vector<std::string_view> pieces{kGrin, kHeart, kColour, kPlain, kJoiner, kMan, kWoman, kFire, kTone,
                                               kWave, kFlagF, kFlagI, kKey, "1", "#", "A", " ", "\t", "\xCC\x81", "\xFF"};
    std::mt19937 random(9);
    for (int n = 0; n < 2000; ++n) {
        std::string t;
        for (std::size_t i = random() % 12; i > 0; --i) t += pieces[random() % pieces.size()];
        CAPTURE(t);
        std::uint32_t last = 0;
        bool inOrder = true;
        for (const ShapedGlyph& g : f.line(t)) {
            inOrder = inOrder && g.cluster >= last && g.cluster < t.size();
            last = g.cluster;
        }
        CHECK(inOrder);
        const std::vector<wb::CaretStop> stops = f.fs.caretStops(t, "F", 32, 1);
        CHECK(stops.back().byte == t.size());
        CHECK(std::ranges::is_sorted(stops, {}, &wb::CaretStop::x));
    }
}

TEST_CASE("a fallback font serves every family") {
    Fonts f({kPlainEmoji});
    REQUIRE(f.fs.addFont("Early", bytesOf(kInter)) == 1);
    const std::uint64_t before = f.fs.fontsGeneration();
    CHECK(f.fs.addFallbackFont(std::vector<std::byte>(100)) == -1);
    CHECK(f.fs.fontsGeneration() == before);
    CHECK(f.fs.addFallbackFont(hebrewFont()) == 2);
    CHECK(f.fs.addFallbackFont(colorFont(kEmoji)) == 3);
    CHECK(f.fs.fontsGeneration() == before + 2);
    REQUIRE(f.fs.addFont("Late", colorFont(kPlainEmoji)) == 4);
    CHECK_FALSE(f.fs.hasFamily(""));
    CHECK_FALSE(f.fs.hasFamily("Test Emoji"));
    const std::string text = kShin + kGrin;
    // An unknown family is still the default one, with the same fallbacks.
    for (const char* family : {"F", "Early", "Late", "nobody's"}) {
        CAPTURE(family);
        const std::vector<Got> got = f.shown(text, family);
        REQUIRE(got.size() == 2);
        CHECK(got[0] == Got{3, kEGrin});
        CHECK(got[1].face == 2);
    }
    CHECK_GLYPHS(f.shown("A", "nobody's"), {{0, kPA}});
    CHECK_GLYPHS(f.shown("A", "Late"), {{4, kPA}});

    SUBCASE("in the order added, after the family's own") {
        REQUIRE(f.fs.addFont("Late", hebrewFont()) == 5);
        CHECK(f.shown(kShin, "Late").at(0).face == 5);
        REQUIRE(f.fs.addFallbackFont(hebrewFont()) == 6);
        CHECK(f.shown(kShin, "F").at(0).face == 2);
    }
    SUBCASE("they take no part in choosing by weight") {
        // The same design as the family "Early", and the weight asked for.
        REQUIRE(f.fs.addFallbackFont(wb::text::interSemiBold()) == 5);
        const wb::GlyphRun bold = f.fs.shapeFor("AV", {"Early", 600}, 20, 1, {});
        Fonts regular({kInter});
        CHECK(bold.size == regular.fs.shapeFor("AV", {"F", 600}, 20, 1, {}).size);
    }
    SUBCASE("a family that is only an emoji font has the fallbacks' letters") {
        REQUIRE(f.fs.addFont("Emoji", colorFont(kEmoji)) == 5);
        REQUIRE(f.fs.addFallbackFont(colorFont(kPlainEmoji)) == 6);
        CHECK_GLYPHS(f.shown("A" + kGrin, "Emoji"), {{6, kPA}, {5, kEGrin}});
        // The line height and the tabs are the first fallback's too.
        Fonts only({kEmoji}), inter({kInter});
        CHECK(only.fs.metrics("F", 20, 1).ascent != inter.fs.metrics("F", 20, 1).ascent);
        REQUIRE(only.fs.addFallbackFont(bytesOf(kInter)) == 1);
        CHECK(only.fs.metrics("F", 20, 1).ascent == inter.fs.metrics("F", 20, 1).ascent);
        CHECK(only.fs.measure("\tA", "F", 20, 1, {}) == inter.fs.measure("\tA", "F", 20, 1, {}));
    }
    SUBCASE("without any family they are all there is") {
        Fonts g({});
        REQUIRE(g.fs.addFallbackFont(colorFont(kPlainEmoji)) == 0);
        CHECK_GLYPHS(g.shown("A", "any"), {{0, kPA}});
        REQUIRE(g.fs.addFont("First", bytesOf(kInter)) == 1);
        CHECK(g.shown("A", "any").at(0).face == 1);
    }
}

TEST_CASE("a Label shows an emoji font added later") {
    RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem& fs = wb::text::install(ctx);
    wb::Window& window = ctx.createWindow({.size{400, 100}});
    window.root().add<wb::Label>(std::string(kGrin));
    const auto frame = [&] {
        ctx.update(0);
        ctx.render();
    };
    frame();
    CHECK(fs.pageCount() == 1);
    REQUIRE(fs.addFallbackFont(colorFont(kEmoji)) >= 0);
    frame();
    CHECK(fs.pageCount() == 5);  // a page of pictures counts as four
}
