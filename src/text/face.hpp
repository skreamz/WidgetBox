#pragma once
// Private: one font face as an FT_Face plus an hb_font_t over the same borrowed bytes.
#include <cstddef>
#include <memory>
#include <span>

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>

namespace wb::text::detail {

class Face {
public:
    // Loads face 0 of `data`, which is borrowed and must outlive the Face. Returns null if
    // FreeType or HarfBuzz rejects the data.
    static std::unique_ptr<Face> load(FT_Library lib, std::span<const std::byte> data);
    ~Face();
    Face(const Face&) = delete;
    Face& operator=(const Face&) = delete;

    // The HarfBuzz font. Its scale is set by each user before use (see setPx).
    hb_font_t* hb() { return font_; }
    FT_Face ft() { return ft_; }
    // Sets the HarfBuzz scale to `px` pixels per em in 26.6 fixed point.
    void setPx(float px);

private:
    Face() = default;
    FT_Face ft_ = nullptr;
    hb_font_t* font_ = nullptr;
};

// Whole physical pixels: ascent = ceil(ascender), descent = ceil(-descender),
// lineHeight = ascent + descent + round(lineGap).
struct LineMetricsPx {
    int ascent, descent, lineHeight;
};
LineMetricsPx lineMetrics(Face& face, float px);

}  // namespace wb::text::detail
