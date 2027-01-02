#include "widgetbox/text_cache.hpp"

#include <algorithm>
#include <bit>
#include <optional>
#include <utility>

namespace wb {

namespace {

void appendU32(std::string& s, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) s.push_back(static_cast<char>((v >> (8 * i)) & 0xffu));
}

void appendBytes(std::string& s, std::string_view v) {
    // Length-prefixed, so (text, family) pairs never collide.
    const auto n = static_cast<std::uint64_t>(v.size());
    appendU32(s, static_cast<std::uint32_t>(n));
    appendU32(s, static_cast<std::uint32_t>(n >> 32));
    s.append(v);
}

}  // namespace

TextCache::TextCache(std::size_t capacity) : capacity_(std::max<std::size_t>(capacity, 1)) {}

void TextCache::sync(const FontProvider& f) {
    const std::uint64_t atlas = f.atlasGeneration(), faces = f.fontsGeneration(), words = f.wordBreakerGeneration();
    if (&f == provider_ && atlas == atlasGeneration_ && faces == fontsGeneration_ && words == wordBreakerGeneration_)
        return;
    clear();
    provider_ = &f;
    atlasGeneration_ = atlas;
    fontsGeneration_ = faces;
    wordBreakerGeneration_ = words;
}

void TextCache::makeKey(char kind, std::string_view utf8, const FontKey& font, float size, float scale,
                        const TextOptions& o) {
    key_.clear();
    key_.push_back(kind);
    appendU32(key_, std::bit_cast<std::uint32_t>(size));
    appendU32(key_, std::bit_cast<std::uint32_t>(scale));
    appendU32(key_, std::bit_cast<std::uint32_t>(o.maxWidth));
    appendU32(key_, static_cast<std::uint32_t>(font.weight));
    appendU32(key_, std::bit_cast<std::uint32_t>(o.letterSpacing));
    appendU32(key_, std::bit_cast<std::uint32_t>(o.lineHeight));
    appendU32(key_, static_cast<std::uint32_t>(o.maxLines));
    key_.push_back(static_cast<char>((o.wrap ? 1 : 0) | (o.elide ? 2 : 0) | (font.italic ? 4 : 0) |
                                     (o.singleRun ? 8 : 0) | (static_cast<int>(o.direction) << 4) |
                                     (o.keepKoreanWords ? 64 : 0)));
    appendBytes(key_, font.family);
    appendBytes(key_, utf8);
}

bool TextCache::makeRunsKey(char kind, std::span<const TextRun> runs, float scale, const TextOptions& o) {
    std::size_t bytes = 0;
    for (const TextRun& r : runs) bytes += r.utf8.size();
    if (bytes > kMaxCachedTextBytes) return false;
    makeKey(kind, {}, FontKey{}, 0, scale, o);
    key_.push_back(static_cast<char>(o.align));
    appendU32(key_, static_cast<std::uint32_t>(runs.size()));
    for (const TextRun& r : runs) {
        appendU32(key_, std::bit_cast<std::uint32_t>(r.size));
        appendU32(key_, static_cast<std::uint32_t>(r.font.weight));
        appendU32(key_, r.color ? r.color->packABGR() : 0u);
        key_.push_back(static_cast<char>((r.font.italic ? 1 : 0) | (r.underline ? 2 : 0) | (r.color ? 4 : 0)));
        appendU32(key_, std::bit_cast<std::uint32_t>(r.inlineBox.w));
        appendU32(key_, std::bit_cast<std::uint32_t>(r.inlineBox.h));
        appendBytes(key_, r.font.family);
        appendBytes(key_, r.utf8);
    }
    return true;
}

TextCache::Entry* TextCache::find() {
    const auto it = index_.find(key_);
    if (it == index_.end()) {
        ++misses_;
        return nullptr;
    }
    ++hits_;
    lru_.splice(lru_.begin(), lru_, it->second);
    return &*it->second;
}

template <class Call>
auto TextCache::askProvider(Call&& call) {
    std::string key = std::move(key_);
    key_.clear();
    const std::uint64_t clears = clears_;
    auto answer = call();
    key_ = std::move(key);
    if (clears != clears_) key_.clear();
    return answer;
}

void TextCache::insert(std::shared_ptr<const GlyphRun> run, Size size) {
    if (key_.empty()) return;
    std::size_t bytes = key_.size() + kEntryOverhead;
    if (run)
        bytes += (run->dst.size() + run->uv.size()) * sizeof(Rect) + run->pages.size() * sizeof(TextureId) +
                 run->clusters.size() * sizeof(std::uint32_t) + run->colors.size() * sizeof(std::optional<Color>) +
                 run->underlines.size() * sizeof(TextUnderline) + run->inlineBoxes.size() * sizeof(InlineBox) +
                 run->colorGlyphs.size() + run->lines.size() * sizeof(RichLine);
    lru_.push_front(Entry{key_, std::move(run), size, bytes});
    try {
        // The provider's call may have stored the same answer already.
        if (!index_.emplace(std::string_view{lru_.front().key}, lru_.begin()).second) {
            lru_.pop_front();
            return;
        }
    } catch (...) {
        lru_.pop_front();
        throw;
    }
    bytes_ += bytes;
    evict();
}

void TextCache::evict() {
    while (!lru_.empty() && (lru_.size() > capacity_ || bytes_ > byteBudget_)) {
        index_.erase(std::string_view{lru_.back().key});
        bytes_ -= lru_.back().bytes;
        lru_.pop_back();
    }
}

std::shared_ptr<const GlyphRun> TextCache::shape(FontProvider& f, std::string_view utf8, std::string_view family,
                                                 float size, float scale, const TextOptions& o) {
    return shape(f, utf8, FontKey{family}, size, scale, o);
}

Size TextCache::measure(FontProvider& f, std::string_view utf8, std::string_view family, float size, float scale,
                        const TextOptions& o) {
    return measure(f, utf8, FontKey{family}, size, scale, o);
}

std::shared_ptr<const GlyphRun> TextCache::shape(FontProvider& f, std::string_view utf8, const FontKey& font,
                                                 float size, float scale, const TextOptions& o) {
    if (utf8.size() > kMaxCachedTextBytes)
        return std::make_shared<const GlyphRun>(f.shapeFor(utf8, font, size, scale, o));
    sync(f);
    makeKey('s', utf8, font, size, scale, o);
    if (Entry* e = find()) return e->run;
    // Shaped before inserting: a throwing provider leaves no entry behind.
    auto run = askProvider([&] { return std::make_shared<const GlyphRun>(f.shapeFor(utf8, font, size, scale, o)); });
    insert(run, {});
    return run;
}

Size TextCache::measure(FontProvider& f, std::string_view utf8, const FontKey& font, float size, float scale,
                        const TextOptions& o) {
    if (utf8.size() > kMaxCachedTextBytes) return f.measureFor(utf8, font, size, scale, o);
    sync(f);
    makeKey('m', utf8, font, size, scale, o);
    if (Entry* e = find()) return e->size;
    const Size s = askProvider([&] { return f.measureFor(utf8, font, size, scale, o); });
    insert(nullptr, s);
    return s;
}

std::shared_ptr<const GlyphRun> TextCache::shapeVariant(FontProvider& f, std::string_view utf8, const FontKey& font,
                                                        float size, float scale, const TextOptions& o,
                                                        const GlyphVariant& variant) {
    const auto call = [&]() -> std::shared_ptr<const GlyphRun> {
        std::optional<GlyphRun> run = f.shapeVariantFor(utf8, font, size, scale, o, variant);
        return run ? std::make_shared<const GlyphRun>(std::move(*run)) : nullptr;
    };
    if (utf8.size() > kMaxCachedTextBytes) return call();
    sync(f);
    makeKey('v', utf8, font, size, scale, o);
    // After the length-prefixed text, so no other key can end the same way.
    appendU32(key_, std::bit_cast<std::uint32_t>(variant.outline));
    appendU32(key_, std::bit_cast<std::uint32_t>(variant.blur));
    key_.push_back(variant.silhouette ? 1 : 0);
    if (Entry* e = find()) return e->run;
    auto run = askProvider(call);
    insert(run, {});
    return run;
}

std::shared_ptr<const GlyphRun> TextCache::shapeRuns(FontProvider& f, std::span<const TextRun> runs, float scale,
                                                     const TextOptions& o) {
    sync(f);
    if (!makeRunsKey('r', runs, scale, o)) return std::make_shared<const GlyphRun>(f.shapeRunsFor(runs, scale, o));
    if (Entry* e = find()) return e->run;
    auto run = askProvider([&] { return std::make_shared<const GlyphRun>(f.shapeRunsFor(runs, scale, o)); });
    insert(run, {});
    return run;
}

std::shared_ptr<const GlyphRun> TextCache::shapeRunsVariant(FontProvider& f, std::span<const TextRun> runs,
                                                            float scale, const TextOptions& o,
                                                            const GlyphVariant& variant) {
    const auto call = [&]() -> std::shared_ptr<const GlyphRun> {
        std::optional<GlyphRun> run = f.shapeRunsVariantFor(runs, scale, o, variant);
        return run ? std::make_shared<const GlyphRun>(std::move(*run)) : nullptr;
    };
    sync(f);
    if (!makeRunsKey('w', runs, scale, o)) return call();
    appendU32(key_, std::bit_cast<std::uint32_t>(variant.outline));
    appendU32(key_, std::bit_cast<std::uint32_t>(variant.blur));
    key_.push_back(variant.silhouette ? 1 : 0);
    if (Entry* e = find()) return e->run;
    auto run = askProvider(call);
    insert(run, {});
    return run;
}

void TextCache::setCapacity(std::size_t n) {
    capacity_ = std::max<std::size_t>(n, 1);
    evict();
}

void TextCache::setByteBudget(std::size_t bytes) {
    byteBudget_ = bytes;
    evict();
}

void TextCache::clear() {
    ++clears_;
    index_.clear();
    lru_.clear();
    bytes_ = 0;
    provider_ = nullptr;
    atlasGeneration_ = 0;
    fontsGeneration_ = 0;
    wordBreakerGeneration_ = 0;
}

}  // namespace wb
