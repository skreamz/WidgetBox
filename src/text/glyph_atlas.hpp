#pragma once
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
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
    std::size_t pageIndex = 0;  // index of `page` in GlyphAtlas::pages()
};

// Fixed-size pages registered through Context::createTexture: R8 ones of coverage, and RGBA8 ones of
// pictures. Pages are only ever added (never repacked), so an earlier slot stays valid until reset().
// A page's size is counted in units of one R8 page: an RGBA8 page is kColorUnits of them.
class GlyphAtlas {
public:
    static constexpr std::size_t kColorUnits = 4;

    // Opens an R8 page. The first RGBA8 page comes with the first picture.
    GlyphAtlas(Context& ctx, int pageSize);
    ~GlyphAtlas();
    GlyphAtlas(const GlyphAtlas&) = delete;
    GlyphAtlas& operator=(const GlyphAtlas&) = delete;

    // Stores a w*h coverage bitmap with a 1 texel zero border. nullopt for an empty glyph, a
    // coverage span smaller than w*h, or a padded size larger than a page.
    std::optional<AtlasSlot> add(int w, int h, std::span<const std::byte> coverage);
    // Stores a w*h picture of straight RGBA. Its border is clear, in the colour of the texel beside it.
    std::optional<AtlasSlot> addPicture(int w, int h, std::span<const std::byte> rgba);
    // Destroys every page but the first R8 one, re-zeroes that (one full-page upload) and clears
    // all packing. Every earlier slot is invalid afterwards.
    void reset();
    // Destroys every page whose id is not in `inUse` (sorted ascending) and closes the gaps, so
    // the kept pages keep their order but may change index. Returns the units it destroyed.
    // Slots on the kept pages stay valid apart from their pageIndex; the others are invalid.
    std::size_t dropUnused(std::span<const TextureId> inUse);
    std::span<const TextureId> pages() const { return pages_; }
    // The size of all pages.
    std::size_t units() const { return units_; }
    // What counts against a page limit: all but the first RGBA8 page. So the first picture takes no room
    // from text, and one page of each kind fits in the smallest limit.
    std::size_t limitedUnits() const;
    int pageSize() const { return pageSize_; }

private:
    // `pages_` has the ids alone, for pages().
    struct Page {
        PixelFormat format;
        ShelfPacker packer;
        std::size_t units() const { return format == PixelFormat::R8 ? 1 : kColorUnits; }
    };

    bool addPage(PixelFormat format);
    // A w*h slot with a border on the last page of `format`, or on a new one.
    std::optional<std::pair<std::size_t, Point>> place(PixelFormat format, int w, int h);
    AtlasSlot slotAt(std::size_t page, Point at, int w, int h) const;
    // The bytes of an empty page.
    std::vector<std::byte> clearPage(PixelFormat format) const;

    Context& ctx_;
    int pageSize_;
    std::vector<TextureId> pages_;
    std::vector<Page> info_;  // per page
    std::size_t units_ = 0;
};

}  // namespace wb::text::detail
