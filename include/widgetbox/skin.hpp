#pragma once

#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string_view>

#include "widgetbox/color.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/texture_id.hpp"

namespace wb {

// Skins: images drawn in place of a part's fill (Style::skin), in place of its shape-drawn glyph
// (Style::mark) or in place of its focus ring (Style::focusRingSkin). Member initializers keep
// partial designated initialization warning-free.

/// A texture name interned by one Context (Context::textureName), meaningless in another.
/// `Invalid` (not `None`): X11 defines a `None` macro.
enum class TextureName : std::uint32_t { Invalid = 0 };

/// What a texture name resolves to. An empty `region` means the whole texture. `density` is
/// texture pixels per layout unit.
struct TextureRef {
    TextureId texture{TextureId::Invalid};
    Size textureSize{};
    Rect region{};
    float density = 1;
    friend constexpr bool operator==(const TextureRef&, const TextureRef&) = default;
};

/// The host's name-to-texture lookup (Context::setTextureResolver). nullopt means unresolved.
using TextureResolver = std::function<std::optional<TextureRef>(std::string_view name)>;

/// A flipbook laid out on a sheet. Frame i is the region moved by (i % columns) * (region.w + gap)
/// and (i / columns) * (region.h + gap); columns 0 means one row. `fps` frames per second; a
/// one-shot (loop false) holds its last frame. Idle: a painted looping flipbook (count > 1) is an
/// exception to the rest rule (a still window has needsRedraw() false and
/// Context::timeUntilNextTimer() nullopt): it wakes the host at each frame change while it is on
/// screen. A finished one-shot, or one hidden or scrolled out of view, asks for nothing.
struct SkinFrames {
    std::uint16_t count = 1, columns = 0, gap = 0;
    float fps = 12;
    bool loop = true;
    friend constexpr bool operator==(const SkinFrames&, const SkinFrames&) = default;
};

/// How a skin covers a part with a fill extent (a slider's fill, a progress bar's value):
/// Stretch lays it over the extent, Reveal lays it over the whole box and clips to the extent.
enum class SkinFit : std::uint8_t { Stretch, Reveal };

/// A nine-slice image. The first four fields keep their meaning and order from earlier layers.
/// `slice` and `region` are in texture pixels; `density` is texture pixels per layout unit, so the
/// corners measure slice / density layout units. An empty `region` means {0, 0, textureSize}.
/// A set `name` wins over `texture`: the textureSize and the base region then come from the
/// name's TextureRef, `region` (if set) is relative to the resolved region's origin, and
/// `density` multiplies the resolved one.
struct NineSlice {
    TextureId texture{TextureId::Invalid};
    Insets slice{};
    Size textureSize{};
    Rect region{};
    TextureName name{TextureName::Invalid};
    float density = 1;
    SkinFrames frames{};
    friend constexpr bool operator==(const NineSlice&, const NineSlice&) = default;
};

/// A code skin for one part in one state (Widget::setSkin). Each set field applies as the
/// StylePatch field of the same name; the clears win over a value set in the same entry, and
/// `effects` sets the part's whole Style::effects.
struct PartSkin {
    std::optional<NineSlice> skin{}, mark{}, focusRingSkin{};
    bool clearSkin = false, clearMark = false, clearFocusRingSkin = false;
    std::optional<Color> skinTint{}, markTint{};
    std::optional<TextureFilter> imageFilter{};
    std::optional<SkinFit> skinFit{};
    std::optional<Effects> effects{};
    friend bool operator==(const PartSkin&, const PartSkin&) = default;
};

namespace detail {

/// Cleans a skin in place:
/// - density: non-finite or <= 0 gives 1, capped at 16;
/// - frames: count clamped to [1, 1024]; columns 0 or above the count gives the count; gap capped
///   at 4096; fps non-finite or <= 0 gives 12, capped at 240;
/// - region: non-finite values give 0, negative sizes give 0; it is clamped to the texture, and an
///   empty result means the whole texture ({});
/// - frames: the count is cut to the frames whose rects fit inside the texture (at least 1);
/// - slices: non-finite or negative values give 0, and each pair (left and right, top and
///   bottom) is scaled down to fit the region.
/// The texture-relative steps (region, frame cut, slice fit) need the texture's size: they are
/// skipped while `name` is set (the size comes from the TextureRef) or the size is not positive
/// and finite. Sanitising twice changes nothing.
void sanitize(NineSlice& n);

/// The frame a flipbook shows `elapsed` seconds after its clock started, and the time to the
/// next change (infinite for one frame or a finished one-shot).
struct SkinFrameAt {
    std::uint16_t index = 0;
    double nextIn = std::numeric_limits<double>::infinity();
};
/// The index is floor(elapsed * fps): it wraps when looping and holds the last frame otherwise.
/// A negative or NaN `elapsed` counts as 0. The frames are read as sanitize leaves them (a count
/// of 0 counts as 1, an fps that is not positive and finite as 12, one above 240 as 240).
SkinFrameAt skinFrame(const SkinFrames& f, double elapsed);

/// Frame `index`'s rect in texture pixels (the index clamped to [0, count - 1]). An empty
/// region counts as the whole texture.
Rect frameRegion(const NineSlice& n, std::uint16_t index);

}  // namespace detail

}  // namespace wb
