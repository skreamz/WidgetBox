#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/texture_id.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/world_anchor.hpp"

namespace wb {

/// @addtogroup game
/// @{

/// How a family of transient elements moves, pops and fades. Times are animation seconds.
/// addKind and setKind sanitise a kind: a non-finite field takes TransientKind{}'s value, a
/// negative spread counts as its magnitude, fadeFrom is clamped to [0, 1], and a non-positive
/// fontScale counts as 1. A seconds <= 0 expires at the first tick; a popSeconds <= 0 or a
/// popScale <= 0 draws at scale 1.
struct TransientKind {
    float seconds = 0.9f;
    Vec2 velocity{0, -48};  ///< layout units per second
    Vec2 gravity{0, 0};     ///< units per second squared
    float spread = 0;       ///< a random extra x velocity in [-spread, spread]
    float popScale = 1.5f, popSeconds = 0.12f;  ///< scale eases from popScale to 1 (OutCubic)
    float fadeFrom = 0.6f;  ///< fraction of the life where opacity starts falling to 0
    Color color{0, 0, 0, 0};  ///< alpha 0: the layer's style().foreground (icons: untinted)
    /// Multiplies style().fontSize for this kind's text, and the outline width and the shadow
    /// offset and blur of the layer's style (Style::textOutline, Style::textShadow) with it.
    float fontScale = 1;
    bool plusSign = false;  ///< spawnNumber: '+' before positive values
};

/// A kind registered with a TransientLayer. Id 0 is the default kind, which always exists.
enum class TransientKindId : std::uint16_t {};

/// A fixed-capacity pool of short-lived elements: damage numbers, short texts and icons that
/// rise, pop and fade, painted from cached glyph runs. One widget holds them all: spawning,
/// ticking and expiring call no measure() and allocate nothing once every glyph used has been
/// shaped (at each raster scale the pop passes through). Decoration: the layer is hidden from
/// screen readers (setAccessibilityHidden(true) in the constructor), and its entries are paint,
/// never nodes; announce what matters with Context::announce.
///
/// Spawning (pos is in the layer's frame, the frame of bounds()). A spawn fails (returns false)
/// for a non-finite position (or world point, checked before the projector runs), empty text, an unknown kind, an Invalid texture, a non-positive or non-finite
/// size, and (world) no projector, no window, or a projection that is nullopt, NaN or behind.
/// At capacity the oldest live entry is replaced. Text is copied into an inline buffer of kMaxText
/// bytes, truncated at a UTF-8 boundary; a number is formatted into one: '-', or '+' with
/// plusSign (for values above 0), then the digits. The random spread comes from a xorshift32
/// seeded by setSeed (default 0x9E3779B9; a seed of 0 counts as that default).
///
/// Motion at age a: offset = velocity * a + 0.5 * gravity * a^2 (velocity.x plus the spawn's
/// random spread); scale lerp(popScale, 1, OutCubic(min(a / popSeconds, 1))); opacity 1 until
/// fadeFrom * seconds, then linearly to 0 at seconds; the entry expires at a >= seconds (a dt
/// spike expires entries rather than extrapolating them). An entry is drawn centred on
/// origin + offset, under a transform that scales it about that centre and at its opacity, oldest
/// first (new ones on top), clipped to the layer's bounds. A world entry's origin is its last
/// projected point: the projection's viewport fraction of the window's layout size, mapped into
/// this frame. One that is behind, NaN or nullopt at a reproject() is skipped while it stays so,
/// and keeps ageing.
///
/// Paint: a number draws one cached run per character (as Counter does), text one cached run for
/// the whole string, an icon Painter::image. The font is the layer's style family at
/// style().fontSize * fontScale, in the kind's colour (alpha 0: style().foreground), with the
/// style's text outline and shadow scaled by fontScale as well.
///
/// Ticking: the layer ticks only while it has live entries and it and its ancestors are visible.
/// Hidden, its entries neither age nor paint; its first paint once shown again resumes them where
/// they were. Its ages advance by dt * effectiveTimeScale(): Animator::setTimeScale(0), or
/// setTimeScale(0) on the layer or an ancestor, freezes them. Not hit-tested.
class TransientLayer : public Widget {
public:
    static constexpr std::size_t kDefaultCapacity = 256, kMaxText = 23;

    TransientLayer();
    ~TransientLayer() override;

    /// Kinds. addKind returns the new kind's id (past 65535 kinds it adds nothing and returns the
    /// default kind's). setKind returns false for an unknown id; it applies to live entries too.
    ///@{
    TransientKindId addKind(const TransientKind& k);
    bool setKind(TransientKindId id, const TransientKind& k);
    ///@}

    /// Setup. setCapacity allocates once; n is clamped to [1, 4096], and shrinking keeps the
    /// newest entries.
    TransientLayer& setCapacity(std::size_t n);
    /// May be empty: world spawns then fail. Safe to call from the projector.
    TransientLayer& setProjector(WorldProjector p);
    /// Restarts the random spread's generator from `s` (0: the default seed), so a run of spawns
    /// repeats.
    TransientLayer& setSeed(std::uint32_t s);

    /// Spawning. Empty text is dropped (false). A braced point such as spawnNumber({x, y}, 5) is
    /// ambiguous between the Vec2 and Vec3 overloads (Vec3's z has a default): name the type,
    /// spawnNumber(wb::Vec2{x, y}, 5) for a point in the layer, wb::Vec3{x, y, z} for the world.
    bool spawnNumber(Vec2 pos, std::int64_t value, TransientKindId k = {});
    bool spawnText(Vec2 pos, std::string_view text, TransientKindId k = {});
    bool spawnIcon(Vec2 pos, TextureId tex, Rect uv, Size size, TransientKindId k = {});
    /// The same, following a world point through the projector (projected at once and at each
    /// reproject()), their motion added in layout units. The projector is user code: it may
    /// throw (nothing is spawned) or remove this layer (false).
    bool spawnNumber(Vec3 world, std::int64_t value, TransientKindId k = {});
    bool spawnText(Vec3 world, std::string_view text, TransientKindId k = {});
    bool spawnIcon(Vec3 world, TextureId tex, Rect uv, Size size, TransientKindId k = {});

    /// Projects every live world entry again. The projector may spawn, clear or remove this
    /// layer: an entry replaced meanwhile is not updated. If it throws, the entries not yet
    /// projected keep their origin and the exception propagates.
    void reproject();

    std::size_t liveCount() const { return count_; }
    std::size_t capacity() const { return entries_.size(); }
    void clear();

    /// The available size (non-finite axes 0): it fills like a stretched child.
    Size measure(Size available) override;
    std::string_view typeName() const override { return "TransientLayer"; }
    Role role() const override { return Role::Generic; }

protected:
    bool tick(float dt) override;
    void paintContent(Painter& p) override;

private:
    friend struct TestAccess;

    /// Every entry `dt` seconds older, the expired ones dropped. Returns whether one is left.
    bool age(float dt);
    /// Where an entry is drawn (paintContent, and tests through TestAccess).
    struct Placement {
        Vec2 centre{};
        float scale = 1, opacity = 0;
        bool shown = false;  ///< false: skipped (a world entry behind or unprojected, or out of range)
        double age = 0;
    };

    enum class Type : std::uint8_t { Number, Text, Icon };
    struct Entry {
        Vec2 origin{};
        Vec3 world{};
        float extraVx = 0;
        double age = 0;
        std::uint64_t serial = 0;
        TextureId tex{TextureId::Invalid};
        Rect uv{};
        Size size{};
        std::uint16_t kind = 0;
        Type type = Type::Number;
        bool isWorld = false;
        bool projected = true;  ///< a world entry's last projection was usable
        std::uint8_t len = 0;
        std::array<char, kMaxText> text{};
    };

    Placement placement(std::size_t i) const;
    Placement placementOf(const Entry& e) const;
    /// Claims the slot for a new entry (replacing the oldest at capacity) and fills its common
    /// fields; the caller fills the payload.
    Entry& push(Vec2 origin, std::uint16_t kind);
    void spawned();
    /// The window point of a usable projection of `world`, mapped into this frame; calls the
    /// projector (user code). False when unusable or when this layer died meanwhile.
    bool project(Vec3 world, Vec2& out);
    float nextSpread(float spread);
    bool shownChain() const;
    bool validKind(TransientKindId k) const { return static_cast<std::size_t>(k) < kinds_.size(); }

    std::vector<TransientKind> kinds_;
    std::vector<Entry> entries_;  ///< a ring: count_ live entries from head_, oldest first
    std::size_t head_ = 0, count_ = 0;
    std::uint64_t serial_ = 0;
    std::uint32_t rng_ = 0x9E3779B9u;
    std::shared_ptr<const WorldProjector> projector_;
    std::shared_ptr<bool> alive_;  ///< false once destroyed: projector calls hold a copy
    bool reprojecting_ = false;
    bool paused_ = false;  ///< stopped ticking while hidden: the next paint resumes
};

/// @}

}  // namespace wb
