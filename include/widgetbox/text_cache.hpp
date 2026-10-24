#pragma once

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

#include "widgetbox/font.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

/// A least-recently-used cache of FontProvider::shape and FontProvider::measure results.
/// An entry is keyed on its kind (shape or measure), the text, the family, the bit patterns of
/// `size`, `scale` and `opts.maxWidth`, and `opts.wrap` and `opts.elide`. Shape and measure
/// entries share one LRU of `capacity()` entries.
/// Every shape() and measure() call first compares the provider and its atlasGeneration() and
/// fontsGeneration() with those the entries were made with, and clears the cache when any
/// differs, so a cached GlyphRun never refers to recycled glyph data. clear() also forgets the
/// provider (Context::setFontProvider calls it: a new provider may reuse the old one's address).
/// The cache counts a lookup that finds an entry as a hit and one that calls the provider as a
/// miss. Not thread-safe: use it from the UI thread, like the provider.
class TextCache {
public:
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

    /// Sets the entry limit (0 means 1), evicting the least recently used entries above it.
    void setCapacity(std::size_t n);
    std::size_t capacity() const { return capacity_; }
    /// The number of entries held.
    std::size_t size() const { return lru_.size(); }
    /// Drops every entry and forgets the provider. hits() and misses() are kept.
    void clear();
    std::uint64_t hits() const { return hits_; }
    std::uint64_t misses() const { return misses_; }

private:
    struct Entry {
        std::string key;
        std::shared_ptr<const GlyphRun> run;  // shape entries
        Size size{};                          // measure entries
    };
    using List = std::list<Entry>;

    // Clears the cache when f or either of its generations differs from the entries'.
    void sync(const FontProvider& f);
    // Builds the key for one lookup into key_.
    void makeKey(char kind, std::string_view utf8, std::string_view family, float size, float scale,
                 const TextOptions& o);
    // The entry for key_, moved to the front, or null (a miss).
    Entry* find();
    // Inserts a new entry for key_ at the front, evicting above capacity.
    Entry& insert();
    void evict();

    std::size_t capacity_;
    List lru_;  // most recently used first
    std::unordered_map<std::string, List::iterator> index_;
    std::string key_;  // scratch, reused across lookups
    const FontProvider* provider_ = nullptr;
    std::uint64_t atlasGeneration_ = 0;
    std::uint64_t fontsGeneration_ = 0;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
};

}  // namespace wb
