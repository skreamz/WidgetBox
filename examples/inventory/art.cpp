#include "art.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>

namespace inventory::art {

Image::Image(int width, int height) : w(width), h(height), px(static_cast<std::size_t>(width * height * 4)) {}

wb::Color Image::at(int x, int y) const {
    if (x < 0 || y < 0 || x >= w || y >= h) return {0, 0, 0, 0};
    const auto i = static_cast<std::size_t>((y * w + x) * 4);
    return {static_cast<std::uint8_t>(px[i]), static_cast<std::uint8_t>(px[i + 1]), static_cast<std::uint8_t>(px[i + 2]),
            static_cast<std::uint8_t>(px[i + 3])};
}

void Image::set(int x, int y, wb::Color c) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    const auto i = static_cast<std::size_t>((y * w + x) * 4);
    px[i] = std::byte{c.r};
    px[i + 1] = std::byte{c.g};
    px[i + 2] = std::byte{c.b};
    px[i + 3] = std::byte{c.a};
}

namespace {

constexpr wb::Color kInk{22, 15, 12, 255};
constexpr wb::Color kWhite{255, 255, 255, 255};
constexpr wb::Color kBlack{0, 0, 0, 255};
constexpr wb::Color kWood{107, 74, 47, 255};
constexpr wb::Color kGold{201, 165, 74, 255};

wb::Color shade(wb::Color c, float t) { return t >= 0 ? wb::lerp(c, kWhite, t) : wb::lerp(c, kBlack, -t); }

wb::Color opaque(wb::Color c) {
    c.a = 255;
    return c;
}

struct Pt {
    float x, y;
};

// A texel canvas with the drawing calls the art needs. Shapes test texel centres.
struct Canvas : Image {
    using Image::Image;

    void rect(int x, int y, int rw, int rh, wb::Color c) {
        for (int j = y; j < y + rh; ++j)
            for (int i = x; i < x + rw; ++i) set(i, j, c);
    }
    template <class F>
    void fill(F inside, wb::Color c) {
        for (int j = 0; j < h; ++j)
            for (int i = 0; i < w; ++i)
                if (inside(static_cast<float>(i) + 0.5f, static_cast<float>(j) + 0.5f)) set(i, j, c);
    }
    void disc(float cx, float cy, float r, wb::Color c) {
        fill([=](float x, float y) { return std::hypot(x - cx, y - cy) <= r; }, c);
    }
    void ring(float cx, float cy, float r, float width, wb::Color c) {
        fill([=](float x, float y) { return std::abs(std::hypot(x - cx, y - cy) - r) <= width * 0.5f; }, c);
    }
    void ellipse(float cx, float cy, float rx, float ry, wb::Color c) {
        fill([=](float x, float y) { return (x - cx) * (x - cx) / (rx * rx) + (y - cy) * (y - cy) / (ry * ry) <= 1; }, c);
    }
    // A segment `width` thick (texel centres within width / 2 of it).
    void line(Pt a, Pt b, float width, wb::Color c) {
        fill(
            [=](float x, float y) {
                const float dx = b.x - a.x, dy = b.y - a.y;
                const float len2 = dx * dx + dy * dy;
                const float t = len2 > 0 ? std::clamp(((x - a.x) * dx + (y - a.y) * dy) / len2, 0.f, 1.f) : 0.f;
                return std::hypot(x - (a.x + t * dx), y - (a.y + t * dy)) <= width * 0.5f;
            },
            c);
    }
    // A polygon (even-odd rule).
    void poly(std::span<const Pt> pts, wb::Color c) {
        fill(
            [pts](float x, float y) {
                bool in = false;
                for (std::size_t i = 0, j = pts.size() - 1; i < pts.size(); j = i++)
                    if ((pts[i].y > y) != (pts[j].y > y) &&
                        x < (pts[j].x - pts[i].x) * (y - pts[i].y) / (pts[j].y - pts[i].y) + pts[i].x)
                        in = !in;
                return in;
            },
            c);
    }
    void poly(std::initializer_list<Pt> pts, wb::Color c) { poly(std::span<const Pt>(pts.begin(), pts.size()), c); }

    bool solid(int x, int y) const { return at(x, y).a > 0; }

    // Pixel-art shading of everything drawn so far: texels on a top or left edge lighten, on a
    // bottom or right edge darken; then a one-texel ink outline around the shape.
    void finish(wb::Color ink = kInk) {
        const Image before = *this;
        const auto open = [&before](int x, int y) { return before.at(x, y).a == 0; };
        for (int j = 0; j < h; ++j)
            for (int i = 0; i < w; ++i) {
                const wb::Color c = before.at(i, j);
                if (c.a == 0) continue;
                const bool lit = open(i, j - 1) || open(i - 1, j);
                const bool dark = open(i, j + 1) || open(i + 1, j);
                if (lit && !dark) set(i, j, shade(c, 0.28f));
                else if (dark && !lit) set(i, j, shade(c, -0.3f));
            }
        const Image shaded = *this;
        for (int j = 0; j < h; ++j)
            for (int i = 0; i < w; ++i)
                if (shaded.at(i, j).a == 0 &&
                    (shaded.at(i - 1, j).a > 0 || shaded.at(i + 1, j).a > 0 || shaded.at(i, j - 1).a > 0 ||
                     shaded.at(i, j + 1).a > 0))
                    set(i, j, ink);
    }
};

// --- Icons ---------------------------------------------------------------------------------

void drawKind(Canvas& c, Kind k, wb::Color p, wb::Color a) {
    const wb::Color light = shade(p, 0.35f), dark = shade(p, -0.4f);
    const wb::Color accentDark = shade(a, -0.35f);
    switch (k) {
    case Kind::Sword:
        c.line({7, 16}, {20.5f, 2.5f}, 3.2f, p);
        c.line({9, 14}, {19.5f, 3.5f}, 0.9f, light);
        c.line({4, 13}, {10, 19}, 2.4f, accentDark);
        c.line({3, 20}, {6, 17}, 2.2f, kWood);
        c.disc(2.6f, 21.4f, 1.7f, a);
        break;
    case Kind::Axe:
        c.line({4, 21}, {16, 7}, 2.2f, kWood);
        c.poly({{12, 4}, {18, 1.5f}, {21.5f, 8}, {18.5f, 12}, {14, 9}}, p);
        c.line({18.5f, 2.5f}, {21, 8.5f}, 1.0f, light);
        c.line({12.5f, 9}, {15.5f, 6}, 2.6f, a);
        break;
    case Kind::Staff:
        c.line({4, 21.5f}, {16.5f, 7}, 2.0f, p);
        c.disc(18.5f, 5.5f, 3.9f, dark);
        c.disc(18.5f, 5.5f, 2.6f, a);
        c.set(17, 4, shade(a, 0.7f));
        c.line({6, 18}, {8, 16}, 2.4f, shade(a, -0.1f));
        break;
    case Kind::Bow:
        c.fill(
            [](float x, float y) {
                const float d = std::hypot(x - 5, y - 12);
                const float ang = std::atan2(y - 12, x - 5);
                return std::abs(d - 10.5f) <= 1.1f && std::abs(ang) < 1.25f;
            },
            p);
        c.line({8.4f, 2.6f}, {8.4f, 21.4f}, 0.8f, shade(a, 0.5f));
        c.rect(14, 10, 2, 4, a);
        break;
    case Kind::Dagger:
        c.line({9, 14}, {19.5f, 3.5f}, 2.6f, p);
        c.line({10.5f, 12.5f}, {18.5f, 4.5f}, 0.8f, light);
        c.line({6.5f, 11}, {12, 16.5f}, 2.2f, a);
        c.line({5, 18.5f}, {8, 15.5f}, 2.0f, kWood);
        c.disc(4.2f, 19.3f, 1.4f, a);
        break;
    case Kind::Shield:
        c.poly({{4, 3}, {20, 3}, {20, 11}, {12, 21.5f}, {4, 11}}, p);
        c.rect(11, 5, 2, 13, a);
        c.rect(6, 8, 12, 2, a);
        c.disc(12, 9, 1.8f, shade(a, 0.5f));
        break;
    case Kind::Tome:
        c.rect(5, 4, 14, 16, p);
        c.rect(6, 19, 13, 2, wb::Color{232, 220, 190, 255});
        c.rect(5, 4, 2, 17, dark);
        c.disc(12.5f, 11.5f, 2.4f, a);
        c.rect(16, 5, 2, 2, a);
        c.rect(16, 16, 2, 2, a);
        break;
    case Kind::Helm:
        c.poly({{5, 19}, {5, 10}, {8, 5}, {12, 4}, {16, 5}, {19, 10}, {19, 19}}, p);
        c.rect(7, 11, 10, 2, kInk);
        c.rect(11, 13, 2, 4, dark);
        c.line({12, 1.5f}, {12, 5}, 2.0f, a);
        break;
    case Kind::Hood:
        c.poly({{4.5f, 21}, {6, 9}, {9, 4}, {12, 3}, {15, 4}, {18, 9}, {19.5f, 21}}, p);
        c.poly({{9, 21}, {9, 12.5f}, {12, 9.5f}, {15, 12.5f}, {15, 21}}, wb::Color{28, 22, 26, 255});
        c.line({9, 12.5f}, {12, 9.5f}, 1.0f, a);
        c.line({12, 9.5f}, {15, 12.5f}, 1.0f, a);
        break;
    case Kind::Amulet:
        c.line({5, 2.5f}, {12, 12}, 1.1f, p);
        c.line({19, 2.5f}, {12, 12}, 1.1f, p);
        c.poly({{12, 10.5f}, {16.5f, 15}, {12, 21.5f}, {7.5f, 15}}, p);
        c.poly({{12, 12}, {15, 15}, {12, 19.5f}, {9, 15}}, a);
        c.set(11, 14, shade(a, 0.7f));
        break;
    case Kind::Cuirass:
        c.poly({{3.5f, 6}, {8, 3.5f}, {10, 6}, {14, 6}, {16, 3.5f}, {20.5f, 6}, {20.5f, 12}, {18, 13}, {18, 20.5f},
                {6, 20.5f}, {6, 13}, {3.5f, 12}},
               p);
        c.rect(6, 16, 12, 2, a);
        c.rect(11, 7, 2, 9, shade(p, 0.2f));
        break;
    case Kind::Robe:
        c.poly({{8, 3}, {16, 3}, {18, 8}, {21, 21}, {3, 21}, {6, 8}}, p);
        c.line({9, 3.5f}, {12, 8}, 1.3f, a);
        c.line({15, 3.5f}, {12, 8}, 1.3f, a);
        c.rect(7, 11, 10, 2, a);
        c.rect(11, 13, 2, 8, dark);
        break;
    case Kind::Gloves:
        c.poly({{6, 21}, {6, 12}, {4.5f, 8}, {6.5f, 7}, {8, 10}, {8, 4}, {10, 4}, {10, 9}, {11, 3}, {13, 3}, {13, 9},
                {14, 4}, {16, 4}, {16, 10}, {18, 8}, {19.5f, 9.5f}, {17, 15}, {17, 21}},
               p);
        c.rect(6, 18, 11, 3, a);
        break;
    case Kind::Greaves:
        c.poly({{5, 3}, {19, 3}, {19, 8}, {16.5f, 21}, {13, 21}, {12, 10}, {11, 21}, {7.5f, 21}, {5, 8}}, p);
        c.rect(5, 3, 14, 3, a);
        c.disc(8.5f, 12, 1.5f, light);
        c.disc(15.5f, 12, 1.5f, light);
        break;
    case Kind::Boots:
        c.poly({{7, 3}, {14, 3}, {14, 14}, {19, 15}, {21, 17}, {21, 20}, {7, 20}}, p);
        c.rect(7, 3, 7, 3, a);
        c.rect(7, 19, 14, 2, dark);
        break;
    case Kind::Ring:
        c.ring(12, 14.5f, 5.4f, 2.3f, p);
        c.disc(12, 7.5f, 3.0f, opaque(dark));
        c.disc(12, 7.5f, 2.2f, a);
        c.set(11, 6, shade(a, 0.7f));
        break;
    case Kind::Potion: {
        c.disc(12, 15, 6.6f, p);
        c.fill([](float x, float y) { return y > 13 && std::hypot(x - 12, y - 15) <= 5.6f; }, a);
        c.rect(10, 4, 4, 6, p);
        c.rect(10, 2, 4, 2, kWood);
        c.set(9, 12, kWhite);
        c.set(9, 13, shade(p, 0.6f));
        break;
    }
    case Kind::Elixir:
        c.rect(8, 7, 8, 13, p);
        c.rect(9, 10, 6, 9, a);
        c.rect(10, 4, 4, 3, p);
        c.rect(9, 2, 6, 2, kGold);
        c.rect(7, 20, 10, 2, kGold);
        c.set(10, 11, shade(a, 0.7f));
        break;
    case Kind::Scroll:
        c.rect(5, 7, 14, 11, p);
        c.rect(3, 5, 3, 15, shade(p, -0.25f));
        c.rect(18, 5, 3, 15, shade(p, -0.25f));
        c.rect(8, 9, 8, 1, shade(p, -0.5f));
        c.rect(8, 11, 6, 1, shade(p, -0.5f));
        c.disc(12, 15.5f, 2.0f, a);
        break;
    case Kind::Bread:
        c.ellipse(12, 13, 8.5f, 5.8f, p);
        c.line({8, 10}, {10, 15}, 1.0f, shade(a, 0.1f));
        c.line({12, 9}, {14, 15}, 1.0f, shade(a, 0.1f));
        c.line({16, 10}, {17.5f, 14}, 1.0f, shade(a, 0.1f));
        break;
    case Kind::Gem:
        c.poly({{12, 3}, {19.5f, 9}, {12, 21.5f}, {4.5f, 9}}, p);
        c.poly({{8, 9}, {12, 4.5f}, {16, 9}}, light);
        c.line({12, 9}, {12, 19}, 1.0f, a);
        c.line({7, 9.5f}, {17, 9.5f}, 0.8f, a);
        break;
    case Kind::Ore:
        c.poly({{3.5f, 16}, {6, 9}, {11, 5.5f}, {17, 7}, {20.5f, 12}, {19, 19.5f}, {9, 20.5f}}, p);
        c.rect(8, 10, 2, 2, a);
        c.rect(14, 9, 2, 2, a);
        c.rect(12, 15, 3, 2, a);
        c.rect(6, 15, 2, 1, a);
        break;
    case Kind::Herb:
        c.line({12, 21.5f}, {12, 10}, 1.3f, dark);
        c.line({12, 16}, {8, 11}, 1.1f, dark);
        c.line({12, 15}, {16, 10}, 1.1f, dark);
        c.ellipse(7.5f, 10, 3, 2.2f, p);
        c.ellipse(16.5f, 9, 3, 2.2f, p);
        c.ellipse(12, 6, 2.4f, 3.2f, p);
        c.disc(7.5f, 9.5f, 1.1f, a);
        c.disc(16.5f, 8.5f, 1.1f, a);
        c.disc(12, 5, 1.1f, a);
        break;
    }
}

}  // namespace

Image icon(const Item& item) {
    Canvas c(kIconTexels, kIconTexels);
    drawKind(c, item.kind, opaque(item.primary), opaque(item.accent));
    c.finish();
    return c;
}

Image slotGlyph(Slot s) {
    constexpr std::array<Kind, kSlots> kKindFor{Kind::Helm,   Kind::Amulet, Kind::Cuirass, Kind::Greaves, Kind::Gloves,
                                                Kind::Boots,  Kind::Ring,   Kind::Ring,    Kind::Sword,   Kind::Shield};
    Canvas c(kIconTexels, kIconTexels);
    const wb::Color g{150, 132, 110, 255};
    drawKind(c, kKindFor[static_cast<std::size_t>(s)], g, g);
    // Flat and faint: one colour at low alpha, no outline.
    for (int y = 0; y < c.h; ++y)
        for (int x = 0; x < c.w; ++x)
            if (c.at(x, y).a > 0) c.set(x, y, wb::Color{150, 132, 110, 70});
    return c;
}

Image binIcon() {
    Canvas c(kIconTexels, kIconTexels);
    // A brazier: a bowl on three legs, with coals and a low flame.
    c.line({7, 16}, {5, 22}, 1.4f, wb::Color{70, 60, 56, 255});
    c.line({17, 16}, {19, 22}, 1.4f, wb::Color{70, 60, 56, 255});
    c.line({12, 16}, {12, 22}, 1.4f, wb::Color{70, 60, 56, 255});
    c.poly({{3, 11}, {21, 11}, {18, 17}, {6, 17}}, wb::Color{96, 84, 78, 255});
    c.rect(4, 10, 16, 2, wb::Color{120, 106, 98, 255});
    c.poly({{7, 10}, {9, 5}, {11, 8}, {12, 2.5f}, {14, 7}, {15.5f, 4.5f}, {17, 10}}, wb::Color{255, 122, 46, 255});
    c.poly({{9.5f, 10}, {11, 7}, {12, 9}, {13.5f, 6}, {14.5f, 10}}, wb::Color{255, 214, 110, 255});
    c.finish();
    return c;
}

// --- Skins ---------------------------------------------------------------------------------

namespace {

// A frame of `t` texels: an ink line with cut corners, a bevelled border `border` thick, then
// the fill.
void frame(Canvas& c, int x0, int y0, int w, int h, int border, wb::Color face, wb::Color fill) {
    const wb::Color lit = shade(face, 0.25f), dim = shade(face, -0.35f);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const bool corner = (x == 0 || x == w - 1) && (y == 0 || y == h - 1);
            if (corner) continue;
            wb::Color col = fill;
            if (x == 0 || y == 0 || x == w - 1 || y == h - 1) col = kInk;
            else if (x <= border || y <= border || x >= w - 1 - border || y >= h - 1 - border)
                col = (x <= border || y <= border) && !(x >= w - 1 - border || y >= h - 1 - border) ? lit
                      : (x >= w - 1 - border || y >= h - 1 - border) && !(x <= border || y <= border) ? dim
                                                                                                    : face;
            c.set(x0 + x, y0 + y, col);
        }
}

}  // namespace

Image slotFrames() {
    Canvas c(kFrameTexels * kFrameColumns, kFrameTexels * 3);
    for (int col = 0; col < kFrameColumns; ++col)
        for (int row = 0; row < 3; ++row) {
            const int x0 = col * kFrameTexels, y0 = row * kFrameTexels;
            wb::Color rim;
            if (col < static_cast<int>(kRarities)) rim = rarityColor(static_cast<Rarity>(col));
            else if (col == kFrameEmpty) rim = wb::Color{92, 80, 66, 255};
            else rim = wb::Color{176, 64, 40, 255};
            // Common items have a quiet rim; the rarer, the stronger.
            if (col == 0) rim = wb::Color{120, 108, 92, 255};
            wb::Color face{78, 64, 50, 255}, fill{30, 24, 20, 255};
            if (row == 1) {
                face = shade(face, 0.18f);
                fill = wb::Color{40, 32, 26, 255};
            } else if (row == 2) {
                face = wb::Color{176, 140, 62, 255};
                fill = wb::Color{46, 38, 28, 255};
                rim = shade(rim, 0.35f);
            }
            frame(c, x0, y0, kFrameTexels, kFrameTexels, 2, face, fill);
            // The inner rim, one texel inside the border, in the rarity's colour.
            for (int i = 3; i < kFrameTexels - 3; ++i) {
                c.set(x0 + i, y0 + 3, rim);
                c.set(x0 + i, y0 + kFrameTexels - 4, shade(rim, -0.2f));
                c.set(x0 + 3, y0 + i, rim);
                c.set(x0 + kFrameTexels - 4, y0 + i, shade(rim, -0.2f));
            }
            // Corner studs.
            for (const auto [sx, sy] : std::array<std::pair<int, int>, 4>{{{1, 1}, {14, 1}, {1, 14}, {14, 14}}})
                c.set(x0 + sx, y0 + sy, row == 2 ? wb::Color{255, 230, 150, 255} : kGold);
        }
    return c;
}

Image panel() {
    Canvas c(24, 24);
    frame(c, 0, 0, 24, 24, 3, wb::Color{74, 58, 44, 255}, wb::Color{27, 21, 18, 246});
    // A gold trim inside the border and gold studs in the corners.
    for (int i = 5; i < 19; ++i) {
        c.set(i, 5, kGold);
        c.set(i, 18, shade(kGold, -0.3f));
        c.set(5, i, kGold);
        c.set(18, i, shade(kGold, -0.3f));
    }
    for (const auto [sx, sy] : std::array<std::pair<int, int>, 4>{{{2, 2}, {20, 2}, {2, 20}, {20, 20}}}) {
        c.rect(sx, sy, 2, 2, kGold);
        c.set(sx, sy, wb::Color{255, 230, 150, 255});
    }
    return c;
}

Image tooltipCard() {
    Canvas c(16, 16);
    frame(c, 0, 0, 16, 16, 1, wb::Color{140, 115, 68, 255}, wb::Color{16, 12, 11, 248});
    for (int i = 3; i < 13; ++i) {
        c.set(i, 3, wb::Color{60, 48, 34, 255});
        c.set(3, i, wb::Color{60, 48, 34, 255});
        c.set(i, 12, wb::Color{60, 48, 34, 255});
        c.set(12, i, wb::Color{60, 48, 34, 255});
    }
    return c;
}

Image buttons() {
    Canvas c(36, 12);
    const std::array<wb::Color, 3> faces{wb::Color{88, 68, 48, 255}, wb::Color{112, 88, 58, 255},
                                         wb::Color{54, 42, 32, 255}};
    for (int s = 0; s < 3; ++s) frame(c, s * 12, 0, 12, 12, 1, faces[static_cast<std::size_t>(s)], shade(faces[static_cast<std::size_t>(s)], -0.15f));
    return c;
}

Image tabs() {
    Canvas c(36, 12);
    const std::array<wb::Color, 3> fills{wb::Color{36, 28, 22, 255}, wb::Color{50, 40, 30, 255},
                                         wb::Color{70, 54, 38, 255}};
    for (int s = 0; s < 3; ++s) {
        const int x0 = s * 12;
        const wb::Color f = fills[static_cast<std::size_t>(s)];
        for (int y = 0; y < 12; ++y)
            for (int x = 0; x < 12; ++x) {
                if (y == 0 && (x == 0 || x == 11)) continue;
                wb::Color col = f;
                if (x == 0 || x == 11 || y == 0) col = kInk;
                else if (y == 1) col = s == 2 ? kGold : shade(f, 0.2f);
                c.set(x0 + x, y, col);
            }
    }
    return c;
}

Image field() {
    Canvas c(24, 12);
    for (int s = 0; s < 2; ++s) {
        const wb::Color border = s == 1 ? kGold : wb::Color{86, 70, 52, 255};
        frame(c, s * 12, 0, 12, 12, 1, border, wb::Color{16, 12, 10, 255});
        for (int x = 2; x < 10; ++x) c.set(s * 12 + x, 2, wb::Color{8, 6, 5, 255});  // the inset's shadow
    }
    return c;
}

Image barTrack() {
    Canvas c(8, 6);
    frame(c, 0, 0, 8, 6, 0, kInk, wb::Color{24, 18, 15, 255});
    for (int x = 1; x < 7; ++x) c.set(x, 1, wb::Color{12, 9, 8, 255});
    return c;
}

Image barFill() {
    Canvas c(8, 6);
    for (int y = 0; y < 6; ++y)
        for (int x = 0; x < 8; ++x) {
            if ((x == 0 || x == 7) && (y == 0 || y == 5)) continue;
            const wb::Color col = y <= 1 ? wb::Color{255, 255, 255, 255}
                                  : y >= 4 ? wb::Color{150, 150, 150, 255}
                                           : wb::Color{215, 215, 215, 255};
            c.set(x, y, col);
        }
    return c;
}

Image focusRing() {
    Canvas c(8, 8);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            const int edge = std::min(std::min(x, 7 - x), std::min(y, 7 - y));
            if (edge == 0 && !((x == 0 || x == 7) && (y == 0 || y == 7))) c.set(x, y, wb::Color{255, 226, 140, 255});
            else if (edge == 1) c.set(x, y, wb::Color{201, 150, 60, 200});
        }
    return c;
}

Image thumb() {
    Canvas c(6, 6);
    frame(c, 0, 0, 6, 6, 0, kInk, wb::Color{150, 120, 70, 255});
    return c;
}

Image chevron() {
    Canvas c(8, 8);
    for (int i = 0; i < 4; ++i) {
        c.set(1 + i, 2 + i, kWhite);
        c.set(6 - i, 2 + i, kWhite);
        c.set(1 + i, 3 + i, kWhite);
        c.set(6 - i, 3 + i, kWhite);
    }
    return c;
}

Image silhouette() {
    Canvas c(40, 80);
    const wb::Color body{44, 37, 33, 255};
    c.disc(20, 11, 7, body);                                                        // head
    c.rect(17, 17, 6, 4, body);                                                     // neck
    c.poly({{8, 22}, {32, 22}, {30, 46}, {10, 46}}, body);                          // torso
    c.poly({{8, 22}, {3, 26}, {1.5f, 46}, {5, 47}, {8, 30}}, body);                 // left arm
    c.poly({{32, 22}, {37, 26}, {38.5f, 46}, {35, 47}, {32, 30}}, body);            // right arm
    c.poly({{10, 45}, {19.5f, 45}, {18, 77}, {12, 77}}, body);                      // left leg
    c.poly({{20.5f, 45}, {30, 45}, {28, 77}, {22, 77}}, body);                      // right leg
    // A rim of warm light down the left side.
    const Image solid = c;
    for (int y = 0; y < 80; ++y)
        for (int x = 0; x < 40; ++x)
            if (solid.at(x, y).a > 0 && solid.at(x - 1, y).a == 0) c.set(x, y, wb::Color{120, 96, 64, 255});
    return c;
}

Image coin() {
    Canvas c(12, 12);
    c.disc(6, 6, 5.5f, kGold);
    c.ring(6, 6, 3.6f, 1.0f, shade(kGold, -0.25f));
    c.set(4, 3, wb::Color{255, 240, 180, 255});
    c.finish();
    return c;
}

Image crest() {
    Canvas c(24, 24);
    c.poly({{4, 3}, {20, 3}, {20, 12}, {12, 21.5f}, {4, 12}}, wb::Color{120, 40, 36, 255});
    c.poly({{12, 5.5f}, {13.6f, 9.5f}, {17.8f, 9.7f}, {14.5f, 12.4f}, {15.7f, 16.5f}, {12, 14.2f}, {8.3f, 16.5f},
            {9.5f, 12.4f}, {6.2f, 9.7f}, {10.4f, 9.5f}},
           kGold);
    c.finish();
    return c;
}

}  // namespace inventory::art
