#pragma once
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb::text::detail {

struct Point {
    int x, y;
};

// Shelf packer for one square page. A rect goes on the first shelf that is tall enough and has
// width left; otherwise a new shelf opens below the last one.
class ShelfPacker {
public:
    explicit ShelfPacker(int size) : size_(size) {}
    // nullopt when nothing fits, or when w or h is <= 0 or larger than the page.
    std::optional<Point> insert(int w, int h);
    void reset() { shelves_.clear(); nextY_ = 0; }

private:
    struct Shelf {
        int y, height, used;
    };
    int size_;
    int nextY_ = 0;
    std::vector<Shelf> shelves_;
};

struct AtlasSlot {
    TextureId page;
    Rect uv;  // inner glyph rect, normalized to the page
};

// Fixed-size R8 pages registered through Context::createTexture. Pages are only ever added
// (never repacked), so an earlier slot stays valid until reset().
class GlyphAtlas {
public:
    GlyphAtlas(Context& ctx, int pageSize);
    ~GlyphAtlas();
    GlyphAtlas(const GlyphAtlas&) = delete;
    GlyphAtlas& operator=(const GlyphAtlas&) = delete;

    // Stores a w*h coverage bitmap with a 1 texel zero border. nullopt for an empty glyph, a
    // coverage span smaller than w*h, or a padded size larger than a page.
    std::optional<AtlasSlot> add(int w, int h, std::span<const std::byte> coverage);
    // Destroys every page but the first, re-zeroes the first (one full-page upload) and clears
    // all packing. Every earlier slot is invalid afterwards.
    void reset();
    std::span<const TextureId> pages() const { return pages_; }
    int pageSize() const { return pageSize_; }

private:
    bool addPage();

    Context& ctx_;
    int pageSize_;
    std::vector<TextureId> pages_;
    std::vector<ShelfPacker> packers_;
};

}  // namespace wb::text::detail
