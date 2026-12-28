#include "glyph_atlas.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>

namespace wb::text::detail {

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

GlyphAtlas::GlyphAtlas(Context& ctx, int pageSize) : ctx_(ctx), pageSize_(pageSize) { addPage(PixelFormat::R8); }

GlyphAtlas::~GlyphAtlas() {
    for (auto id : pages_) ctx_.destroyTexture(id);
}

std::vector<std::byte> GlyphAtlas::clearPage(PixelFormat format) const {
    const auto side = static_cast<std::size_t>(pageSize_);
    return std::vector<std::byte>(side * side * static_cast<std::size_t>(bytesPerPixel(format)));
}

bool GlyphAtlas::addPage(PixelFormat format) {
    const auto id = ctx_.createTexture({pageSize_, pageSize_, format}, clearPage(format));
    if (id == TextureId::Invalid) return false;
    pages_.push_back(id);
    info_.push_back({format, ShelfPacker(pageSize_)});
    units_ += info_.back().units();
    return true;
}

std::optional<std::pair<std::size_t, Point>> GlyphAtlas::place(PixelFormat format, int w, int h) {
    if (w <= 0 || h <= 0 || w > pageSize_ - 2 || h > pageSize_ - 2) return std::nullopt;
    const auto last = std::ranges::find(info_.rbegin(), info_.rend(), format, &Page::format);
    if (last != info_.rend())
        if (const auto at = last->packer.insert(w + 2, h + 2))
            return std::pair{static_cast<std::size_t>(info_.rend() - last) - 1, *at};
    if (!addPage(format)) return std::nullopt;
    const auto at = info_.back().packer.insert(w + 2, h + 2);
    if (!at) return std::nullopt;
    return std::pair{info_.size() - 1, *at};
}

std::size_t GlyphAtlas::limitedUnits() const {
    const bool pictures = std::ranges::find(info_, PixelFormat::RGBA8, &Page::format) != info_.end();
    return units_ - (pictures ? kColorUnits : 0);
}

AtlasSlot GlyphAtlas::slotAt(std::size_t page, Point at, int w, int h) const {
    const auto size = static_cast<float>(pageSize_);
    return {pages_[page],
            {static_cast<float>(at.x + 1) / size, static_cast<float>(at.y + 1) / size, static_cast<float>(w) / size,
             static_cast<float>(h) / size},
            page};
}

std::optional<AtlasSlot> GlyphAtlas::add(int w, int h, std::span<const std::byte> coverage) {
    if (w <= 0 || h <= 0) return std::nullopt;
    const auto uw = static_cast<std::size_t>(w), uh = static_cast<std::size_t>(h);
    if (coverage.size() < uw * uh) return std::nullopt;
    const auto slot = place(PixelFormat::R8, w, h);
    if (!slot) return std::nullopt;

    const auto [page, at] = *slot;
    std::vector<std::byte> padded((uw + 2) * (uh + 2));
    for (std::size_t row = 0; row < uh; ++row)
        std::copy_n(coverage.begin() + static_cast<std::ptrdiff_t>(row * uw), uw,
                    padded.begin() + static_cast<std::ptrdiff_t>((row + 1) * (uw + 2) + 1));
    ctx_.updateTexture(pages_[page], at.x, at.y, w + 2, h + 2, padded);
    return slotAt(page, at, w, h);
}

std::optional<AtlasSlot> GlyphAtlas::addPicture(int w, int h, std::span<const std::byte> rgba) {
    if (w <= 0 || h <= 0) return std::nullopt;
    const auto uw = static_cast<std::size_t>(w), uh = static_cast<std::size_t>(h);
    if (rgba.size() < uw * uh * 4) return std::nullopt;
    const auto slot = place(PixelFormat::RGBA8, w, h);
    if (!slot) return std::nullopt;

    const auto [page, at] = *slot;
    std::vector<std::byte> padded((uw + 2) * (uh + 2) * 4);
    for (std::size_t y = 0; y < uh + 2; ++y)
        for (std::size_t x = 0; x < uw + 2; ++x) {
            const std::size_t sx = std::clamp<std::size_t>(x, 1, uw) - 1, sy = std::clamp<std::size_t>(y, 1, uh) - 1;
            const bool inside = x == sx + 1 && y == sy + 1;
            std::copy_n(rgba.begin() + static_cast<std::ptrdiff_t>((sy * uw + sx) * 4), inside ? 4 : 3,
                        padded.begin() + static_cast<std::ptrdiff_t>((y * (uw + 2) + x) * 4));
        }
    ctx_.updateTexture(pages_[page], at.x, at.y, w + 2, h + 2, padded);
    return slotAt(page, at, w, h);
}

void GlyphAtlas::reset() {
    const auto first = std::ranges::find(info_, PixelFormat::R8, &Page::format);
    if (first == info_.end()) {
        dropUnused({});
        return;
    }
    dropUnused(std::array{pages_[static_cast<std::size_t>(first - info_.begin())]});
    info_.front().packer.reset();
    // Re-zero the page in one upload, so a slot reused after reset has a zero border no matter what
    // an earlier, larger glyph left around it.
    ctx_.updateTexture(pages_.front(), 0, 0, pageSize_, pageSize_, clearPage(PixelFormat::R8));
}

std::size_t GlyphAtlas::dropUnused(std::span<const TextureId> inUse) {
    const std::size_t before = units_;
    std::size_t kept = 0;
    units_ = 0;
    for (std::size_t i = 0; i < pages_.size(); ++i) {
        if (!std::ranges::binary_search(inUse, pages_[i])) {
            ctx_.destroyTexture(pages_[i]);
            continue;
        }
        if (kept != i) {
            pages_[kept] = pages_[i];
            info_[kept] = std::move(info_[i]);
        }
        units_ += info_[kept].units();
        ++kept;
    }
    pages_.resize(kept);
    info_.erase(info_.begin() + static_cast<std::ptrdiff_t>(kept), info_.end());
    return before - units_;
}

}  // namespace wb::text::detail
