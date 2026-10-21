#include "face.hpp"

#include <cmath>

namespace wb::text::detail {

std::unique_ptr<Face> Face::load(FT_Library lib, std::span<const std::byte> data) {
    if (!lib || data.empty()) return nullptr;
    std::unique_ptr<Face> f(new Face());
    if (FT_New_Memory_Face(lib, reinterpret_cast<const FT_Byte*>(data.data()), static_cast<FT_Long>(data.size()), 0,
                           &f->ft_) != 0) {
        f->ft_ = nullptr;
        return nullptr;
    }
    hb_blob_t* blob = hb_blob_create(reinterpret_cast<const char*>(data.data()),
                                     static_cast<unsigned>(data.size()), HB_MEMORY_MODE_READONLY, nullptr, nullptr);
    hb_face_t* face = hb_face_create(blob, 0);
    hb_blob_destroy(blob);
    const bool usable = hb_face_get_glyph_count(face) > 0;
    f->font_ = hb_font_create(face);
    hb_face_destroy(face);
    if (!usable) return nullptr;
    return f;
}

Face::~Face() {
    if (font_) hb_font_destroy(font_);
    if (ft_) FT_Done_Face(ft_);
}

void Face::setPx(float px) {
    const auto s = static_cast<int>(std::lround(px * 64.0f));
    hb_font_set_scale(font_, s, s);
}

LineMetricsPx lineMetrics(Face& face, float px) {
    face.setPx(px);
    hb_font_extents_t e{};
    hb_font_get_h_extents(face.hb(), &e);
    const int ascent = static_cast<int>(std::ceil(static_cast<float>(e.ascender) / 64.0f));
    const int descent = static_cast<int>(std::ceil(static_cast<float>(-e.descender) / 64.0f));
    const int gap = static_cast<int>(std::lround(static_cast<float>(e.line_gap) / 64.0f));
    return {ascent, descent, ascent + descent + gap};
}

}  // namespace wb::text::detail
