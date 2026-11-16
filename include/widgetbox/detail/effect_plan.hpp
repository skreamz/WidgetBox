#pragma once
// GPU-free planning of a DrawList's offscreen effect passes (3c), shared by the GPU renderers
// (wb::sdl3 and wb::vulkan), and the std140 uniform blocks of src/shaders/layer.frag and
// blur.frag and of the custom-shader ABI. Plain data: nothing here touches a GPU API.
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "widgetbox/detail/render_plan.hpp"
#include "widgetbox/draw.hpp"

namespace wb::detail {

// Slots named by EffectPass::src and dst. Slots belong to one DrawList::layers entry and are sized
// like the pass target.
// - Persistent, cached with the layer (by key) across frames: slot 0 and the spread result (slot 2
//   for Glow and DropShadow, slot 1 for Outline). A frame that plans no pass for them composites
//   what they hold.
// - Per-frame scratch: slot 1 of a Glow or DropShadow (the blur's intermediate), slot 2 of an
//   Outline dilated in several passes (the chain's other half) and both slots of a backdrop (3 and
//   its intermediate 1), each per entry, kept until the frame's composites ran.
inline constexpr std::uint8_t kSlotLayer = 0;     // the layer texture
inline constexpr std::uint8_t kSlotSpreadA = 1;   // spread ping-pong; the dilated outline
inline constexpr std::uint8_t kSlotSpreadB = 2;   // the blurred glow or drop shadow; dilate scratch
inline constexpr std::uint8_t kSlotBackdrop = 3;  // the captured, then blurred, backdrop
inline constexpr std::uint8_t kSlotWindow = 0xff;  // a Capture's source: the window

// The largest spread or backdrop blur radius in pixels: sigma is at most 32.
inline constexpr float kMaxBlurRadiusPx = 64;

// The largest disc one Dilate pass searches, in pixels: an Outline wider than this dilates in
// several passes ((2 * 8 + 1)^2 = 289 fetches per pixel each), never one O(r^2) pass.
inline constexpr int kDilateStepPx = 8;

// One offscreen pass. `layer` is the index into DrawList::layers. `target` is in window pixels:
// the layer texture's rect for LayerContent and the spread passes, the captured rect for a
// backdrop's passes. `radiusPx` is the blur radius (sigma = radiusPx / 2) or the outline's whole
// dilate radius. `step` and `steps` number a Dilate chain (0 and 1 for every other pass).
// - LayerContent: draws the layer's own commands (sub-layer composites included) into slot 0.
// - BlurH, BlurV: a separable Gaussian, src to dst (spread: 0 -> 1 -> 2; backdrop: 3 -> 1 -> 3).
// - Dilate: a max over a disc of radiusPx (Outline), into slot 1. Up to kDilateStepPx it is one
//   pass, 0 -> 1. Wider, it is ceil((radiusPx + 1) / kDilateStepPx) passes searching
//   kDilateStepPx each, from slot 0, ping-ponging between slots 1 and 2 and ending in 1: each
//   pass carries, per pixel, the source texel that weighs most (its offset and alpha). The chain
//   matches one pass exactly for opaque sources; on antialiased rims at large radii it can
//   differ by about 0.2 alpha (blur.frag documents it). Slot 2 is scratch.
// - Capture: the window's commands before the Backdrop command, over the host scene image when
//   given, into slot 3 (src is kSlotWindow).
struct EffectPass {
    enum class Kind : std::uint8_t { LayerContent, BlurH, BlurV, Dilate, Capture };
    Kind kind;
    std::uint16_t layer;
    IRect target;
    std::uint8_t src, dst;
    float radiusPx;
    std::uint8_t step = 0, steps = 1;
};

// `passes` run in order. `layerNeedsRender` has one entry per DrawList::layers index: 1 when that
// layer has a LayerContent pass this frame, 0 for a cache hit, a backdrop entry or an empty layer.
// `any` is true when the list has at least one non-empty layer or backdrop to composite (possibly
// all cached, with no pass).
struct EffectPlan {
    std::vector<EffectPass> passes;
    std::vector<std::uint8_t> layerNeedsRender;
    bool any = false;
};

// A renderer's cache entry for one DrawList::layers index (looked up by key through its map). A
// default entry means not cached. `spreadKind` and `spreadRadiusPx` describe the cached spread
// result (LayerFx::spread and spreadRadiusPx() when its passes ran; 0xff for none): what the
// result depends on besides the content. Colour, strength and offset apply at composite.
struct LayerCacheState {
    std::uint64_t hash = 0;
    int w = 0, h = 0;
    std::uint64_t textures = 0;  // the layer's texture key (layerTextureKeys) when it rendered
    std::uint8_t spreadKind = 0xff;
    float spreadRadiusPx = 0;
};

// The texture key of a layer that samples an external (host) texture, directly or nested: never
// cached (3c R18), since the host may change the texture at any time.
inline constexpr std::uint64_t kUncacheableTextures = ~0ull;

// Per-texture generations (3d, replacing 3c R26's single generation): a renderer bumps an id when
// it creates, updates or binds it and forgets it when it destroys it, and a cached layer re-renders
// only when a texture it samples changed. Generations come from one sequence, so an id that is
// forgotten (of() 0) and created again never repeats a generation a cached key was made with.
// `external` marks an id bound to a host texture. Lookups allocate nothing; bump and setExternal
// allocate only for an id not seen before (a host call, never inside a frame).
class TextureGenerations {
public:
    void bump(TextureId id);
    void forget(TextureId id);
    void setExternal(TextureId id, bool external);
    // 0 for an id never bumped (or forgotten).
    std::uint32_t of(TextureId id) const;
    bool external(TextureId id) const;

private:
    struct Entry {
        std::uint32_t generation = 0;
        bool external = false;
    };
    std::unordered_map<TextureId, Entry> entries_;
    std::uint32_t next_ = 0;
};

// Clears `out` (keeping its capacity) and gives it one key per DrawList::layers index: FNV-1a 64
// over (id, generation) of each texture the layer's content samples, in command order, nested
// content included (a sub-layer's textures, and those its custom-shader composite binds, count
// for every layer enclosing it). Textured and SdfText commands sample their texture. The key is
// kUncacheableTextures when any of them is external. A layer that samples nothing gets the FNV
// offset basis; a backdrop entry's key is meaningless. Allocates only to grow `out`.
void layerTextureKeys(const DrawList& list, const TextureGenerations& generations, std::vector<std::uint64_t>& out);

// Whether `l` is a backdrop entry (one with a non-empty LayerFx::backdropRect; layers leave it
// unset) rather than a layer.
bool isBackdrop(const DrawLayer& l);

// The radius a layer's spread passes use: LayerFx::spreadFx.radius (pixels, scaled at paint), NaN
// and negatives 0, capped at kMaxBlurRadiusPx.
float spreadRadiusPx(const DrawLayer& l);

// The texture rect of layer `l`: its rect clamped to kMaxLayerExtent per axis (the Painter has
// already clamped it to the clip and the viewport padded by the spread). Empty when w or h is 0.
IRect layerTarget(const DrawLayer& l);

// The rect a backdrop entry captures: its rect (backdropRect rounded out and clipped), padded by
// 3 sigma rounded up, clamped to the target {0, 0, targetW, targetH} and kMaxLayerExtent.
IRect backdropTarget(const DrawLayer& l, int targetW, int targetH);

// Clears `out` (keeping its capacity) and plans the frame's offscreen passes. Layers are planned
// in DrawList::layers order: every layer after the layers composited inside it (deepest first)
// and every backdrop after the layers drawn before it, so a Capture sees finished composites.
// - A layer needs a LayerContent pass unless cached[i] matches its contentHash, its target's
//   size and textureKeys[i] (layerTextureKeys). A layer whose key is kUncacheableTextures always
//   does, as does a layer containing a Backdrop (directly or nested): its hash does not cover what
//   is behind the backdrop. `cached` and `textureKeys` may be shorter than the layers (a layer
//   missing from either is not cached).
// - A spread adds BlurH and BlurV (Glow, DropShadow) or its Dilate chain (Outline) with
//   radiusPx = spreadRadiusPx(), when the layer's LayerContent pass runs or cached[i]'s
//   spreadKind or spreadRadiusPx differ.
// - A backdrop adds Capture, then BlurH and BlurV unless its radius is 0, over backdropTarget,
//   radiusPx = the backdrop radius in pixels, capped likewise. Its Capture replays the scene image
//   and captureCommands().
// - An entry whose composite is not drawn this frame (its parent layer is a cache hit, or not
//   drawn itself) plans nothing, nor does an entry with an empty target.
// At most layers + 2 * blurred spreads + 9 * outlines + 3 * backdrops passes (an outline plans
// 1 pass up to 8 px and ceil((r + 1) / 8), at most 9, beyond). Allocates only to grow `out`.
void planEffects(const DrawList& list, int targetW, int targetH, std::span<const LayerCacheState> cached,
                 std::span<const std::uint64_t> textureKeys, EffectPlan& out);

// Clears `out` (keeping its capacity) and lists, in order, what the Capture of the Backdrop
// command list.commands[backdropCmdIndex] replays in window pixels (clipped to its rect, over the
// scene image): every earlier command whose `layer` is 0 or an ancestor of the backdrop (its
// owning layer, that layer's parent, and so on), Layer composites of finished layers included,
// Backdrop commands excluded. Empty when the index is not a Backdrop command. Exact because a
// layer's content precedes its composite.
void captureCommands(const DrawList& list, std::uint32_t backdropCmdIndex, std::vector<std::uint32_t>& out);

/// LayerUniforms::mode. Matches `mode` in src/shaders/layer.frag.
enum class LayerMode : std::int32_t {
    Layer = 0,          // samples the layer at texel centres (texelFetch at floor(uv * size))
    LayerDeformed = 1,  // a deformed mesh: linear filtering at uv
    Backdrop = 2,       // samples slot 3 at uv (window px) - params.yz, clipped to the rounded rect
};

/// The std140 LayerUniforms block of src/shaders/layer.frag (set 3, binding 0). Colours are
/// straight alpha, sRGB-encoded, 0..1. There is no opacity: a composite's opacity
/// (LayerFx::opacity) is its vertex colour, which the shader multiplies by.
/// Layer and LayerDeformed:
/// - rect: the layer texture's rect x0, y0, x1, y1 in window pixels;
/// - color: ColorEffect::color; spreadColor: SpreadEffect::color with its alpha times strength;
/// - params: x amount, y shine width (px), z shine band position (0..1 across: amount when speed
///   is 0, else fract(time * speed)), w the dissolve seed's bits (floatBitsToUint);
/// - params2: x SDR white scale, y shine angle (radians), zw the spread offset (px);
/// - colorKind: ColorEffectKind, -1 for none; spreadKind: SpreadKind, -1 for none.
/// Backdrop:
/// - rect: LayerFx::backdropRect x0, y0, x1, y1 in window pixels; color: the tint;
/// - params: x the corner radius (px), yz the captured rect's origin (backdropTarget; its size is
///   slot 3's size); params2.x the SDR white scale; colorKind and spreadKind -1.
/// `output` is the OutputMode, as in FragmentUniforms.
/// params3, every mode: x the raster scale (LayerFx::scale; non-finite or non-positive is 1),
/// which scales Dissolve's 8 px cells and 2 px edge (logical px) to layer pixels. Backdrop also
/// sets yz: the captured rect's size (backdropTarget's, as far as it bounds texels a fragment
/// inside the target can read: the padded rect from its clamped origin, capped at
/// kMaxLayerExtent), which the shader clamps its lookups to; w is reserved (0).
/// frame, Layer and LayerDeformed: LayerFx::frame x0, y0, x1, y1 in window pixels (the rect when
/// the frame is empty or not finite). Dissolve's cells and Shine's band are laid out over it, so
/// they stay with the widget while a clip cuts `rect`: the shader offsets its layer pixel by
/// rect.xy - frame.xy. Backdrop: zero.
struct LayerUniforms {
    float rect[4];
    float color[4];
    float spreadColor[4];
    float params[4];
    float params2[4];
    std::int32_t mode, output, colorKind, spreadKind;
    float params3[4];
    float frame[4];
};
static_assert(sizeof(LayerUniforms) == 128);

/// The std140 BlurUniforms block of src/shaders/blur.frag (set 3, binding 0).
/// - dir: (1, 0) for BlurH, (0, 1) for BlurV, (0, 0) for Dilate;
/// - sigma: radius / 2 (Gaussian); radius: radiusPx (Dilate: the outline's whole radius, which
///   every pass of its chain weighs by);
/// - srcRect: the source texels sampled, x0, y0, x1, y1 (the whole pass target; samples clamp to
///   it);
/// - mode: 0 Gaussian, 1 Dilate; taps: Gaussian samples per side including the centre (linear
///   pairs: 1 + ceil(ceil(3 sigma) / 2), at most 49), or the texels this Dilate pass searches
///   per side: ceil(radius) for a single pass, kDilateStepPx in a chain;
/// - first: Dilate, 1 when the source is the layer (its alpha seeds the search), 0 when it is an
///   earlier pass of the chain; last: Dilate, 1 when the pass writes the outline's coverage, 0
///   when it writes the chain's carried texel. Both 0 for a blur.
struct BlurUniforms {
    float dir[2];
    float sigma;
    float radius;
    float srcRect[4];
    std::int32_t mode, taps, first, last;
};
static_assert(sizeof(BlurUniforms) == 48);

/// The custom-shader ABI version (CustomUniforms::version).
inline constexpr std::uint32_t kCustomShaderAbi = 1;

/// The std140 CustomUniforms block of include/widgetbox/shaders/custom_effect.glsl (set 3,
/// binding 0): the custom-shader ABI, version kCustomShaderAbi. The GLSL block uses these names,
/// except `output`, a reserved word in GLSL, which is `outputMode` there.
/// - rect: the widget's unclipped frame x0, y0, x1, y1 in window pixels (LayerFx::frame; the
///   layer texture's rect when the frame is empty or not finite); layerRect: the layer texture's
///   rect (DrawLayer::rect, clipped), which uv spans;
/// - time: Context::time() at paint (s); opacity: LayerFx::opacity (already in the vertex
///   colour); scale: the raster scale; state: the widget's state bits (0 in ABI 1);
/// - params: CustomShader::params; version: kCustomShaderAbi;
/// - output: the target's OutputMode (Encoded, Linear or LinearScaled) and sdrWhiteScale its SDR
///   white scale (LinearScaled), which wbOutput() applies as ui.frag and layer.frag do;
/// - pad, pad2: reserved, zero.
struct CustomUniforms {
    float rect[4];
    float layerRect[4];
    float time, opacity, scale;
    std::uint32_t state;
    float params[16];
    std::uint32_t version;
    std::uint32_t output;
    float sdrWhiteScale;
    std::uint32_t pad;
    float pad2[12];
};
static_assert(sizeof(CustomUniforms) == 176);

/// Fills the CustomUniforms of a layer's composite through a custom shader. A non-finite or
/// non-positive sdrWhiteScale or LayerFx::scale is 1.
void customUniforms(const DrawLayer& l, OutputMode output, float sdrWhiteScale, CustomUniforms& out);

/// Whether `words` is a SPIR-V module (its magic number, and every instruction within the span)
/// with an OpEntryPoint of the Fragment execution model named "main": what a custom shader must
/// be. Reads nothing past the span.
bool isFragmentSpirv(std::span<const std::uint32_t> words);

/// Fills the LayerUniforms of a layer's composite, or of a backdrop entry's (Backdrop mode). A
/// non-finite or non-positive sdrWhiteScale is 1.
void layerUniforms(const DrawLayer& l, OutputMode output, float sdrWhiteScale, LayerUniforms& out);

/// Fills the BlurUniforms of a BlurH, BlurV or Dilate pass.
void blurUniforms(const EffectPass& p, BlurUniforms& out);

}  // namespace wb::detail
