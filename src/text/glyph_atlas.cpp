#include "glyph_atlas.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace wb::text::detail {
namespace {

std::vector<std::byte> zeroPage(int size) {
    return std::vector<std::byte>(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
}

}  // namespace

std::optional<Point> ShelfPacker::insert(int w, int h) {
    if (w <= 0 || h <= 0 || w > size_ || h > size_) return std::nullopt;
    for (auto& s : shelves_) {
        if (s.height >= h && size_ - s.used >= w) {
            Point p{s.used, s.y};
            s.used += w;
            return p;
        }
    }
    if (size_ - nextY_ < h) return std::nullopt;
    shelves_.push_back({nextY_, h, w});
    Point p{0, nextY_};
    nextY_ += h;
    return p;
}

GlyphAtlas::GlyphAtlas(Context& ctx, int pageSize) : ctx_(ctx), pageSize_(pageSize) { addPage(); }

GlyphAtlas::~GlyphAtlas() {
    for (auto id : pages_) ctx_.destroyTexture(id);
}

bool GlyphAtlas::addPage() {
    const auto id = ctx_.createTexture({pageSize_, pageSize_, PixelFormat::R8}, zeroPage(pageSize_));
    if (id == TextureId::Invalid) return false;
    pages_.push_back(id);
    packers_.emplace_back(pageSize_);
    touched_.push_back(false);
    return true;
}

std::optional<AtlasSlot> GlyphAtlas::add(int w, int h, std::span<const std::byte> coverage) {
    if (w <= 0 || h <= 0 || w > pageSize_ - 2 || h > pageSize_ - 2) return std::nullopt;
    const auto uw = static_cast<std::size_t>(w), uh = static_cast<std::size_t>(h);
    if (coverage.size() < uw * uh) return std::nullopt;
    if (pages_.empty() && !addPage()) return std::nullopt;

    const int pw = w + 2, ph = h + 2;
    auto pos = packers_.back().insert(pw, ph);
    if (!pos) {
        if (!addPage()) return std::nullopt;
        pos = packers_.back().insert(pw, ph);
        if (!pos) return std::nullopt;
    }

    std::vector<std::byte> padded(static_cast<std::size_t>(pw) * static_cast<std::size_t>(ph));
    for (std::size_t row = 0; row < uh; ++row)
        std::copy_n(coverage.begin() + static_cast<std::ptrdiff_t>(row * uw), uw,
                    padded.begin() + static_cast<std::ptrdiff_t>((row + 1) * static_cast<std::size_t>(pw) + 1));
    ctx_.updateTexture(pages_.back(), pos->x, pos->y, pw, ph, padded);

    const auto size = static_cast<float>(pageSize_);
    return AtlasSlot{pages_.back(),
                     {static_cast<float>(pos->x + 1) / size, static_cast<float>(pos->y + 1) / size,
                      static_cast<float>(w) / size, static_cast<float>(h) / size},
                     pages_.size() - 1};
}

void GlyphAtlas::reset() {
    for (std::size_t i = 1; i < pages_.size(); ++i) ctx_.destroyTexture(pages_[i]);
    if (pages_.size() > 1) pages_.erase(pages_.begin() + 1, pages_.end());
    if (packers_.size() > 1) packers_.erase(packers_.begin() + 1, packers_.end());
    for (auto& p : packers_) p.reset();
    touched_.resize(pages_.size());
    clearTouched();
    // Re-zero the first page in one upload, so a slot reused after reset has a zero border no
    // matter what an earlier, larger glyph left around it.
    if (!pages_.empty()) ctx_.updateTexture(pages_.front(), 0, 0, pageSize_, pageSize_, zeroPage(pageSize_));
}

std::size_t GlyphAtlas::dropUnused(std::span<const TextureId> inUse) {
    std::size_t kept = 0;
    for (std::size_t i = 0; i < pages_.size(); ++i) {
        if (!std::ranges::binary_search(inUse, pages_[i])) {
            ctx_.destroyTexture(pages_[i]);
            continue;
        }
        if (kept != i) {
            pages_[kept] = pages_[i];
            packers_[kept] = std::move(packers_[i]);
            touched_[kept] = touched_[i];
        }
        ++kept;
    }
    const std::size_t dropped = pages_.size() - kept;
    pages_.resize(kept);
    packers_.erase(packers_.begin() + static_cast<std::ptrdiff_t>(kept), packers_.end());
    touched_.resize(kept);
    touchedCount_ = static_cast<std::size_t>(std::ranges::count(touched_, true));
    return dropped;
}

void GlyphAtlas::touch(std::size_t pageIndex) {
    if (pageIndex >= touched_.size() || touched_[pageIndex]) return;
    touched_[pageIndex] = true;
    ++touchedCount_;
}

void GlyphAtlas::clearTouched() {
    std::ranges::fill(touched_, false);
    touchedCount_ = 0;
}

}  // namespace wb::text::detail
