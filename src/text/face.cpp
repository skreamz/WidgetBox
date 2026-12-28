#include "face.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <utility>

#include FT_TRUETYPE_TABLES_H
#include <hb-ot.h>

namespace wb::text::detail {
namespace {

// The glyph of `cp`, or 0.
hb_codepoint_t glyphOf(hb_font_t* font, hb_codepoint_t cp) {
    hb_codepoint_t gid = 0;
    return hb_font_get_nominal_glyph(font, cp, &gid) ? gid : 0;
}

constexpr hb_codepoint_t kGrinning = 0x1F600;

}  // namespace

std::unique_ptr<Face> Face::load(FT_Library lib, std::span<const std::byte> data, int index) {
    // FreeType's long and HarfBuzz's sizes are 32 bits wide on some systems.
    if (!lib || data.empty() || data.size() > static_cast<std::size_t>(INT_MAX)) return nullptr;
    const std::unique_ptr<hb_blob_t, decltype([](hb_blob_t* b) { hb_blob_destroy(b); })> blob(
        hb_blob_create(reinterpret_cast<const char*>(data.data()), static_cast<unsigned>(data.size()),
                       HB_MEMORY_MODE_READONLY, nullptr, nullptr));
    // Asked here, as FreeType takes a negative index for a question and the bits from 16 up for an instance
    // of a variable font.
    if (index != 0 && (index < 0 || static_cast<unsigned>(index) >= hb_face_count(blob.get()))) return nullptr;
    std::unique_ptr<Face> f(new Face());
    if (FT_New_Memory_Face(lib, reinterpret_cast<const FT_Byte*>(data.data()), static_cast<FT_Long>(data.size()), index,
                           &f->ft_) != 0) {
        f->ft_ = nullptr;
        return nullptr;
    }
    hb_face_t* face = hb_face_create(blob.get(), static_cast<unsigned>(index));
    const bool usable = hb_face_get_glyph_count(face) > 0;
    f->font_ = hb_font_create(face);
    hb_face_destroy(face);
    if (!usable) return nullptr;
    if (const auto* os2 = static_cast<const TT_OS2*>(FT_Get_Sfnt_Table(f->ft_, FT_SFNT_OS2));
        os2 && os2->version != 0xFFFF) {
        const int w = os2->usWeightClass;
        // Some old fonts store 1..9 for 100..900; 0 is unset.
        f->weight_ = w == 0 ? 400 : w < 10 ? w * 100 : std::min(w, 1000);
        f->italic_ = (os2->fsSelection & (1u << 0)) != 0 || (os2->fsSelection & (1u << 9)) != 0;
    }
    hb_face_t* named = hb_font_get_face(f->font_);
    f->color_ = ColorGlyphs::load(named);
    f->emojiFont_ = f->color_ && (glyphOf(f->font_, kGrinning) != 0 || glyphOf(f->font_, 'A') == 0);
    for (const hb_ot_name_id_t id : {HB_OT_NAME_ID_TYPOGRAPHIC_FAMILY, HB_OT_NAME_ID_FONT_FAMILY}) {
        const unsigned len = hb_ot_name_get_utf8(named, id, HB_LANGUAGE_INVALID, nullptr, nullptr);
        if (len == 0) continue;
        std::string name(len + 1, '\0');
        unsigned size = len + 1;
        hb_ot_name_get_utf8(named, id, HB_LANGUAGE_INVALID, &size, name.data());
        name.resize(std::min<std::size_t>(size, len));
        for (char& c : name)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        f->family_ = std::move(name);
        break;
    }
    return f;
}

Face::~Face() {
    if (font_) hb_font_destroy(font_);
    if (ft_) FT_Done_Face(ft_);
}

bool Face::drawsEmoji() {
    const hb_codepoint_t gid = color_ ? glyphOf(font_, kGrinning) : 0;
    return gid != 0 && color_->hasPicture(gid, 64);
}

void Face::setPx(float px) {
    const auto s = static_cast<int>(std::lround(px * 64.0f));
    hb_font_set_scale(font_, s, s);
}

void Face::setSynthesis(Synthesis s) {
    if (s == synthesis_) return;
    synthesis_ = s;
    // y is not emboldened here, so the line metrics (the ascender) stay the face's own; the
    // rasterizer emboldens both ways and the glyph grows up into the line's room.
    hb_font_set_synthetic_bold(font_, s.embolden(), 0.0f, false);
    hb_font_set_synthetic_slant(font_, s.oblique ? kSyntheticSlant : 0.0f);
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
