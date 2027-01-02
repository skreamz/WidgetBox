#pragma once

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

#include "widgetbox/font.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

/// @addtogroup text
/// @{

/// A least-recently-used cache of FontProvider::shape and FontProvider::measure results.
/// An entry is keyed on its kind (shape or measure), the text, the font (its family, weight and
/// italic), the bit patterns of `size`, `scale`, `opts.maxWidth`, `opts.letterSpacing` and
/// `opts.lineHeight`, `opts.maxLines`, `opts.wrap`, `opts.elide`, `opts.direction`,
/// `opts.singleRun` and `opts.keepKoreanWords`. The FontKey calls ask the provider's shapeFor and
/// measureFor; the family calls are the FontKey calls with FontKey{family}. Shape and measure
/// entries share one LRU, bounded by both `capacity()` entries and `byteBudget()` bytes: after an
/// insertion, least recently used entries are evicted until both hold. An entry's bytes are
/// estimated as its key (about the text and family lengths plus 46, 9 more for a variant), plus for
/// a shape entry the glyph records (two Rects, a TextureId and a cluster per glyph, and the marks
/// of colour glyphs), plus kEntryOverhead. Text longer than kMaxCachedTextBytes bytes is never
/// cached: shape() and measure() call the provider directly and store nothing (a long, edited
/// TextField would otherwise fill the cache with one copy per keystroke). Such a call counts as
/// neither a hit nor a miss.
/// Every other shape() and measure() call first compares the provider's address and its
/// atlasGeneration(), fontsGeneration() and wordBreakerGeneration() with those the entries were
/// made with, and clears the cache when any differs, so a cached GlyphRun never refers to recycled
/// glyph data. Because the provider is identified by its address, a caller that destroys or replaces a
/// provider must call clear() before using the cache with the replacement: a new provider at the same
/// address with the same generations would otherwise be served the old one's entries. clear() forgets
/// the provider (Context::setFontProvider calls it for the Context's cache). The cache counts a lookup
/// that finds an entry as a hit and one that calls the provider as a miss. Not thread-safe: use it from
/// the UI thread, like the provider.
class TextCache {
public:
    static constexpr std::size_t kDefaultByteBudget = 16u * 1024 * 1024;
    static constexpr std::size_t kMaxCachedTextBytes = 2048;
    static constexpr std::size_t kEntryOverhead = 128;  ///< list node, index slot, Entry, GlyphRun

    explicit TextCache(std::size_t capacity = 4096);

    /// The cached f.shape(utf8, family, size, scale, o), shaping on a miss. Never null. The run
    /// stays valid while the caller holds it, even after the entry is evicted or cleared; its
    /// glyph data is only guaranteed until the provider's next atlas eviction, as with
    /// FontProvider::shape.
    std::shared_ptr<const GlyphRun> shape(FontProvider& f, std::string_view utf8, std::string_view family,
                                          float size, float scale, const TextOptions& o);
    /// The cached f.measure(utf8, family, size, scale, o), measuring on a miss.
    Size measure(FontProvider& f, std::string_view utf8, std::string_view family, float size, float scale,
                 const TextOptions& o);
    /// The cached f.shapeFor(utf8, font, size, scale, o), shaping on a miss (see shape above).
    std::shared_ptr<const GlyphRun> shape(FontProvider& f, std::string_view utf8, const FontKey& font, float size,
                                          float scale, const TextOptions& o);
    /// The cached f.measureFor(utf8, font, size, scale, o), measuring on a miss.
    Size measure(FontProvider& f, std::string_view utf8, const FontKey& font, float size, float scale,
                 const TextOptions& o);
    /// The cached f.shapeVariantFor(utf8, font, size, scale, o, variant), shaping on a miss (see
    /// shape above); its key adds the bits of variant.outline and variant.blur, and variant.silhouette. Null when the
    /// provider has no variant glyphs (that answer is cached too).
    std::shared_ptr<const GlyphRun> shapeVariant(FontProvider& f, std::string_view utf8, const FontKey& font,
                                                 float size, float scale, const TextOptions& o,
                                                 const GlyphVariant& variant);

    /// The cached f.shapeRunsFor(runs, scale, o), shaping on a miss (see shape above). The key
    /// holds every run whole (its text, font, size, colour, underline and inline box) and every
    /// field of `o`, opts.align included. Runs whose texts add up to more than
    /// kMaxCachedTextBytes are not cached.
    std::shared_ptr<const GlyphRun> shapeRuns(FontProvider& f, std::span<const TextRun> runs, float scale,
                                              const TextOptions& o);
    /// The cached f.shapeRunsVariantFor(runs, scale, o, variant), as shapeVariant is to shape.
    std::shared_ptr<const GlyphRun> shapeRunsVariant(FontProvider& f, std::span<const TextRun> runs, float scale,
                                                     const TextOptions& o, const GlyphVariant& variant);

    /// Sets the entry limit (0 means 1), evicting the least recently used entries above it.
    void setCapacity(std::size_t n);
    std::size_t capacity() const { return capacity_; }
    /// Sets the byte limit (see above), evicting the least recently used entries above it. An
    /// entry larger than the budget on its own is returned but not kept.
    void setByteBudget(std::size_t bytes);
    std::size_t byteBudget() const { return byteBudget_; }
    /// The estimated bytes the entries hold.
    std::size_t bytes() const { return bytes_; }
    /// The number of entries held.
    std::size_t size() const { return lru_.size(); }
    /// Drops every entry and forgets the provider. hits() and misses() are kept.
    void clear();
    std::uint64_t hits() const { return hits_; }
    std::uint64_t misses() const { return misses_; }

private:
    struct Entry {
        std::string key;
        std::shared_ptr<const GlyphRun> run;  ///< shape entries (and variant entries; null: none)
        Size size{};                          ///< measure entries
        std::size_t bytes = 0;                ///< the estimate counted in bytes_
    };
    using List = std::list<Entry>;

    /// Clears the cache when f or either of its generations differs from the entries'.
    void sync(const FontProvider& f);
    /// Builds the key for one lookup into key_.
    void makeKey(char kind, std::string_view utf8, const FontKey& font, float size, float scale,
                 const TextOptions& o);
    /// Builds the key for a rich lookup into key_; false when the runs are too long to cache.
    bool makeRunsKey(char kind, std::span<const TextRun> runs, float scale, const TextOptions& o);
    /// The entry for key_, moved to the front, or null (a miss).
    Entry* find();
    /// The provider's answer. Its call may come back here (a word breaker that measures), so key_ is set
    /// aside meanwhile; it gets its own memory back, so that finding an entry goes on allocating nothing.
    /// When the cache was cleared meanwhile (another provider, other fonts or another word breaker), the
    /// answer may belong to what was before: key_ is then left empty, and insert() stores nothing.
    template <class Call>
    auto askProvider(Call&& call);
    /// Inserts a new entry for key_ at the front with its run or size, then evicts until both
    /// limits hold (possibly evicting the new entry itself). Nothing when key_ is empty.
    void insert(std::shared_ptr<const GlyphRun> run, Size size);
    void evict();

    std::size_t capacity_;
    std::size_t byteBudget_ = kDefaultByteBudget;
    std::size_t bytes_ = 0;
    List lru_;  ///< most recently used first
    /// Keyed on a view of the entry's own key: list nodes never move, so the text is stored once.
    std::unordered_map<std::string_view, List::iterator> index_;
    std::string key_;  ///< scratch, reused across lookups
    std::uint64_t clears_ = 0;  ///< how often the cache was cleared
    const FontProvider* provider_ = nullptr;
    std::uint64_t atlasGeneration_ = 0;
    std::uint64_t fontsGeneration_ = 0;
    std::uint64_t wordBreakerGeneration_ = 0;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
};

/// @}

}  // namespace wb
