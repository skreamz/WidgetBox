#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/geometry.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup game
/// @{

/// What the host's camera makes of a 3D position.
struct Projection {
    /// The point as a fraction of the WidgetBox window: (0, 0) is the top-left, (1, 1) the
    /// bottom-right; it may lie outside that range. Recipe from clip coordinates:
    /// x = clip.x / |clip.w| * 0.5 + 0.5, y = 0.5 - clip.y / |clip.w| * 0.5 (dividing by |w|
    /// keeps left as left for points behind the camera).
    Vec2 viewport{};
    /// The point is behind the camera (clip.w <= 0).
    bool behind = false;
    /// Distance from the camera in the host's world units; used only for fade, scale and
    /// maxDistance.
    float distance = 0;
};

/// Projects a world position. nullopt means "cannot project": the anchor hides.
using WorldProjector = std::function<std::optional<Projection>(Vec3)>;

/// What an anchor does when its target is behind the camera or outside the layer: hide, or
/// (Edge) stay at the layer's edge pointing toward the target (WorldAnchorLayer, "Edge
/// indicators").
enum class Offscreen : std::uint8_t { Hide, Edge };

/// How a widget follows a world position. A fade or scale pair whose near is not below its far,
/// or that is not finite, is off.
struct WorldAnchor {
    Vec3 position{};
    /// The point of the widget placed on the target, as fractions of its size.
    Vec2 pivot{0.5f, 1.0f};
    /// Layout units, added after the pivot.
    Vec2 offset{};
    Offscreen offscreen = Offscreen::Hide;
    /// Opacity 1 at <= fadeNear, 0 at >= fadeFar (linear between). Faded to 0 the anchor stays
    /// shown (onScreen() or atEdge()), but takes no pointer hits and is no focus or navigation
    /// target (focus already inside stays) until its opacity rises again.
    float fadeNear = std::numeric_limits<float>::infinity();
    float fadeFar = std::numeric_limits<float>::infinity();
    /// Scale 1 at <= scaleNear, minScale at >= scaleFar (linear between).
    float scaleNear = std::numeric_limits<float>::infinity();
    float scaleFar = std::numeric_limits<float>::infinity();
    /// A negative or non-finite value counts as 1.
    float minScale = 1;
    /// Beyond it the anchor hides.
    float maxDistance = std::numeric_limits<float>::infinity();
};

class WorldAnchorLayer;

namespace detail {
// The internal parent of one anchored widget (WorldAnchorLayer::addAnchored). It holds the
// anchor, the last projection and the placement; the layer moves it by render transform only.
class AnchorSlot final : public Widget {
public:
    AnchorSlot(WorldAnchorLayer& layer, const WorldAnchor& a);
    ~AnchorSlot() override;
    // The anchored widget's size (unbounded available size), {0, 0} without one.
    Size measure(Size available) override;
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "AnchorSlot"; }
    // The anchored widget, or null once it was removed or moved away.
    Widget* content() const { return children().empty() ? nullptr : children().front().get(); }

    WorldAnchor anchor;
    std::optional<Projection> projection;  ///< the last reproject()'s answer
    WorldAnchorLayer* layer;               ///< null once the layer is gone
    bool placedOnScreen = false;           ///< shown with its target inside the layer
    bool placedAtEdge = false;             ///< shown as an edge indicator
    // While placedAtEdge: the direction toward the target (degrees, 0 = right, clockwise) and
    // the arrow's centre in the layer's frame.
    float edgeAngle = std::numeric_limits<float>::quiet_NaN();
    Vec2 arrowAt{};

protected:
    // Removes this slot (deferred to afterLayout: removal runs no user code here).
    void childDetached(Widget& child) override;
    void afterLayout() override;
};
}  // namespace detail

/// Places widgets on 3D points through the host's projection callback.
///
/// Each widget added by addAnchored lives in an internal slot laid out once at its measured size;
/// the slot is then placed by its render transform (translate, scale about the pivot) and opacity,
/// so moving, fading and scaling anchors never relayouts. Hiding or showing one (a target leaving
/// or entering the view) re-arranges only this layer: its ancestors re-arrange from cache.
///
/// The host calls reproject() once per frame after moving its camera or targets; nothing calls it
/// on a timer, so a paused game still tracks and an idle editor costs nothing. A layout pass (a
/// window resize) re-places every anchor from its cached projection without calling the
/// projector.
///
/// An anchor hides (setVisible(false, Immediate) on its slot) when there is no projection (no
/// projector, nullopt, or not projected yet), when any field is NaN, when distance >
/// maxDistance, when the anchored widget itself is hidden (it then draws no edge arrow either;
/// an animated hide keeps the slot where it was until the widget's exit ghost has finished),
/// and in Hide mode when the point is behind the camera or outside the layer's
/// bounds. Removing or destroying the anchored widget removes its slot. The anchored widget's own
/// transform and opacity are kept (the slot's apply around them).
///
/// Edge indicators: an Offscreen::Edge anchor whose point is behind the camera, or outside the
/// clamp rect (the layer's bounds intersected with the window's safeRect(), inset by
/// edgeInset()), is placed on the clamp rect's boundary, on the ray from its centre toward the
/// target, with its centre there (pivot and offset are ignored) and then shifted to lie fully
/// inside. A point behind the camera turns around: the ray points down, keeping its side, so a
/// target behind is never drawn mid-screen. Coordinates too large to use clamp to the edge.
/// Distance fade and scale still apply. The layer draws an arrow (part "arrow") under the slots
/// on the boundary of the clamp rect inflated by edgeInset() / 2, turned to edgeAngle(): by
/// default a filled triangle pointing along +x in the part's background, 12 x 12 units, at the
/// anchor's fade opacity; a part skin replaces the triangle and turns with it. A degenerate
/// layer (smaller than twice the inset, or whose safe rect misses the layer) collapses the clamp
/// rect to a point or a line, so its edge anchors stack there.
class WorldAnchorLayer : public Widget {
public:
    static constexpr float kDefaultEdgeInset = 24;
    /// The arrow's size (layout units).
    static constexpr float kArrowSize = 12;

    WorldAnchorLayer();
    ~WorldAnchorLayer() override;

    /// May be empty: every anchor hides at the next reproject(). Safe to call from the projector
    /// (the running one finishes this reproject()).
    WorldAnchorLayer& setProjector(WorldProjector p);

    /// Creates a T (from args) anchored by a. It shows from the next reproject().
    template <class T, class... A>
    T& addAnchored(const WorldAnchor& a, A&&... args) {
        auto& slot = add<detail::AnchorSlot>(*this, a);
        try {
            return slot.add<T>(std::forward<A>(args)...);
        } catch (...) {
            slot.remove(Transition::Immediate);
            throw;
        }
    }
    /// The setters return false, and anchorOf null, for a widget not added through addAnchored
    /// (or since removed from its slot). setAnchor re-places w from its cached projection;
    /// setAnchorPosition (the hot path, no allocation) takes effect at the next reproject().
    ///@{
    bool setAnchor(const Widget& w, const WorldAnchor& a);
    bool setAnchorPosition(const Widget& w, Vec3 p);
    const WorldAnchor* anchorOf(const Widget& w) const;
    ///@}
    /// The anchored widgets still in this layer.
    std::size_t anchorCount() const;

    /// Projects every anchor whose widget is visible and places it. The projector may add or
    /// remove anchors, or remove this layer: a removed slot is never touched again, an added one
    /// is placed at the next reproject(). If it throws, the anchors not yet projected keep their
    /// placement and the exception propagates. Allocates nothing for an unchanged anchor set.
    void reproject();

    /// Edge indicators. The inset (layout units, default 24) keeps edge anchors clear of the
    /// layer's bounds; negative and non-finite values are ignored.
    WorldAnchorLayer& setEdgeInset(float units);
    float edgeInset() const { return edgeInset_; }
    /// Whether w is placed with its target inside the layer (not at the edge).
    bool onScreen(const Widget& w) const;
    /// Whether w is an edge indicator now.
    bool atEdge(const Widget& w) const;
    /// Degrees toward the target (0 = right, clockwise); NaN when w is not at the edge.
    float edgeAngle(const Widget& w) const;

    /// The available size (non-finite axes 0): it fills like a stretched child.
    Size measure(Size available) override;
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "WorldAnchorLayer"; }

protected:
    /// {"arrow"}.
    std::span<const std::string_view> styleParts() const override;
    /// The edge arrows.
    void paintContent(Painter& p) override;
    /// Applies visibility changes arrange() found (arrange runs no user code).
    void afterLayout() override;
    /// A slot moved elsewhere is forgotten.
    void childDetached(Widget& child) override;

private:
    /// @cond WB_INTERNAL
    friend class detail::AnchorSlot;
    /// @endcond

    detail::AnchorSlot* slotOf(const Widget& w) const;
    /// Places s from its cached projection. With mayToggle false (inside arrange) a needed
    /// visibility change is left for afterLayout().
    void place(detail::AnchorSlot& s, bool mayToggle);
    /// The bounds intersected with the window's safeRect() (in this frame), inset by edgeInset_.
    Rect clampRect() const;
    void forget(detail::AnchorSlot& s);

    std::shared_ptr<const WorldProjector> projector_;
    std::vector<detail::AnchorSlot*> scratch_;  ///< reproject()'s copy of the slots
    /// False once this layer is destroyed: reproject() holds a reference across user code.
    /// Allocated by the first reproject().
    std::shared_ptr<bool> alive_;
    bool reprojecting_ = false;
    float edgeInset_ = kDefaultEdgeInset;
    bool togglePending_ = false;
};

/// @}

}  // namespace wb
