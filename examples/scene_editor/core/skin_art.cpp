#include "core/skin_art.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <utility>
#include <vector>

namespace scene_editor {

namespace {

struct ButtonTone {
    wb::Color face, light, shade;
};

// Each texel of the art is two layout units.
constexpr float kArtDensity = 0.5f;

// An RGBA8 image drawn texel by texel.
struct Art {
    int w = 0, h = 0;
    std::vector<std::byte> px;

    Art(int width, int height) : w(width), h(height), px(static_cast<std::size_t>(width * height * 4)) {}

    void set(int x, int y, wb::Color c) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const auto i = static_cast<std::size_t>((y * w + x) * 4);
        px[i] = std::byte{c.r};
        px[i + 1] = std::byte{c.g};
        px[i + 2] = std::byte{c.b};
        px[i + 3] = std::byte{c.a};
    }
    void rect(int x, int y, int rw, int rh, wb::Color c) {
        for (int j = y; j < y + rh; ++j)
            for (int i = x; i < x + rw; ++i) set(i, j, c);
    }
    // A one-texel outline with the corners cut, filled with `fill`.
    void frame(int x, int y, int rw, int rh, wb::Color line, wb::Color fill) {
        rect(x + 1, y + 1, rw - 2, rh - 2, fill);
        rect(x + 1, y, rw - 2, 1, line);
        rect(x + 1, y + rh - 1, rw - 2, 1, line);
        rect(x, y + 1, 1, rh - 2, line);
        rect(x + rw - 1, y + 1, 1, rh - 2, line);
    }
    void disc(float cx, float cy, float r, wb::Color c) {
        for (int j = 0; j < h; ++j)
            for (int i = 0; i < w; ++i)
                if (std::hypot(static_cast<float>(i) + 0.5f - cx, static_cast<float>(j) + 0.5f - cy) <= r) set(i, j, c);
    }
};

constexpr wb::Color kInk{36, 22, 14, 255};
constexpr wb::Color kGold{232, 184, 72, 255};
constexpr wb::Color kGoldLight{255, 228, 140, 255};
constexpr wb::Color kGoldDark{156, 108, 36, 255};

// The face, lit edge and shaded edge of every button state, by row (plain, primary, danger) and
// column (normal, hover, pressed). The faces stay dark enough for the button's cream text to read
// on them, even under the hover shine.
constexpr std::array<std::array<ButtonTone, 3>, 3> kButtonTones{{
    {{{{102, 64, 30, 255}, {208, 160, 80, 255}, {70, 42, 20, 255}},
      {{114, 70, 32, 255}, {236, 190, 104, 255}, {80, 50, 24, 255}},
      {{82, 50, 24, 255}, {64, 38, 18, 255}, {114, 70, 32, 255}}}},
    {{{{34, 84, 52, 255}, {96, 170, 112, 255}, {20, 54, 34, 255}},
      {{40, 96, 58, 255}, {120, 200, 134, 255}, {24, 62, 38, 255}},
      {{26, 66, 42, 255}, {18, 46, 30, 255}, {40, 96, 58, 255}}}},
    {{{{136, 44, 38, 255}, {214, 104, 88, 255}, {84, 24, 24, 255}},
      {{150, 52, 44, 255}, {236, 130, 108, 255}, {96, 28, 28, 255}},
      {{104, 34, 30, 255}, {72, 20, 20, 255}, {150, 52, 44, 255}}}},
}};

// A button face: three states (normal, hover, pressed) side by side, 12 x 12 texels each, in
// three rows (the plain gold-and-bronze look, the primary green and the danger red).
Art buttonsArt() {
    constexpr auto& tones = kButtonTones;
    Art a(36, 36);
    for (int row = 0; row < 3; ++row)
        for (int s = 0; s < 3; ++s) {
            const ButtonTone& t = tones[static_cast<std::size_t>(row)][static_cast<std::size_t>(s)];
            const int x = s * 12, y = row * 12;
            a.frame(x, y, 12, 12, kInk, t.face);
            a.rect(x + 2, y + 1, 8, 1, t.light);  // the lit top edge
            a.rect(x + 1, y + 2, 1, 7, t.light);
            a.rect(x + 2, y + 9, 8, 2, t.shade);  // the shaded bottom edge
        }
    return a;
}

// A carved wooden panel with a gold rim, 12 x 12.
Art panelArt() {
    Art a(12, 12);
    a.frame(0, 0, 12, 12, kInk, {70, 46, 30, 255});
    a.frame(1, 1, 10, 10, kGoldDark, {70, 46, 30, 255});
    a.rect(3, 2, 6, 1, {96, 66, 42, 255});
    a.rect(2, 3, 1, 6, {96, 66, 42, 255});
    for (const auto [x, y] : std::array<std::pair<int, int>, 4>{{{1, 1}, {10, 1}, {1, 10}, {10, 10}}})
        a.set(x, y, kGold);  // rivets in the corners
    return a;
}

// A dark inset field, 8 x 8.
Art fieldArt() {
    Art a(8, 8);
    a.frame(0, 0, 8, 8, kInk, {30, 20, 16, 255});
    a.rect(1, 1, 6, 1, {16, 10, 8, 255});
    a.rect(1, 6, 6, 1, {92, 64, 40, 255});
    return a;
}

Art boxArt() {
    Art a(8, 8);
    a.frame(0, 0, 8, 8, kInk, {52, 34, 24, 255});
    a.rect(1, 1, 6, 1, {24, 14, 10, 255});
    a.rect(1, 6, 6, 1, kGoldDark);
    return a;
}

Art tickArt() {
    Art a(8, 8);
    constexpr std::array<std::pair<int, int>, 7> stroke{{{1, 4}, {2, 5}, {3, 6}, {4, 5}, {5, 4}, {6, 3}, {7, 2}}};
    for (const auto& [x, y] : stroke) {
        a.set(x, y, kGold);
        a.set(x, y - 1, kGoldLight);
    }
    return a;
}

// The groove and the fill are drawn on tracks only two texels tall (a slider's 4-unit track at
// two units per texel), where a one-texel slice leaves nothing but the top and bottom rows: so
// those rows carry the look. The groove is a dark line over a lit lower edge; the fill is gold
// from its light top to its darker bottom, bright against both the groove and the wood.
Art barArt() {
    Art a(8, 4);
    a.rect(0, 0, 8, 4, {28, 18, 12, 255});
    a.rect(0, 0, 8, 1, {14, 8, 6, 255});
    a.rect(0, 3, 8, 1, {138, 104, 64, 255});
    a.rect(0, 0, 1, 4, kInk);
    a.rect(7, 0, 1, 4, kInk);
    return a;
}

Art fillArt() {
    Art a(8, 4);
    a.rect(0, 0, 8, 4, kGold);
    a.rect(0, 0, 8, 1, kGoldLight);
    a.rect(0, 3, 8, 1, {200, 146, 52, 255});
    a.rect(0, 0, 1, 4, kGoldDark);
    a.rect(7, 0, 1, 4, kGoldDark);
    return a;
}

// A round gold knob with a dark rim and a highlight, lit from the top left.
Art knobArt() {
    Art a(8, 8);
    a.disc(4, 4, 4, kInk);
    a.disc(4, 4, 3.2f, kGold);
    a.disc(3.4f, 3.4f, 1.8f, kGoldLight);
    a.set(5, 6, kGoldDark);
    a.set(6, 5, kGoldDark);
    return a;
}

// A five-pointed star, 16 x 16, which every Image node shows.
Art starArt() {
    Art a(16, 16);
    constexpr float pi = 3.14159265f;
    std::array<std::pair<float, float>, 10> pts{};
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const float r = i % 2 == 0 ? 7.5f : 3.2f;
        const float ang = -pi / 2 + static_cast<float>(i) * pi / 5;
        pts[i] = {8 + r * std::cos(ang), 8 + r * std::sin(ang)};
    }
    // Even-odd fill of the outline polygon, with a darker rim.
    auto inside = [&](float px, float py, float shrink) {
        bool in = false;
        for (std::size_t i = 0, j = pts.size() - 1; i < pts.size(); j = i++) {
            const auto [xi, yi] = pts[i];
            const auto [xj, yj] = pts[j];
            const float xi2 = 8 + (xi - 8) * shrink, yi2 = 8 + (yi - 8) * shrink;
            const float xj2 = 8 + (xj - 8) * shrink, yj2 = 8 + (yj - 8) * shrink;
            if ((yi2 > py) != (yj2 > py) && px < (xj2 - xi2) * (py - yi2) / (yj2 - yi2) + xi2) in = !in;
        }
        return in;
    };
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) {
            const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
            if (!inside(px, py, 1.0f)) continue;
            a.set(x, y, !inside(px, py, 0.8f) ? kInk : py < 8 ? kGoldLight : kGold);
        }
    return a;
}

}  // namespace

wb::Color buttonFaceTone(int tag, int state) {
    return kButtonTones[static_cast<std::size_t>(tag)][static_cast<std::size_t>(state)].face;
}

SkinArt::SkinArt(wb::Context& ctx) {
    const std::array<std::pair<const char*, Art>, 9> art{{
        {"skin/buttons", buttonsArt()},
        {"skin/panel", panelArt()},
        {"skin/field", fieldArt()},
        {"skin/box", boxArt()},
        {"skin/tick", tickArt()},
        {"skin/bar", barArt()},
        {"skin/fill", fillArt()},
        {"skin/knob", knobArt()},
        {"icon/star", starArt()},
    }};
    for (const auto& [name, a] : art) {
        const wb::TextureId id = ctx.createTexture({a.w, a.h, wb::PixelFormat::RGBA8}, a.px);
        if (id == wb::TextureId::Invalid) throw std::runtime_error(std::string("cannot create ") + name);
        byName_[name] = {id, {static_cast<float>(a.w), static_cast<float>(a.h)}, kArtDensity};
    }
}

wb::TextureResolver SkinArt::resolver() const {
    return [this](std::string_view name) -> std::optional<wb::TextureRef> {
        const auto it = byName_.find(name);
        if (it == byName_.end()) return std::nullopt;
        return wb::TextureRef{.texture = it->second.id, .textureSize = it->second.size, .density = it->second.density};
    };
}

std::string skinThemePath() { return std::string(WB_SCENE_EDITOR_ASSETS) + "/scene_skin.wbtheme"; }

}  // namespace scene_editor
