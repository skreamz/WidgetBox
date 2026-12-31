// Texture names and the host resolver (context.hpp, "Texture names").
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "texture_size.hpp"
#include "widgetbox/context.hpp"

namespace wb {

namespace {

// The resolver's result made safe to draw with, or nullopt when it counts as unresolved.
std::optional<TextureRef> sanitized(std::optional<TextureRef> r) {
    if (!r || r->texture == TextureId::Invalid) return std::nullopt;
    const float texW = r->textureSize.w, texH = r->textureSize.h;
    if (!(std::isfinite(texW) && texW > 0) || !(std::isfinite(texH) && texH > 0)) return std::nullopt;
    const Rect g = r->region;
    if (std::isfinite(g.x) && std::isfinite(g.y) && std::isfinite(g.w) && std::isfinite(g.h) && g.w > 0 &&
        g.h > 0) {
        const float x0 = std::clamp(g.x, 0.f, texW), y0 = std::clamp(g.y, 0.f, texH);
        const float x1 = std::clamp(g.x + g.w, 0.f, texW), y1 = std::clamp(g.y + g.h, 0.f, texH);
        r->region = x1 > x0 && y1 > y0 ? Rect{x0, y0, x1 - x0, y1 - y0} : Rect{};
    } else {
        r->region = {};
    }
    if (!(std::isfinite(r->density) && r->density > 0)) r->density = 1;
    return r;
}

// Sets a flag for a scope (exception-safe).
struct FlagScope {
    explicit FlagScope(bool& f) : flag(f) { flag = true; }
    ~FlagScope() { flag = false; }
    FlagScope(const FlagScope&) = delete;
    FlagScope& operator=(const FlagScope&) = delete;
    bool& flag;
};

}  // namespace

void Context::setTextureResolver(TextureResolver r) {
    if (resolvingTextureNames_) return;
    textureResolver_ = std::move(r);
    markTextureNamesPending();
}

TextureName Context::textureName(std::string_view name) {
    if (name.empty()) return TextureName::Invalid;
    if (const auto it = textureNameIds_.find(name); it != textureNameIds_.end()) return it->second;
    const auto id = static_cast<TextureName>(static_cast<std::uint32_t>(textureNames_.size() + 1));
    TextureNameEntry& e = textureNames_.emplace_back(TextureNameEntry{std::string(name), std::nullopt, true});
    try {
        textureNameIds_.emplace(std::string_view(e.text), id);
    } catch (...) {
        textureNames_.pop_back();
        throw;
    }
    textureNamesPending_ = true;
    return id;
}

std::pair<TextureName, bool> Context::resolveTextureName(std::string_view name) {
    if (resolvingTextureNames_ || name.empty()) return {TextureName::Invalid, false};
    const TextureName id = textureName(name);
    const auto i = static_cast<std::size_t>(id) - 1;
    textureNames_[i].pending = false;
    return {id, resolveTextureEntry(i)};
}

void Context::refreshTextureNames() {
    if (resolvingTextureNames_) return;
    markTextureNamesPending();
}

void Context::refreshTextureName(std::string_view name) {
    if (resolvingTextureNames_) return;
    const auto it = textureNameIds_.find(name);
    if (it == textureNameIds_.end()) return;
    textureNames_[static_cast<std::size_t>(it->second) - 1].pending = true;
    textureNamesPending_ = true;
}

const TextureRef* Context::lookupTexture(TextureName name) const {
    const auto i = static_cast<std::size_t>(name);
    if (i == 0 || i > textureNames_.size()) return nullptr;
    const auto& ref = textureNames_[i - 1].ref;
    return ref ? &*ref : nullptr;
}

std::string_view Context::textureNameText(TextureName name) const {
    const auto i = static_cast<std::size_t>(name);
    if (i == 0 || i > textureNames_.size()) return {};
    return textureNames_[i - 1].text;
}

void Context::markTextureNamesPending() {
    for (TextureNameEntry& e : textureNames_) e.pending = true;
    textureNamesPending_ = !textureNames_.empty();
}

void Context::bindTextureName(std::size_t i, const std::optional<TextureRef>& next) {
    std::optional<TextureRef>& ref = textureNames_[i].ref;
    if (ref == next) return;
    const Size before = detail::textureShownSize(ref ? &*ref : nullptr);
    ref = next;
    requestRedraw();
    if (detail::textureShownSize(next ? &*next : nullptr) != before)
        textureSizeChanged_.emit(static_cast<TextureName>(i + 1));
}

bool Context::resolveTextureEntry(std::size_t i) {
    std::optional<TextureRef> next;
    if (textureResolver_) {
        try {
            const FlagScope scope(resolvingTextureNames_);
            // The entry's text never moves (a deque), even when the resolver interns names.
            next = sanitized(textureResolver_(textureNames_[i].text));
        } catch (...) {
            bindTextureName(i, std::nullopt);
            throw;
        }
    }
    bindTextureName(i, next);
    return next.has_value();
}

void Context::resolvePendingTextureNames() {
    imageNamePending_ = false;  // every name followed by now is resolved below
    if (textureNamesPending_) {
        // Marks made while resolving (a destroyTexture or a signal handler's refresh) set the flag
        // again; an entry marked before the scan reaches it is resolved in this pass.
        textureNamesPending_ = false;
        const bool asking = static_cast<bool>(textureResolver_);
        try {
            // By index: the resolver and the signal's handlers may intern names.
            for (std::size_t i = 0; i < textureNames_.size(); ++i) {
                if (!textureNames_[i].pending) continue;
                textureNames_[i].pending = false;
                if (!resolveTextureEntry(i) && asking) textureNameUnresolved.emit(textureNames_[i].text);
            }
        } catch (...) {
            textureNamesPending_ = true;  // the names after the throwing one resolve next update
            throw;
        }
    }
    checkWindowScales();
}

float Context::largestWindowScale() const {
    if (windowPtrs_.empty()) return 1;
    float s = 0;
    for (const Window* w : windowPtrs_) s = std::max(s, w->dpiScale() * userScale());
    return s;
}

void Context::checkWindowScales() {
    const float s = largestWindowScale();
    if (s == emittedWindowScale_) return;
    emittedWindowScale_ = s;
    windowScalesChanged.emit();
}

}  // namespace wb
