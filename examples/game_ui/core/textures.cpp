#include "core/textures.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <cmath>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace game {
namespace {

struct Rgba {
    float r, g, b, a = 1;
};

// A straight-alpha RGBA8 canvas with "over" compositing and antialiased shape fills.
class Image {
public:
    Image(int w, int h) : w_(w), h_(h), px_(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0) {}

    int width() const { return w_; }
    const std::vector<std::uint8_t>& pixels() const { return px_; }
    std::vector<std::uint8_t> take() { return std::move(px_); }

    // Composites `c` at (x, y) with coverage `cov` (0 to 1) over what is there.
    void blend(int x, int y, Rgba c, float cov = 1) {
        if (x < 0 || y < 0 || x >= w_ || y >= h_) return;
        const float sa = std::clamp(c.a * cov, 0.f, 1.f);
        if (sa <= 0) return;
        std::uint8_t* p = &px_[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w_) + static_cast<std::size_t>(x)) * 4];
        const float da = p[3] / 255.f;
        const float oa = sa + da * (1 - sa);
        const float src[3] = {c.r, c.g, c.b};
        for (int i = 0; i < 3; ++i) {
            const float d = p[i] / 255.f;
            p[i] = to8((src[i] * sa + d * da * (1 - sa)) / oa);
        }
        p[3] = to8(oa);
    }

    // Fills every pixel whose centre has signed distance `sd(x, y)` < 0 (negative inside), with
    // a one-texel antialiased edge. `colour(x, y)` picks the colour.
    template <class Sd, class Col>
    void fill(int x0, int y0, int x1, int y1, Sd sd, Col colour) {
        for (int y = std::max(0, y0); y < std::min(h_, y1); ++y)
            for (int x = std::max(0, x0); x < std::min(w_, x1); ++x) {
                const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                const float cov = std::clamp(0.5f - sd(px, py), 0.f, 1.f);
                if (cov > 0) blend(x, y, colour(px, py), cov);
            }
    }

    // Clears a disc to transparent (a hole).
    void erase(float cx, float cy, float r) {
        for (int y = std::max(0, static_cast<int>(cy - r) - 1); y < std::min(h_, static_cast<int>(cy + r) + 2); ++y)
            for (int x = std::max(0, static_cast<int>(cx - r) - 1); x < std::min(w_, static_cast<int>(cx + r) + 2); ++x) {
                const float cov = std::clamp(0.5f - (std::hypot(static_cast<float>(x) + 0.5f - cx, static_cast<float>(y) + 0.5f - cy) - r), 0.f, 1.f);
                std::uint8_t* p = &px_[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w_) + static_cast<std::size_t>(x)) * 4];
                p[3] = static_cast<std::uint8_t>(std::lround(p[3] * (1 - cov)));
            }
    }
    void disc(float cx, float cy, float r, Rgba c) {
        fill(
            static_cast<int>(cx - r) - 1, static_cast<int>(cy - r) - 1, static_cast<int>(cx + r) + 2,
            static_cast<int>(cy + r) + 2, [=](float x, float y) { return std::hypot(x - cx, y - cy) - r; },
            [=](float, float) { return c; });
    }
    void box(float x0, float y0, float x1, float y1, Rgba c) {
        fill(
            static_cast<int>(x0) - 1, static_cast<int>(y0) - 1, static_cast<int>(x1) + 2, static_cast<int>(y1) + 2,
            [=](float x, float y) { return std::max({x0 - x, x - x1, y0 - y, y - y1}); },
            [=](float, float) { return c; });
    }
    // A segment with round ends and the given thickness.
    void seg(float ax, float ay, float bx, float by, float thick, Rgba c) {
        const float dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
        fill(
            static_cast<int>(std::min(ax, bx) - thick) - 1, static_cast<int>(std::min(ay, by) - thick) - 1,
            static_cast<int>(std::max(ax, bx) + thick) + 2, static_cast<int>(std::max(ay, by) + thick) + 2,
            [=](float x, float y) {
                const float t = len2 > 0 ? std::clamp(((x - ax) * dx + (y - ay) * dy) / len2, 0.f, 1.f) : 0.f;
                return std::hypot(x - (ax + t * dx), y - (ay + t * dy)) - thick / 2;
            },
            [=](float, float) { return c; });
    }
    // A convex polygon, listed clockwise or anticlockwise.
    void poly(std::span<const std::array<float, 2>> v, Rgba c) {
        float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f, area = 0;
        for (std::size_t i = 0; i < v.size(); ++i) {
            const auto& p = v[i];
            const auto& q = v[(i + 1) % v.size()];
            minx = std::min(minx, p[0]);
            maxx = std::max(maxx, p[0]);
            miny = std::min(miny, p[1]);
            maxy = std::max(maxy, p[1]);
            area += p[0] * q[1] - q[0] * p[1];
        }
        const float sign = area < 0 ? -1.f : 1.f;
        fill(
            static_cast<int>(minx) - 1, static_cast<int>(miny) - 1, static_cast<int>(maxx) + 2,
            static_cast<int>(maxy) + 2,
            [&](float x, float y) {
                float worst = -1e9f;
                for (std::size_t i = 0; i < v.size(); ++i) {
                    const auto& p = v[i];
                    const auto& q = v[(i + 1) % v.size()];
                    const float ex = q[0] - p[0], ey = q[1] - p[1];
                    const float len = std::hypot(ex, ey);
                    // Positive outside the edge.
                    worst = std::max(worst, sign * -(ex * (y - p[1]) - ey * (x - p[0])) / len);
                }
                return worst;
            },
            [=](float, float) { return c; });
    }

private:
    static std::uint8_t to8(float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.f, 1.f) * 255.f)); }
    int w_, h_;
    std::vector<std::uint8_t> px_;
};

Rgba rgb(int r, int g, int b, float a = 1) { return {r / 255.f, g / 255.f, b / 255.f, a}; }
Rgba mix(Rgba a, Rgba b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

// The signed distance to a rounded rectangle {0, 0, w, h} with corner radius r.
float roundedSd(float x, float y, float w, float h, float r) {
    const float qx = std::abs(x - w / 2) - (w / 2 - r), qy = std::abs(y - h / 2) - (h / 2 - r);
    return std::hypot(std::max(qx, 0.f), std::max(qy, 0.f)) + std::min(std::max(qx, qy), 0.f) - r;
}

// A 48 x 48 rounded, bevelled plate: a vertical gradient from `top` to `bottom`, a light edge on
// the upper left and a dark one on the lower right, and a dark outline.
Image plate(Rgba top, Rgba bottom, Rgba outline) {
    constexpr int n = 48;
    constexpr float radius = 10;
    Image img(n, n);
    img.fill(
        0, 0, n, n, [](float x, float y) { return roundedSd(x, y, n, n, radius); },
        [&](float x, float y) {
            const float t = y / n;
            Rgba c = mix(top, bottom, t);
            const float d = -roundedSd(x, y, n, n, radius);  // depth inside the outline
            if (d < 1.5f) return outline;
            if (d < 3.5f) {
                // The bevel: lit where the edge faces up-left, shaded where it faces down-right.
                const float lit = (n - x - y) / n;  // > 0 toward the upper left
                return lit > 0 ? mix(c, rgb(255, 255, 255), 0.30f) : mix(c, rgb(0, 0, 0), 0.30f);
            }
            return c;
        });
    return img;
}

Image focusRing() {
    constexpr int n = 48;
    constexpr float radius = 10;
    Image img(n, n);
    img.fill(
        0, 0, n, n, [](float x, float y) { return roundedSd(x, y, n, n, radius); },
        [](float x, float y) {
            const float d = -roundedSd(x, y, n, n, radius);
            // A bright 2-texel core at the edge and a soft falloff inward.
            if (d < 2.5f) return rgb(255, 232, 150, 1.f);
            return rgb(255, 214, 90, std::max(0.f, 0.55f * (1 - (d - 2.5f) / 6.f)));
        });
    return img;
}

Image slotArt() {
    constexpr int n = 64;
    Image img(n, n);
    img.fill(
        0, 0, n, n, [](float x, float y) { return roundedSd(x, y, n, n, 8); },
        [](float x, float y) {
            const float d = -roundedSd(x, y, n, n, 8);
            if (d < 1.5f) return rgb(12, 14, 20);
            // An inner shadow along the top and left, a lit rim along the bottom and right.
            if (d < 3.5f) return (x + y < n) ? rgb(8, 9, 14) : rgb(70, 82, 104);
            return mix(rgb(28, 33, 44), rgb(40, 47, 61), y / n);
        });
    return img;
}

// ---- Items ----

constexpr int kIcon = 32;

void sword(Image& g, float ox) {
    g.seg(ox + 24, 8, ox + 12, 20, 4.5f, rgb(226, 232, 240));
    g.seg(ox + 24, 8, ox + 14, 18, 1.5f, rgb(255, 255, 255));
    g.seg(ox + 25.5f, 6.5f, ox + 27, 5, 3, rgb(226, 232, 240));
    g.seg(ox + 8.5f, 17.5f, ox + 17.5f, 24.5f, 3, rgb(212, 160, 40));
    g.seg(ox + 10, 22, ox + 6, 26, 3.5f, rgb(112, 70, 36));
    g.disc(ox + 5.5f, 26.5f, 2.5f, rgb(212, 160, 40));
}
void shield(Image& g, float ox) {
    const std::array<std::array<float, 2>, 5> o{{{ox + 5, 5}, {ox + 27, 5}, {ox + 27, 16}, {ox + 16, 28}, {ox + 5, 16}}};
    g.poly(o, rgb(30, 36, 52));
    const std::array<std::array<float, 2>, 5> i{{{ox + 7, 7}, {ox + 25, 7}, {ox + 25, 15.5f}, {ox + 16, 25.5f}, {ox + 7, 15.5f}}};
    g.poly(i, rgb(54, 104, 190));
    g.box(ox + 15, 7, ox + 17, 24, rgb(240, 200, 70));
    g.box(ox + 7, 12, ox + 25, 14, rgb(240, 200, 70));
    g.disc(ox + 16, 13, 3, rgb(255, 232, 140));
}
void potion(Image& g, float ox) {
    g.box(ox + 12.5f, 5, ox + 19.5f, 9, rgb(150, 98, 52));
    g.box(ox + 13, 9, ox + 19, 15, rgb(190, 214, 232, 0.85f));
    g.disc(ox + 16, 21, 8.5f, rgb(190, 214, 232, 0.9f));
    g.disc(ox + 16, 21.5f, 7, rgb(214, 42, 70));
    g.box(ox + 13, 15, ox + 19, 17, rgb(214, 42, 70));
    g.disc(ox + 13, 19, 2, rgb(255, 160, 176));
}
void gem(Image& g, float ox) {
    const std::array<std::array<float, 2>, 6> o{{{ox + 9, 7}, {ox + 23, 7}, {ox + 28, 13}, {ox + 16, 28}, {ox + 4, 13}, {ox + 4, 12.9f}}};
    g.poly(o, rgb(40, 170, 220));
    const std::array<std::array<float, 2>, 3> l{{{ox + 4, 13}, {ox + 16, 13}, {ox + 16, 28}}};
    g.poly(l, rgb(24, 118, 176));
    const std::array<std::array<float, 2>, 4> t{{{ox + 9, 7}, {ox + 23, 7}, {ox + 20, 13}, {ox + 12, 13}}};
    g.poly(t, rgb(150, 232, 255));
    g.seg(ox + 4, 13, ox + 28, 13, 1, rgb(220, 248, 255));
}
void key(Image& g, float ox) {
    g.disc(ox + 11, 11, 7, rgb(236, 190, 60));
    g.erase(ox + 11, 11, 3.2f);
    g.seg(ox + 15, 15, ox + 26, 26, 3.5f, rgb(236, 190, 60));
    g.seg(ox + 21, 21, ox + 24.5f, 17.5f, 3, rgb(236, 190, 60));
    g.seg(ox + 24, 24, ox + 27.5f, 20.5f, 3, rgb(236, 190, 60));
}
void scroll(Image& g, float ox) {
    g.box(ox + 7, 8, ox + 25, 24, rgb(236, 220, 176));
    g.box(ox + 7, 22, ox + 25, 24, rgb(200, 178, 126));
    g.disc(ox + 7, 16, 4.5f, rgb(214, 190, 138));
    g.disc(ox + 25, 16, 4.5f, rgb(214, 190, 138));
    g.disc(ox + 7, 16, 2, rgb(150, 112, 70));
    g.disc(ox + 25, 16, 2, rgb(150, 112, 70));
    for (int i = 0; i < 3; ++i) g.box(ox + 11, 11.f + 3.f * static_cast<float>(i), ox + 21, 12.f + 3.f * static_cast<float>(i), rgb(110, 76, 44));
}
void bow(Image& g, float ox) {
    constexpr int segs = 10;
    float px = 0, py = 0;
    for (int i = 0; i <= segs; ++i) {
        const float a = -1.15f + 2.3f * static_cast<float>(i) / segs;
        const float x = ox + 8 + 12 * std::cos(a), y = 16 + 12 * std::sin(a);
        if (i > 0) g.seg(px, py, x, y, 3, rgb(150, 98, 52));
        px = x;
        py = y;
    }
    g.seg(ox + 8 + 12 * std::cos(-1.15f), 16 + 12 * std::sin(-1.15f), ox + 8 + 12 * std::cos(1.15f),
          16 + 12 * std::sin(1.15f), 1, rgb(232, 232, 232));
    g.seg(ox + 7, 16, ox + 27, 16, 1.5f, rgb(190, 190, 200));
    const std::array<std::array<float, 2>, 3> head{{{ox + 29, 16}, {ox + 24, 13}, {ox + 24, 19}}};
    g.poly(head, rgb(210, 214, 224));
}
void coinIcon(Image& g, float ox) {
    g.disc(ox + 16, 16, 11.5f, rgb(176, 120, 20));
    g.disc(ox + 16, 16, 10, rgb(250, 202, 56));
    g.disc(ox + 16, 16, 7, rgb(224, 164, 28));
    g.disc(ox + 16, 16, 6, rgb(252, 218, 98));
    g.box(ox + 15, 11, ox + 17, 21, rgb(176, 120, 20));
}

Image itemAtlas() {
    Image g(kIcon * 8, kIcon);
    constexpr void (*draw[8])(Image&, float) = {sword, shield, potion, gem, key, scroll, bow, coinIcon};
    for (int i = 0; i < 8; ++i) draw[i](g, static_cast<float>(i * kIcon));
    return g;
}

// ---- Coin flipbook: a coin spinning about its vertical axis ----

Image coinFlipbook() {
    Image g(kIcon * 8, kIcon);
    for (int f = 0; f < 8; ++f) {
        const float ox = static_cast<float>(f * kIcon);
        const float phi = 3.14159265f * 2 * static_cast<float>(f) / 8;
        const float squash = std::max(std::abs(std::cos(phi)), 0.12f);
        const float rx = 12 * squash;
        const float shade = 0.5f + 0.5f * std::cos(phi);  // the face turned toward the light
        auto ellipse = [&](float ax, float ay, Rgba c) {
            g.fill(
                static_cast<int>(ox + 16 - ax) - 1, static_cast<int>(16 - ay) - 1, static_cast<int>(ox + 16 + ax) + 2,
                static_cast<int>(16 + ay) + 2,
                [=](float x, float y) {
                    const float u = (x - ox - 16) / std::max(ax, 0.01f), v = (y - 16) / ay;
                    return (std::hypot(u, v) - 1) * std::min(ax, ay);
                },
                [=](float, float) { return c; });
        };
        ellipse(rx, 12, rgb(150, 100, 14));  // the rim
        ellipse(std::max(rx - 1.5f, 0.f), 10.5f, mix(rgb(214, 156, 28), rgb(252, 214, 84), shade));
        if (rx > 5) {
            ellipse(rx * 0.62f, 7, mix(rgb(190, 132, 22), rgb(244, 196, 66), shade));
            g.box(ox + 16 - 1.f * squash, 11, ox + 16 + 1.f * squash, 21, rgb(166, 112, 18));
        }
    }
    return g;
}

// ---- Map ----

Image mapArt(const GameWorld& world) {
    constexpr int n = 256;
    constexpr float scale = n / 40.f;  // texels per metre
    Image g(n, n);
    g.box(0, 0, n, n, rgb(58, 92, 62));
    // A one-metre checker and 5 m grid lines.
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const int cx = static_cast<int>(static_cast<float>(x) / scale), cy = static_cast<int>(static_cast<float>(y) / scale);
            if (((cx + cy) & 1) != 0) g.blend(x, y, rgb(0, 0, 0), 0.06f);
        }
    for (int i = 0; i <= 8; ++i) {
        const float p = static_cast<float>(i) * 5 * scale;
        g.box(p - 0.5f, 0, p + 0.5f, n, rgb(30, 54, 36, 0.8f));
        g.box(0, p - 0.5f, n, p + 0.5f, rgb(30, 54, 36, 0.8f));
    }
    auto toTex = [&](float metres) { return (metres + GameWorld::kGroundHalf) * scale; };
    for (const Obstacle& o : world.obstacles()) {
        const float x0 = toTex(o.centre.x - o.halfExtents.x), x1 = toTex(o.centre.x + o.halfExtents.x);
        const float y0 = toTex(o.centre.z - o.halfExtents.z), y1 = toTex(o.centre.z + o.halfExtents.z);
        if (o.pillar) {
            g.box(x0 - 1, y0 - 1, x1 + 1, y1 + 1, rgb(24, 26, 32));
            g.box(x0, y0, x1, y1, rgb(150, 156, 170));
            g.box(x0 + 2, y0 + 2, x1 - 2, y1 - 2, rgb(200, 206, 220));
        } else {
            g.box(x0 - 1, y0 - 1, x1 + 1, y1 + 1, rgb(60, 36, 16));
            g.box(x0, y0, x1, y1, rgb(176, 120, 64));
            g.seg(x0 + 1, y0 + 1, x1 - 1, y1 - 1, 1.5f, rgb(120, 78, 38));
            g.seg(x0 + 1, y1 - 1, x1 - 1, y0 + 1, 1.5f, rgb(120, 78, 38));
        }
    }
    // The ground's edge.
    g.box(0, 0, n, 2, rgb(20, 30, 24));
    g.box(0, n - 2, n, n, rgb(20, 30, 24));
    g.box(0, 0, 2, n, rgb(20, 30, 24));
    g.box(n - 2, 0, n, n, rgb(20, 30, 24));
    return g;
}

}  // namespace

std::vector<std::uint8_t> itemAtlasPixels() {
    return itemAtlas().take();
}

std::vector<std::uint8_t> mapPixels(const GameWorld& world) { return mapArt(world).take(); }

GameTextures GameTextures::create(wb::Context& ctx, const GameWorld& world) {
    GameTextures t;
    struct Gen {
        const char* name;
        int w, h;
        std::vector<std::uint8_t> px;
    };
    Gen gens[7] = {
        {"game/panel", 48, 48, plate(rgb(52, 62, 84), rgb(30, 36, 52), rgb(12, 14, 22)).take()},
        {"game/button", 48, 48, plate(rgb(96, 126, 178), rgb(52, 74, 122), rgb(12, 16, 30)).take()},
        {"game/button-focus", 48, 48, focusRing().take()},
        {"game/slot", 64, 64, slotArt().take()},
        {"game/items", 256, 32, itemAtlasPixels()},
        {"game/coin", 256, 32, coinFlipbook().take()},
        {"game/map", 256, 256, mapPixels(world)},
    };
    for (std::size_t i = 0; i < 7; ++i) {
        Gen& g = gens[i];
        const wb::TextureId id = ctx.createTexture({g.w, g.h, wb::PixelFormat::RGBA8}, std::as_bytes(std::span(g.px)));
        if (id == wb::TextureId::Invalid) throw std::runtime_error(std::string("cannot create texture ") + g.name);
        t.table_[i] = {g.name, id, {static_cast<float>(g.w), static_cast<float>(g.h)}};
        if (i == 4) t.items_ = id;
        if (i == 6) t.map_ = id;
    }
    return t;
}

wb::TextureResolver GameTextures::resolver() const {
    return [table = table_](std::string_view name) -> std::optional<wb::TextureRef> {
        for (const Entry& e : table)
            if (name == e.name) return wb::TextureRef{.texture = e.id, .textureSize = e.size, .density = 1};
        return std::nullopt;
    };
}

wb::Rect GameTextures::itemUv(int index) const {
    const int i = std::clamp(index, 0, kItems - 1);
    return {static_cast<float>(i) / kItems, 0, 1.f / kItems, 1};
}

}  // namespace game
