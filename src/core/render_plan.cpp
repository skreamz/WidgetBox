#include "widgetbox/detail/render_plan.hpp"

#include "widgetbox/detail/effect_plan.hpp"

#include <algorithm>
#include <cmath>

namespace wb::detail {

namespace {
int clampToInt(float v, int hi) { return static_cast<int>(std::clamp(v, 0.f, static_cast<float>(hi))); }
}  // namespace

std::optional<Scissor> scissorFor(Rect r, int targetW, int targetH) {
    if (targetW <= 0 || targetH <= 0) return std::nullopt;
    const float right = r.x + r.w, bottom = r.y + r.h;
    if (std::isnan(r.x) || std::isnan(r.y) || std::isnan(r.w) || std::isnan(r.h) || std::isnan(right) ||
        std::isnan(bottom) || !(r.w > 0.f) || !(r.h > 0.f))
        return std::nullopt;
    // Clamp as floats first so huge or infinite values never hit a float-to-int conversion.
    const int x0 = clampToInt(std::floor(r.x), targetW), y0 = clampToInt(std::floor(r.y), targetH);
    const int x1 = clampToInt(std::ceil(right), targetW), y1 = clampToInt(std::ceil(bottom), targetH);
    if (x1 <= x0 || y1 <= y0) return std::nullopt;
    return Scissor{x0, y0, x1 - x0, y1 - y0};
}

void premultiplyRgba8(std::span<std::byte> rgba) {
    for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) {
        const unsigned a = std::to_integer<unsigned>(rgba[i + 3]);
        for (std::size_t k = 0; k < 3; ++k) {
            const unsigned c = std::to_integer<unsigned>(rgba[i + k]);
            rgba[i + k] = static_cast<std::byte>((c * a + 127) / 255);
        }
    }
}

void planDraws(const DrawList& list, int targetW, int targetH, OutputMode output, float sdrWhiteScale,
               const std::function<std::optional<PixelFormat>(TextureId)>& formatOf,
               std::vector<PlannedDraw>& out, bool effects) {
    out.clear();
    const float whiteScale = std::isfinite(sdrWhiteScale) && sdrWhiteScale > 0.f ? sdrWhiteScale : 1.f;
    out.reserve(list.commands.size());
    const std::uint64_t indexCount = list.indices.size();
    for (std::size_t ci = 0; ci < list.commands.size(); ++ci) {
        const DrawCmd& c = list.commands[ci];
        if (c.indexCount == 0) continue;
        // Composites (3c): skipped without effects, which draws the plain content (the draw.hpp
        // ordering contract); with effects, only those naming an entry of their kind draw.
        if (c.effect == Effect::Layer || c.effect == Effect::Backdrop) {
            if (!effects || c.ref == 0 || c.ref > list.layers.size()) continue;
            // As planEffects: a Backdrop names a backdrop entry and a Layer a layer.
            if (isBackdrop(list.layers[c.ref - 1u]) != (c.effect == Effect::Backdrop)) continue;
        }
        if (std::uint64_t{c.indexOffset} + c.indexCount > indexCount) continue;
        const auto sc = scissorFor(c.clip, targetW, targetH);
        if (!sc) continue;

        PlannedDraw d{};
        d.texture = kWhiteTexture;
        d.scissor = *sc;
        d.indexOffset = c.indexOffset;
        d.indexCount = c.indexCount;
        d.uniforms.output = static_cast<std::int32_t>(output);
        d.uniforms.params[2] = whiteScale;
        d.owner = c.layer;
        d.command = static_cast<std::uint32_t>(ci);
        d.filter = c.filter;

        std::optional<PixelFormat> fmt;
        if (c.effect == Effect::Textured || c.effect == Effect::SdfText) {
            // Unknown or Invalid textures skip the draw; only an explicit white texture id is the
            // built-in RGBA texture.
            if (c.texture == kWhiteTexture) fmt = formatOf(c.texture).value_or(PixelFormat::RGBA8);
            else if (c.texture != TextureId::Invalid) fmt = formatOf(c.texture);
            if (!fmt) continue;
            d.texture = c.texture;
        }
        switch (c.effect) {
            case Effect::Solid: d.uniforms.mode = static_cast<std::int32_t>(FragMode::Solid); break;
            case Effect::Textured:
                d.uniforms.mode = static_cast<std::int32_t>(
                    fmt && *fmt == PixelFormat::R8 ? FragMode::TextureCoverage : FragMode::TextureRGBA);
                break;
            case Effect::SdfText: d.uniforms.mode = static_cast<std::int32_t>(FragMode::Sdf); break;
            case Effect::Shadow: {
                d.uniforms.mode = static_cast<std::int32_t>(FragMode::Shadow);
                const Rect& s = c.shadowRect;
                d.uniforms.shadowRect[0] = s.x;
                d.uniforms.shadowRect[1] = s.y;
                d.uniforms.shadowRect[2] = s.x + s.w;
                d.uniforms.shadowRect[3] = s.y + s.h;
                const float radius = c.shadowParams.x, blur = c.shadowParams.y;
                d.uniforms.params[0] = radius > 0.f ? radius : 0.f;  // also maps NaN to 0
                d.uniforms.params[1] = blur > 0.f ? blur * 0.5f : 0.f;
                break;
            }
            case Effect::Layer:
            case Effect::Backdrop:
                // The renderer binds the layer's own textures and draws it with layer.frag.
                d.uniforms.mode =
                    static_cast<std::int32_t>(c.effect == Effect::Layer ? FragMode::Layer : FragMode::Backdrop);
                d.texture = TextureId::Invalid;
                d.layer = static_cast<std::uint16_t>(c.ref - 1u);
                break;
        }
        out.push_back(d);
    }
}

}  // namespace wb::detail
