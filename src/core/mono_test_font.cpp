#include "widgetbox/font.hpp"

#include <cstddef>

namespace wb {

namespace {
std::size_t codePoints(std::string_view s) {
    std::size_t n = 0;
    for (char c : s)
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++n;
    return n;
}
}  // namespace

Size MonoTestFont::measure(std::string_view utf8, std::string_view, float size, float) {
    return {static_cast<float>(codePoints(utf8)) * 0.6f * size, 1.2f * size};
}

GlyphRun MonoTestFont::shape(std::string_view utf8, std::string_view family, float size, float scale) {
    GlyphRun run;
    run.atlas = TextureId{1};
    run.effect = Effect::Textured;
    run.size = measure(utf8, family, size, scale);
    std::size_t n = codePoints(utf8);
    for (std::size_t i = 0; i < n; ++i) {
        run.dst.push_back({static_cast<float>(i) * 0.6f * size, 0, 0.6f * size, 1.2f * size});
        run.uv.push_back({0, 0, 1, 1});
    }
    return run;
}

}  // namespace wb
