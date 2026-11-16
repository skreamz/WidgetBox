#include "widgetbox/detail/effect_plan.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace wb::detail {

namespace {

// Bits of EffectPlan::layerNeedsRender while planning; reduced to 0 or 1 at the end.
constexpr std::uint8_t kRender = 1;        // a LayerContent pass this frame
constexpr std::uint8_t kHasBackdrop = 2;   // a Backdrop inside it, directly or nested
constexpr std::uint8_t kDrawn = 4;         // its composite is drawn this frame

// A blur or dilate radius in pixels: NaN and negatives are 0, at most kMaxBlurRadiusPx.
float blurRadius(float r) { return r > 0.f ? std::min(r, kMaxBlurRadiusPx) : 0.f; }

// 3 sigma (sigma = radius / 2), rounded up to whole pixels.
int threeSigma(float radiusPx) { return static_cast<int>(std::ceil(1.5f * blurRadius(radiusPx))); }

bool emptyRect(IRect r) { return r.w <= 0 || r.h <= 0; }

IRect intersect(IRect a, IRect b) {
    const int x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
    const int x1 = std::min(a.x + a.w, b.x + b.w), y1 = std::min(a.y + a.h, b.y + b.h);
    return {x0, y0, std::max(x1 - x0, 0), std::max(y1 - y0, 0)};
}

// The backdrop entry's rect padded by 3 sigma, before clamping to the target.
IRect paddedBackdrop(const DrawLayer& l) {
    const int by = threeSigma(l.fx.backdrop.radius);
    const IRect r = l.rect;
    if (emptyRect(r)) return {};
    return {r.x - by, r.y - by, r.w + 2 * by, r.h + 2 * by};
}

// A layer's frame as x0, y0, x1, y1: LayerFx::frame, or its texture rect when the frame is empty
// or not finite (a hand-built entry).
void frameOf(const DrawLayer& l, float (&dst)[4]) {
    const Rect& f = l.fx.frame;
    if (std::isfinite(f.x) && std::isfinite(f.y) && std::isfinite(f.w) && std::isfinite(f.h) && f.w > 0.f &&
        f.h > 0.f) {
        dst[0] = f.x;
        dst[1] = f.y;
        dst[2] = f.x + f.w;
        dst[3] = f.y + f.h;
        return;
    }
    const IRect t = layerTarget(l);
    dst[0] = static_cast<float>(t.x);
    dst[1] = static_cast<float>(t.y);
    dst[2] = static_cast<float>(t.x) + static_cast<float>(t.w);
    dst[3] = static_cast<float>(t.y) + static_cast<float>(t.h);
}

void store(float (&dst)[4], Color c) {
    dst[0] = static_cast<float>(c.r) / 255.f;
    dst[1] = static_cast<float>(c.g) / 255.f;
    dst[2] = static_cast<float>(c.b) / 255.f;
    dst[3] = static_cast<float>(c.a) / 255.f;
}

void push(EffectPlan& out, EffectPass::Kind kind, std::size_t layer, IRect target, std::uint8_t src,
          std::uint8_t dst, float radiusPx, std::uint8_t step = 0, std::uint8_t steps = 1) {
    out.passes.push_back({kind, static_cast<std::uint16_t>(layer), target, src, dst, radiusPx, step, steps});
}

// The passes of an Outline's dilate: one up to kDilateStepPx, else enough kDilateStepPx searches
// to cover a disc of r + 1/2 with a pixel to spare (at most 9 for r = 64).
int dilateSteps(float r) {
    constexpr auto step = static_cast<float>(kDilateStepPx);
    return r <= step ? 1 : static_cast<int>(std::ceil((r + 1.f) / step));
}

}  // namespace

void TextureGenerations::bump(TextureId id) {
    // Never 0 (of() for an unknown id), even past a wrap of the sequence.
    if (++next_ == 0) ++next_;
    entries_[id].generation = next_;
}

void TextureGenerations::forget(TextureId id) { entries_.erase(id); }

void TextureGenerations::setExternal(TextureId id, bool external) {
    if (external) {
        entries_[id].external = true;
        return;
    }
    if (const auto it = entries_.find(id); it != entries_.end()) it->second.external = false;
}

std::uint32_t TextureGenerations::of(TextureId id) const {
    const auto it = entries_.find(id);
    return it == entries_.end() ? 0 : it->second.generation;
}

bool TextureGenerations::external(TextureId id) const {
    const auto it = entries_.find(id);
    return it != entries_.end() && it->second.external;
}

void layerTextureKeys(const DrawList& list, const TextureGenerations& generations, std::vector<std::uint64_t>& out) {
    constexpr std::uint64_t kBasis = 14695981039346656037ull, kPrime = 1099511628211ull;
    const std::size_t n = list.layers.size();
    out.assign(n, kBasis);  // keeps the capacity
    // Folds texture `id` into the key of layer `owner` (index + 1) and of every layer enclosing
    // it, bounded so that a malformed parent cycle ends.
    const auto fold = [&](std::uint16_t owner, TextureId id) {
        if (id == TextureId::Invalid) return;
        const bool external = generations.external(id);
        const std::uint32_t words[2]{static_cast<std::uint32_t>(id), generations.of(id)};
        std::size_t at = owner;
        for (std::size_t steps = 0; at >= 1 && at <= n && steps < n; ++steps) {
            std::uint64_t& key = out[at - 1];
            if (external) {
                key = kUncacheableTextures;
            } else if (key != kUncacheableTextures) {
                for (const std::uint32_t w : words)
                    for (int b = 0; b < 4; ++b) {
                        key ^= (w >> (8 * b)) & 0xffu;
                        key *= kPrime;
                    }
                if (key == kUncacheableTextures) key = kUncacheableTextures - 1;  // only an external makes it
            }
            at = list.layers[at - 1].parent;
        }
    };
    for (const DrawCmd& c : list.commands) {
        if (c.effect == Effect::Textured || c.effect == Effect::SdfText) {
            fold(c.layer, c.texture);
        } else if (c.effect == Effect::Layer && c.ref >= 1 && c.ref <= n) {
            // A custom shader's composite samples its textures in the pass it is drawn in.
            const DrawLayer& sub = list.layers[c.ref - 1u];
            if (!isBackdrop(sub) && sub.fx.shader != ShaderId::Invalid)
                for (const TextureId t : sub.fx.shaderTextures) fold(c.layer, t);
        }
    }
}

bool isBackdrop(const DrawLayer& l) { return l.fx.backdropRect.w > 0.f && l.fx.backdropRect.h > 0.f; }

IRect layerTarget(const DrawLayer& l) {
    return {l.rect.x, l.rect.y, std::clamp(l.rect.w, 0, kMaxLayerExtent), std::clamp(l.rect.h, 0, kMaxLayerExtent)};
}

IRect backdropTarget(const DrawLayer& l, int targetW, int targetH) {
    IRect r = intersect(paddedBackdrop(l), {0, 0, std::max(targetW, 0), std::max(targetH, 0)});
    r.w = std::min(r.w, kMaxLayerExtent);
    r.h = std::min(r.h, kMaxLayerExtent);
    return emptyRect(r) ? IRect{} : r;
}

float spreadRadiusPx(const DrawLayer& l) { return blurRadius(l.fx.spreadFx.radius); }

void planEffects(const DrawList& list, int targetW, int targetH, std::span<const LayerCacheState> cached,
                 std::span<const std::uint64_t> textureKeys, EffectPlan& out) {
    out.passes.clear();
    out.any = false;
    const std::size_t n = list.layers.size();
    std::vector<std::uint8_t>& flags = out.layerNeedsRender;
    flags.assign(n, 0);  // keeps the capacity

    // Layers are recorded after the entries inside them, so one forward sweep marks every layer
    // enclosing a backdrop.
    for (std::size_t i = 0; i < n; ++i) {
        const DrawLayer& l = list.layers[i];
        const bool backdropInside = isBackdrop(l) || (flags[i] & kHasBackdrop) != 0;
        if (backdropInside && l.parent >= 1 && l.parent <= n) flags[l.parent - 1u] |= kHasBackdrop;
    }
    // Backwards (parents first): an entry's composite is drawn when its parent is the window or a
    // layer that renders; a drawn layer renders on a cache miss or with a backdrop inside.
    for (std::size_t i = n; i-- > 0;) {
        const DrawLayer& l = list.layers[i];
        const std::size_t parent = l.parent;  // index + 1; a valid parent comes later
        const bool drawn = parent == 0 || (parent <= n && parent - 1 > i && (flags[parent - 1] & kRender) != 0);
        if (isBackdrop(l)) {
            if (emptyRect(backdropTarget(l, targetW, targetH))) continue;
            out.any = true;
            if (drawn) flags[i] |= kDrawn;
            continue;
        }
        const IRect t = layerTarget(l);
        if (emptyRect(t)) continue;
        out.any = true;
        if (!drawn) continue;
        flags[i] |= kDrawn;
        const bool hit = i < cached.size() && i < textureKeys.size() && textureKeys[i] != kUncacheableTextures &&
                         cached[i].hash == l.contentHash && cached[i].w == t.w && cached[i].h == t.h &&
                         cached[i].textures == textureKeys[i] && !(flags[i] & kHasBackdrop);
        if (!hit) flags[i] |= kRender;
    }

    // In record order: every layer after the layers composited inside it (deepest first), and
    // every backdrop after the layers drawn before it, so its Capture sees their composites.
    using Kind = EffectPass::Kind;
    for (std::size_t i = 0; i < n; ++i) {
        if (!(flags[i] & kDrawn)) continue;
        const DrawLayer& l = list.layers[i];
        if (isBackdrop(l)) {
            const IRect t = backdropTarget(l, targetW, targetH);
            const float r = blurRadius(l.fx.backdrop.radius);
            push(out, Kind::Capture, i, t, kSlotWindow, kSlotBackdrop, r);
            if (r > 0.f) {
                push(out, Kind::BlurH, i, t, kSlotBackdrop, kSlotSpreadA, r);
                push(out, Kind::BlurV, i, t, kSlotSpreadA, kSlotBackdrop, r);
            }
            continue;
        }
        const IRect t = layerTarget(l);
        const bool renders = (flags[i] & kRender) != 0;
        if (renders) push(out, Kind::LayerContent, i, t, kSlotLayer, kSlotLayer, 0.f);
        if (l.fx.spread == 0xff) continue;
        const float r = spreadRadiusPx(l);
        // The spread result is cached with the layer: re-run it with the content, or when what it
        // depends on (kind and radius) changed.
        const bool spreadHit = !renders && i < cached.size() && cached[i].spreadKind == l.fx.spread &&
                               cached[i].spreadRadiusPx == r;
        if (spreadHit) continue;
        switch (static_cast<SpreadKind>(l.fx.spread)) {
            case SpreadKind::Glow:
            case SpreadKind::DropShadow:
                push(out, Kind::BlurH, i, t, kSlotLayer, kSlotSpreadA, r);
                push(out, Kind::BlurV, i, t, kSlotSpreadA, kSlotSpreadB, r);
                break;
            case SpreadKind::Outline: {
                // Ping-pong between slots 1 and 2 so that the last pass writes slot 1.
                const int steps = dilateSteps(r);
                std::uint8_t src = kSlotLayer;
                for (int k = 0; k < steps; ++k) {
                    const std::uint8_t dst = (steps - 1 - k) % 2 == 0 ? kSlotSpreadA : kSlotSpreadB;
                    push(out, Kind::Dilate, i, t, src, dst, r, static_cast<std::uint8_t>(k),
                         static_cast<std::uint8_t>(steps));
                    src = dst;
                }
                break;
            }
            default: break;  // not a spread kind
        }
    }
    for (std::uint8_t& f : flags) f = (f & kRender) != 0 ? 1 : 0;
}

void captureCommands(const DrawList& list, std::uint32_t backdropCmdIndex, std::vector<std::uint32_t>& out) {
    out.clear();
    if (backdropCmdIndex >= list.commands.size()) return;
    const DrawCmd& b = list.commands[backdropCmdIndex];
    if (b.effect != Effect::Backdrop) return;
    const std::size_t n = list.layers.size();
    // Whether `layer` is the backdrop's owner or one of its ancestors (bounded, so a malformed
    // parent cycle ends).
    auto isAncestor = [&](std::uint16_t layer) {
        std::uint16_t at = b.layer;
        for (std::size_t steps = 0; at != 0 && steps <= n; ++steps) {
            if (at == layer) return true;
            if (at > n) return false;
            at = list.layers[at - 1u].parent;
        }
        return false;
    };
    for (std::uint32_t i = 0; i < backdropCmdIndex; ++i) {
        const DrawCmd& c = list.commands[i];
        if (c.effect == Effect::Backdrop) continue;
        if (c.layer == 0 || isAncestor(c.layer)) out.push_back(i);
    }
}

void layerUniforms(const DrawLayer& l, OutputMode output, float sdrWhiteScale, LayerUniforms& out) {
    out = {};
    out.output = static_cast<std::int32_t>(output);
    out.colorKind = -1;
    out.spreadKind = -1;
    out.params2[0] = std::isfinite(sdrWhiteScale) && sdrWhiteScale > 0.f ? sdrWhiteScale : 1.f;
    const LayerFx& fx = l.fx;
    out.params3[0] = std::isfinite(fx.scale) && fx.scale > 0.f ? fx.scale : 1.f;

    if (isBackdrop(l)) {
        out.mode = static_cast<std::int32_t>(LayerMode::Backdrop);
        const Rect& r = fx.backdropRect;
        out.rect[0] = r.x;
        out.rect[1] = r.y;
        out.rect[2] = r.x + r.w;
        out.rect[3] = r.y + r.h;
        store(out.color, fx.backdrop.tint);
        out.params[0] = fx.backdropRadiusPx;
        // backdropTarget's origin: clamping to the target moves only a negative origin.
        const IRect padded = paddedBackdrop(l);
        const int x0 = std::max(padded.x, 0), y0 = std::max(padded.y, 0);
        out.params[1] = static_cast<float>(x0);
        out.params[2] = static_cast<float>(y0);
        // The captured size. backdropTarget also clips to the target's right and bottom edges, but
        // a fragment inside the target never reads past them, so this bound is exact for it.
        out.params3[1] = static_cast<float>(std::clamp(padded.x + padded.w - x0, 0, kMaxLayerExtent));
        out.params3[2] = static_cast<float>(std::clamp(padded.y + padded.h - y0, 0, kMaxLayerExtent));
        return;
    }

    out.mode = static_cast<std::int32_t>(fx.deform != 0xff ? LayerMode::LayerDeformed : LayerMode::Layer);
    const IRect t = layerTarget(l);
    out.rect[0] = static_cast<float>(t.x);
    out.rect[1] = static_cast<float>(t.y);
    out.rect[2] = static_cast<float>(t.x) + static_cast<float>(t.w);
    out.rect[3] = static_cast<float>(t.y) + static_cast<float>(t.h);
    frameOf(l, out.frame);

    if (fx.color <= static_cast<std::uint8_t>(ColorEffectKind::Shine)) {
        const ColorEffect& c = fx.colorFx;
        out.colorKind = fx.color;
        store(out.color, c.color);
        out.params[0] = c.amount;
        out.params[1] = c.width;
        // The shine band's position: held at `amount`, or crossing once every 1 / speed seconds.
        float band = c.amount;
        if (c.speed != 0.f) {
            const float cycles = fx.time * c.speed;
            band = std::isfinite(cycles) ? cycles - std::floor(cycles) : 0.f;
        }
        out.params[2] = band;
        // The seed's bits, unchanged (copied, never through a float value).
        std::memcpy(&out.params[3], &c.seed, sizeof c.seed);
        out.params2[1] = c.angle * (std::numbers::pi_v<float> / 180.f);
    }
    if (fx.spread <= static_cast<std::uint8_t>(SpreadKind::DropShadow)) {
        const SpreadEffect& s = fx.spreadFx;
        out.spreadKind = fx.spread;
        store(out.spreadColor, s.color);
        out.spreadColor[3] *= s.strength;
        out.params2[2] = s.offset.x;
        out.params2[3] = s.offset.y;
    }
}

void customUniforms(const DrawLayer& l, OutputMode output, float sdrWhiteScale, CustomUniforms& out) {
    out = {};
    const IRect t = layerTarget(l);
    const float rect[4]{static_cast<float>(t.x), static_cast<float>(t.y), static_cast<float>(t.x) + static_cast<float>(t.w),
                        static_cast<float>(t.y) + static_cast<float>(t.h)};
    std::memcpy(out.layerRect, rect, sizeof rect);
    frameOf(l, out.rect);
    const LayerFx& fx = l.fx;
    out.time = fx.time;
    out.opacity = fx.opacity;
    out.scale = std::isfinite(fx.scale) && fx.scale > 0.f ? fx.scale : 1.f;
    out.state = 0;
    std::memcpy(out.params, fx.shaderParams.data(), sizeof out.params);
    out.version = kCustomShaderAbi;
    out.output = static_cast<std::uint32_t>(output);
    out.sdrWhiteScale = std::isfinite(sdrWhiteScale) && sdrWhiteScale > 0.f ? sdrWhiteScale : 1.f;
}

bool isFragmentSpirv(std::span<const std::uint32_t> words) {
    constexpr std::uint32_t kMagic = 0x07230203u, kOpEntryPoint = 15, kFragment = 4;
    if (words.size() < 5 || words[0] != kMagic) return false;
    bool found = false;
    std::size_t i = 5;
    while (i < words.size()) {
        const std::uint32_t count = words[i] >> 16, op = words[i] & 0xffffu;
        if (count == 0 || count > words.size() - i) return false;
        // OpEntryPoint: model, id, then the NUL-terminated name.
        if (op == kOpEntryPoint && count >= 4 && words[i + 1] == kFragment) {
            char name[5]{};
            std::memcpy(name, &words[i + 3], 4);
            const bool terminated = count >= 5 && words[i + 4] == 0;
            if (std::memcmp(name, "main", 4) == 0 && terminated) found = true;
        }
        i += count;
    }
    return found;
}

void blurUniforms(const EffectPass& p, BlurUniforms& out) {
    out = {};
    const float r = blurRadius(p.radiusPx);
    out.radius = r;
    out.srcRect[2] = static_cast<float>(std::max(p.target.w, 0));
    out.srcRect[3] = static_cast<float>(std::max(p.target.h, 0));
    out.taps = 1;
    switch (p.kind) {
        case EffectPass::Kind::BlurH:
        case EffectPass::Kind::BlurV: {
            out.dir[p.kind == EffectPass::Kind::BlurH ? 0 : 1] = 1.f;
            out.sigma = r / 2.f;
            // The centre plus linear-filtered pairs out to 3 sigma: at most 1 + 48.
            out.taps = 1 + (threeSigma(r) + 1) / 2;
            break;
        }
        case EffectPass::Kind::Dilate:
            out.mode = 1;
            out.taps = p.steps <= 1 ? static_cast<std::int32_t>(std::ceil(r)) : kDilateStepPx;
            out.first = p.step == 0 ? 1 : 0;
            out.last = p.step + 1 >= p.steps ? 1 : 0;
            break;
        default: break;
    }
}

}  // namespace wb::detail
