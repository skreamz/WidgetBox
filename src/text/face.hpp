#pragma once
// Private: one font face as an FT_Face plus an hb_font_t over the same borrowed bytes.
#include <cstddef>
#include <memory>
#include <span>
#include <string>

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>

#include "color_glyph.hpp"

namespace wb::text::detail {

// The tangent of the synthesised italic's 12 degree slant.
inline constexpr float kSyntheticSlant = 0.21255656f;

// A face drawn bolder or slanted than it is. `boldDelta` is the requested weight minus the face's
// (0: none): the outline is emboldened by boldDelta / 300 / 24 em in x and y (1/24 em for a
// regular face asked for 700). `oblique` shears it by kSyntheticSlant.
struct Synthesis {
    int boldDelta = 0;
    bool oblique = false;
    bool operator==(const Synthesis&) const = default;
    // The emboldening in em.
    float embolden() const { return static_cast<float>(boldDelta) / 7200.0f; }
};

class Face {
public:
    // Loads face `index` of `data` (0 but in a collection), which is borrowed and must outlive the Face.
    // Returns null if there is no such face, or FreeType or HarfBuzz rejects the data.
    static std::unique_ptr<Face> load(FT_Library lib, std::span<const std::byte> data, int index = 0);
    ~Face();
    Face(const Face&) = delete;
    Face& operator=(const Face&) = delete;

    // The HarfBuzz font. Its scale is set by each user before use (see setPx).
    hb_font_t* hb() { return font_; }
    FT_Face ft() { return ft_; }
    // The pictures of its glyphs, or null for a font without a colour table.
    ColorGlyphs* color() { return color_.get(); }
    // Whether the font is for emoji: it has pictures, and U+1F600 or no letters. Text then takes its letters,
    // digits and line metrics from another face when there is one. A text font with some pictures is not.
    bool isEmojiFont() const { return emojiFont_; }
    // Whether it draws U+1F600 as a picture.
    bool drawsEmoji();
    // Sets the HarfBuzz scale to `px` pixels per em in 26.6 fixed point.
    void setPx(float px);
    // Sets the synthesis HarfBuzz shapes with (advances widen by the emboldening; line metrics do
    // not change). Set by each user before use, as setPx; a no-op when it is already `s`.
    void setSynthesis(Synthesis s);
    // From the OS/2 table: usWeightClass (0 and out-of-range values cleaned, 1..9 read as hundreds)
    // and the italic or oblique bit of fsSelection. A face without the table is 400 and upright.
    int weight() const { return weight_; }
    bool italic() const { return italic_; }
    // The font's own design family, from its name table: the typographic family (name ID 16),
    // else the family (ID 1), in ASCII lower case. Empty when the font names none.
    const std::string& designFamily() const { return family_; }

private:
    Face() = default;
    FT_Face ft_ = nullptr;
    hb_font_t* font_ = nullptr;
    Synthesis synthesis_{};
    int weight_ = 400;
    bool italic_ = false;
    bool emojiFont_ = false;
    std::string family_;
    std::unique_ptr<ColorGlyphs> color_;
};

// Whole physical pixels: ascent = ceil(ascender), descent = ceil(-descender),
// lineHeight = ascent + descent + round(lineGap).
struct LineMetricsPx {
    int ascent, descent, lineHeight;
};
LineMetricsPx lineMetrics(Face& face, float px);

}  // namespace wb::text::detail
