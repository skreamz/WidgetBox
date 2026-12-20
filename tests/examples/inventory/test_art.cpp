// The inventory example's generated art (examples/inventory/art.cpp): sizes, determinism, and
// the shapes and frames the theme relies on.
#include <cstddef>
#include <cstdint>
#include <set>
#include <vector>

#include <doctest/doctest.h>

#include "art.hpp"

using namespace inventory;

namespace {

std::size_t opaqueTexels(const art::Image& im) {
    std::size_t n = 0;
    for (int y = 0; y < im.h; ++y)
        for (int x = 0; x < im.w; ++x) n += im.at(x, y).a > 0 ? 1 : 0;
    return n;
}

// FNV-1a over the texels: a set of these checks distinctness without comparing byte vectors
// (MinGW gcc -O3 flags vector<byte>'s <=> with a bogus -Wstringop-overread).
std::uint64_t fingerprint(const std::vector<std::byte>& px) {
    std::uint64_t h = 14695981039346656037ull;
    for (std::byte b : px) h = (h ^ std::to_integer<std::uint64_t>(b)) * 1099511628211ull;
    return h;
}

}  // namespace

TEST_CASE("inventory art: every item has a distinct, outlined icon that leaves a margin") {
    std::set<std::uint64_t> seen;
    for (const Item& item : catalogue()) {
        const art::Image a = art::icon(item), b = art::icon(item);
        REQUIRE(a.w == art::kIconTexels);
        REQUIRE(a.h == art::kIconTexels);
        CHECK(a.px.size() == static_cast<std::size_t>(a.w * a.h * 4));
        CHECK(a.px == b.px);  // deterministic
        CHECK(opaqueTexels(a) > 60);
        // The outer ring of texels stays mostly clear, so neighbouring icons never touch.
        std::size_t edge = 0;
        for (int i = 0; i < a.w; ++i) edge += (a.at(i, 0).a > 0) + (a.at(i, a.h - 1).a > 0) + (a.at(0, i).a > 0) + (a.at(a.w - 1, i).a > 0);
        CHECK(edge < 12);
        seen.insert(fingerprint(a.px));
    }
    CHECK(seen.size() == catalogue().size());
}

TEST_CASE("inventory art: the slot frame atlas has a frame per rarity and state") {
    const art::Image f = art::slotFrames();
    CHECK(f.w == art::kFrameTexels * art::kFrameColumns);
    CHECK(f.h == art::kFrameTexels * 3);
    for (int col = 0; col < art::kFrameColumns; ++col)
        for (int row = 0; row < 3; ++row) {
            const int x0 = col * art::kFrameTexels, y0 = row * art::kFrameTexels;
            // Cut corners, an opaque border and fill.
            CHECK(f.at(x0, y0).a == 0);
            CHECK(f.at(x0 + 1, y0).a == 255);
            CHECK(f.at(x0 + art::kFrameTexels / 2, y0 + art::kFrameTexels / 2).a == 255);
        }
    // The rarities' rims differ: the rim texel is the rarity's colour (common is muted).
    for (std::size_t r = 1; r < kRarities; ++r) {
        const wb::Color rim = f.at(static_cast<int>(r) * art::kFrameTexels + 5, 3);
        CHECK(rim == rarityColor(static_cast<Rarity>(r)));
    }
    // The selected row is brighter than the normal one.
    CHECK(f.at(2, 2 * art::kFrameTexels + 2).r > f.at(2, 2).r);
}

TEST_CASE("inventory art: the skin pieces have the sizes the theme slices") {
    struct Want {
        art::Image im;
        int w, h;
    };
    const std::vector<Want> pieces{{art::panel(), 24, 24},   {art::tooltipCard(), 16, 16}, {art::buttons(), 36, 12},
                                   {art::tabs(), 36, 12},    {art::field(), 24, 12},       {art::barTrack(), 8, 6},
                                   {art::barFill(), 8, 6},   {art::focusRing(), 8, 8},     {art::thumb(), 6, 6},
                                   {art::chevron(), 8, 8},   {art::silhouette(), 40, 80},  {art::coin(), 12, 12},
                                   {art::crest(), 24, 24},   {art::binIcon(), 24, 24}};
    for (const Want& p : pieces) {
        CHECK(p.im.w == p.w);
        CHECK(p.im.h == p.h);
        CHECK(opaqueTexels(p.im) > 0);
    }
    // The focus ring is hollow; the slot glyphs are faint.
    CHECK(art::focusRing().at(4, 4).a == 0);
    for (std::size_t s = 0; s < kSlots; ++s) {
        const art::Image g = art::slotGlyph(static_cast<Slot>(s));
        CHECK(opaqueTexels(g) > 30);
        for (int y = 0; y < g.h; ++y)
            for (int x = 0; x < g.w; ++x) CHECK(g.at(x, y).a <= 70);
    }
}
