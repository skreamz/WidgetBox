#pragma once

#include <array>
#include <cstdint>
#include <exception>
#include <functional>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <memory>
#include <optional>
#include <vector>

#include "widgetbox/animation.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/transform.hpp"
#include "widgetbox/widget_state.hpp"

namespace wb {
class Context;
class Widget;
enum class LayoutDirection : std::uint8_t;  // widget.hpp
}  // namespace wb

namespace wb::detail {

// Everything a Painter grows while painting: its clip, transform and opacity stacks and the
// tessellation scratch. A window keeps one (Context::paintWindow) and reuses it frame to frame,
// so a steady-state frame allocates nothing. A Painter clears the stacks when it starts.
// An open Painter::beginLayer: where its content starts in the DrawList and what endLayer needs.
struct PainterLayer {
    Effects fx{};             // sanitised copy
    Rect logical{};           // the layer's logical bounds (empty: the layer emits nothing)
    Rect frame{};             // `logical` in device pixels (LayerFx::frame before the padding)
    std::uint64_t key = 0;
    std::size_t firstCmd = 0, firstVertex = 0, firstIndex = 0, firstLayer = 0;
    Rect parentClip{};        // the clip at beginLayer: the composite's
    std::size_t opacityDepth = 0;  // the opacity stack's size before the layer's reset marker
    std::size_t prevOpacityFloor = 0;
    float opacity = 1;        // the opacity at beginLayer: the composite's
    float scale = 1;          // the raster scale at beginLayer
    std::uint16_t parentLayer = 0;  // the layer id the composite is drawn in
    bool passthrough = false;  // over the id limits: the content is drawn into the parent instead
};

// A vertex of PainterScratch::mesh: pixels before the residual, and how much of the colour's alpha
// it takes (1 solid, 0 the outside of the fringe).
struct MeshVertex {
    Vec2 pos{};
    float coverage = 0;
};

struct PainterScratch {
    std::vector<Rect> clips;        // physical pixels; the viewport first
    std::vector<Affine2> transforms;  // composed layout-to-layout matrices; empty is the identity
    std::vector<float> opacities;   // composed; empty is 1 (a layer pushes a 1 that resets it)
    std::vector<PainterLayer> layers;  // open beginLayer calls, innermost last
    // Tessellation (each primitive clears what it uses).
    std::vector<Vec2> outline;   // roundedOutline's points
    std::vector<Vec2> arc;       // roundedOutline's points before duplicates are removed
    std::vector<Vec2> normals;   // outwardNormals' result
    std::vector<Vec2> edges;     // outwardNormals' edge normals
    std::vector<Vec2> polyline;  // strokePolyline's points in physical pixels
    std::vector<Vec2> segments;  // strokePolyline's segment normals
    // painter_shapes.cpp: the mesh, and what building it needs (one entry per outline point).
    std::vector<MeshVertex> mesh;
    std::vector<std::uint32_t> meshIndices;
    std::vector<double> meshAlong;  // each mesh vertex's place along a gradient: 0 at its start, 1 at its end
    std::vector<Vec2> inward, outward;      // miter vectors (both point outwards) for a 1 px offset
    std::vector<Vec2> solid, clear;         // the outline moved inwards and outwards
    std::vector<float> inwardBy, outwardBy;  // the part of each miter that is safe to move by, 0..1
    std::vector<std::uint32_t> ringPrev, ringNext, reflex, triangles;  // ear clipping
    std::vector<std::uint32_t> cellStart, cellHeld, cellItems, cellPlace;       // its grid of reflex corners
    std::vector<std::uint32_t> earQueue, earBlocked, earAfter, earBefore;       // the corners to test, and what blocks them
    std::vector<std::uint8_t> earQueued;
    std::size_t steps = 0;      // the work clipEars did so far, for tests
    std::size_t stepLimit = 0;  // when set, clipEars' limit instead of its own, for tests
    struct Run {
        float lo = 0, hi = 0;
        std::uint32_t count = 0;
    };
    std::vector<Run> runs;              // fillArea: points that share an x
    std::vector<std::uint32_t> fine;    // fillArea: the first and last points of the stretches finer than a pixel
};

std::unique_ptr<PainterScratch, PainterScratchDeleter> makePainterScratch();

// The properties an animation instance can own on a widget's owner array: every AnimProperty
// but Custom (whose owners live in the host property entries). Listed, so the array depends on
// neither the enumerators' order nor their values: a new property is added here too.
// ShaderParam stays last: its 16 indices own kShaderParams entries from its own on.
inline constexpr AnimProperty kOwnedPropertyList[] = {
    AnimProperty::TranslateX,   AnimProperty::TranslateY,   AnimProperty::ScaleX,
    AnimProperty::ScaleY,       AnimProperty::Rotate,       AnimProperty::OriginX,
    AnimProperty::OriginY,      AnimProperty::Opacity,      AnimProperty::Background,
    AnimProperty::Foreground,   AnimProperty::BorderColor,  AnimProperty::Radius,
    AnimProperty::EffectAmount, AnimProperty::SpreadRadius, AnimProperty::SpreadStrength,
    AnimProperty::DeformAmplitude, AnimProperty::DeformPhase, AnimProperty::BackdropRadius,
    AnimProperty::EffectColor,  AnimProperty::SkinTint,     AnimProperty::SkinFrame,
    AnimProperty::ShaderParam,
};
inline constexpr std::size_t kOwnedProperties = std::size(kOwnedPropertyList);
// A custom shader's params (CustomShader::params).
inline constexpr std::size_t kShaderParams = 16;
// The owner array: one entry per listed property, the ShaderParam one per index.
inline constexpr std::size_t kOwnerSlots = kOwnedProperties + kShaderParams - 1;
// p's index in the owner array (ShaderParam: its index 0's); kOwnedProperties for Custom (or a
// value not listed).
constexpr std::size_t ownedIndex(AnimProperty p) {
    for (std::size_t i = 0; i < kOwnedProperties; ++i)
        if (kOwnedPropertyList[i] == p) return i;
    return kOwnedProperties;
}
static_assert(ownedIndex(AnimProperty::Custom) == kOwnedProperties);
static_assert(ownedIndex(AnimProperty::ShaderParam) == kOwnedProperties - 1);

// The index a ShaderParam track names (AnimationTrack::custom): exactly "0" to "15" (no sign,
// space or leading zero); nullopt otherwise.
constexpr std::optional<std::uint32_t> shaderParamIndex(std::string_view s) {
    if (s.empty() || s.size() > 2 || (s.size() == 2 && s[0] == '0')) return std::nullopt;
    std::uint32_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return std::nullopt;
        v = v * 10 + static_cast<std::uint32_t>(c - '0');
    }
    if (v >= kShaderParams) return std::nullopt;
    return v;
}

// The animated effect values (AnimProperty::EffectAmount .. EffectColor, ShaderParam), fields of
// WidgetVisual::effectValues: 0 the colour slot's amount, 1 the spread's radius, 2 its strength,
// 3 the deform's amplitude, 4 its phase, 5 the backdrop's radius, 6 the colour slot's colour
// (WidgetVisual::effectColor), and kShaderParamField + n the custom shader's param n.
inline constexpr std::uint8_t kEffectColorField = 6;
inline constexpr std::uint8_t kShaderParamField = 7;
inline constexpr std::size_t kEffectFields = kShaderParamField + kShaderParams;
static_assert(kEffectFields <= 32);  // a bit each in WidgetVisual::effectAnimated

// Which animation instance drives a property: a slot of AnimatorCore and its generation
// (generation 0: none).
struct AnimOwner {
    std::uint32_t slot = 0;
    std::uint32_t generation = 0;
};

// A host property (Widget::setAnimatableProperty). The callables are shared so that a call keeps
// them alive while the property is replaced or removed from inside it (a copy of the shared_ptr
// does not allocate). Entries are never erased (an empty `set` marks a removed one), so the
// index a running track holds stays valid; a removed entry no instance owns is reused by the
// next new name.
struct HostProperty {
    std::string name;
    std::shared_ptr<std::function<void(float)>> set;
    std::shared_ptr<std::function<float()>> get;
    AnimOwner owner{};  // the instance driving it
};

// The animated style values: fields 0..3 (AnimProperty::Background .. Radius), 4 (SkinTint,
// Style::skinTint) and 5 (SkinFrame, which has no Style field: the skin paint helpers read it
// through kSkinFrameField). Colour fields are 0, 1, 2 and 4.
inline constexpr std::size_t kStyleFields = 6;
inline constexpr std::uint8_t kSkinTintField = 4;
inline constexpr std::uint8_t kSkinFrameField = 5;

// A widget's visual state beyond its style (Widget::visual_, allocated on first use): the render
// transform and opacity, the animation bookkeeping, the animated style values and the host
// properties.
// One Widget::setSkin entry: the part's slot (detail::PartSlot), the states it needs, and the skin.
struct CodeSkin {
    std::uint8_t slot = 0;
    WidgetStates states{};
    PartSkin skin{};
};

// One Widget::setStylePatch entry: the part's slot, the states it needs, and the patch.
struct CodeStylePatch {
    std::uint8_t slot = 0;
    WidgetStates states{};
    StylePatch patch{};
};

// What something has had of a round's time ahead of the steps that bring it.
struct RoundShare {
    std::uint64_t round = 0;  // `given` counts in this round (AnimatorCore::round) only
    // Real seconds that no step of the round has brought yet (AnimatorCore::spend takes them off);
    // kBegun: it began in the round, and has no part in the time before.
    double given = 0;
    std::uint64_t had = 0;  // it has had all of the time owed under this number (AnimatorCore::owing)
    static constexpr double kBegun = std::numeric_limits<double>::infinity();
};

struct WidgetVisual {
    RenderTransform transform{};
    float opacity = 1;
    // Widget::setHitSlop (each edge >= 0), and how many direct children have a slop (the hit
    // test's slop pass runs only at a widget where this is not 0).
    Insets hitSlop{};
    std::uint32_t slopChildren = 0;
    // The instance driving each property (the newest wins; AnimatorCore).
    std::array<AnimOwner, kOwnerSlots> owners{};
    // Animated style values: bit i set when field i (background, foreground, border, radius,
    // skin tint, skin frame) is overridden. While `styleApplied`, Widget::style_.self.current
    // holds the overrides and themeColors/themeRadius the values they replaced (indexed by field;
    // the skin frame replaces no Style field, so it is never applied or unapplied).
    std::uint8_t styleOverrides = 0;
    bool styleApplied = false;
    std::array<Color, kStyleFields> overrideColors{}, themeColors{};
    float overrideRadius = 0, themeRadius = 0;
    float overrideSkinFrame = 0;
    std::vector<HostProperty> hostProperties;
    // The pooled instances (running or awaiting their callback) that list this widget among
    // their targets or as their origin: one slot index per reference, in no order. Teardown,
    // theme restarts and stopAll visit these, never the whole pool. Keeps its capacity.
    std::vector<std::uint32_t> instances;
    // In AnimatorCore::ticks, at tickIndex, while ownTick or effectTick is set.
    bool ticking = false;
    // Widget::startTicking: Widget::tick runs (until it returns false).
    bool ownTick = false;
    // Widget::startEffectTick: the effects are time-driven and the widget drawn (each step
    // checks again and drops it otherwise). Only requests redraws.
    bool effectTick = false;
    // Set when paintTree paints the widget past its ink and clip cull (and by startEffectTick);
    // each step clears it, and drops the effect tick of a widget it finds clear: one not painted
    // since the step before (scrolled out, say) requests no more redraws.
    bool effectPainted = false;
    std::uint32_t tickIndex = 0;
    // Widget::sleepTicking: the animation seconds left before the next tick, and those slept
    // so far (the next tick's dt includes them).
    double tickSleep = 0, tickSlept = 0;
    // Of tickSlept, what is not for the animation of the next tick: what Widget::takeRest gave out
    // ahead, and what comes late for one that began in the round.
    double tickTaken = 0;
    // What tickSlept has of the round's time already (AnimatorCore::keepRest).
    RoundShare tickShare;
    // Frozen after a rest: the next step ticks it once more, for the time before (AnimatorCore::hold).
    bool tickHeld = false;
    // While Widget::tick runs (tickDt, else 0): the shares of its dt that belong to an animation begun
    // in this round, and that no takeRest gave out (Widget::dueOf, which sets tickGiven).
    double tickDt = 0, tickFresh = 1, tickDue = 1;
    bool tickGiven = false;
    // Widget::onTick: the handler (shared, so the base tick keeps it alive while it runs, even
    // if it replaces or removes itself), and whether it waits for a window to start ticking.
    std::shared_ptr<std::function<bool(float)>> tickFn;
    bool tickFnPending = false;
    std::uint64_t tickFnSet = 0;  // the round in which it was set
    // Triggers (Style::triggers): how many running instances a trigger started on this widget
    // (theme restarts look for them), and whether a style snap asked to restart them.
    std::uint32_t triggerInstances = 0;
    bool restartPending = false;
    // An exit (Widget::remove, setVisible(false)): the instance playing it, and whether the
    // widget is removed when it ends. In AnimatorCore::exits while `exiting`.
    bool exiting = false;
    bool exitRemoves = false;
    AnimOwner exit{};
    // The direction it was last laid out in: it, and what is in it, is painted so while `exiting`.
    LayoutDirection exitDirection{};
    // Widget::setEffects: the code override, sanitised (nullopt: the style's effects).
    std::optional<Effects> effectsOverride{};
    // Animated effect values: bit i set when field i (kEffectFields) is animated. Each replaces
    // its field of the resolved effects while that slot is set; Widget::effects() then returns
    // `animatedEffects`, rebuilt (and sanitised) by each call.
    std::uint32_t effectAnimated = 0;
    std::array<float, kEffectFields> effectValues{};
    Color effectColor{};
    Effects animatedEffects{};
    // Animated skins: the Context::time() of the next frame change of anything the widget drew
    // in its last paint (paintTree sets it to +inf before painting the widget and the skin paint
    // helpers lower it), and Window::paintCount() of that paint. A finite value starts the
    // visual tick (effectTick): each step requests a redraw once time() reaches it, and drops the
    // tick when the widget's window painted a frame without painting the widget, when it is no
    // longer drawn, or when no image of it animates any more.
    double skinNextFrame = std::numeric_limits<double>::infinity();
    std::uint64_t paintedAt = 0;
    // Widget::setSkin: the code skins in the order they were first set (resolution orders them by
    // state count, ties in this order). Allocates when an entry is added, never when applied.
    std::vector<CodeSkin> skins;
    // Widget::setStylePatch: the style patches in the order they were first set, applied after
    // `skins` by the same ordering rule.
    std::vector<CodeStylePatch> patches;
    // Bumped by every change of `skins` or `patches` (Widget::codeSkinVersion).
    std::uint64_t skinVersion = 0;
};

// Whether a toolkit overlay close (Popup, Menu, Dialog, Toast, the tooltip) plays w's exit: w's
// style has an on-disappear that is not only the one every widget gets, so it was set by a theme
// rule naming w's type or tag, or by w's own code style. A rule for every widget (no type, no tag)
// alone leaves the toolkit's closes immediate (animator.cpp).
bool overlayExit(const Widget& w);

// The Animator's state (animator.cpp). Owned by the Context's Animator through a shared_ptr;
// handles hold weak_ptrs, so they answer safely after the Context is gone.
struct AnimatorCore : std::enable_shared_from_this<AnimatorCore> {
    explicit AnimatorCore(Context& c) : ctx(c) {}

    // One track of the animation on one concrete widget.
    struct Run {
        std::uint32_t track = 0;    // index into Animation::tracks
        std::uint16_t target = 0;   // index into Instance::targets
        AnimProperty property = AnimProperty::Opacity;
        bool live = true;           // false once taken by a newer instance or its target died
        float offset = 0;           // stagger: seconds after the instance's delay
        // The property's value at the start: a fromCurrent key at offset 0 continues from it.
        float before = 0;
        Color beforeColor{};        // the same for a colour property
        // The underlying value: a fromCurrent key past offset 0 returns to it, and a revert
        // restores it. The value at the start, unless this run displaced a running instance's
        // run on the same property, whose underlying value it takes over (so a quick
        // re-trigger never mistakes a half-finished value for the resting one).
        float base = 0;
        Color baseColor{};
        bool hadOverride = false;   // a style value: overridden underneath (a revert keeps one)
        bool baseKnown = true;      // Custom: false when the getter was not read
        bool ofSize = false;        // a key is a fraction of the target's size (read at evaluation)
        std::uint32_t custom = 0;   // Custom: the index into the target's hostProperties
        // Runs on the same (target, property) form a sequence ordered by track start (ties by
        // track order): only the latest started one writes; before any has started, the first.
        bool hasEarlier = false;    // a run of the sequence starts before this one
        std::uint32_t next = kNoRun;  // the run of the sequence that starts after this one
    };
    static constexpr std::uint32_t kNoRun = 0xFFFFFFFFu;
    // The largest time step an update gives instances and ticks (a huge dt * timeScale would
    // otherwise overflow to infinity).
    static constexpr double kMaxStepSeconds = 1e9;
    // A sleeping tick (Widget::sleepTicking) wakes once at most this much of its sleep is left,
    // so a wake time computed in float is not missed by a rounding error.
    static constexpr double kWakeSlack = 1e-6;
    enum class State : std::uint8_t { Free, Running, Ended };
    struct Instance {
        std::uint32_t generation = 1;  // bumped when the slot is freed
        State state = State::Free;
        bool paused = false;
        bool fresh = false;      // started during the step: advances from the next update
        bool orphaned = false;   // a target died: never calls back
        bool exit = false;       // an exit: always reverts, ends by kMaxExitSeconds
        bool essential = false;  // StartOptions::essential: runs normally under reduced motion
        // Reduced motion froze it (an endless one at its first values): never advances, never
        // keeps the app awake. Stays frozen when reduced motion turns off.
        bool frozen = false;
        bool relayoutQueued = false;  // in AnimatorCore::relayouts
        // What it has had of the round's time ahead of the step, and of that what is not in `elapsed`
        // yet (animation seconds): the next step adds it, also when it is paused or frozen by then.
        RoundShare share;
        double lived = 0;
        // The widget whose style trigger started it (theme restarts); null for code starts and
        // once that widget is destroyed.
        Widget* trigger = nullptr;
        AnimationEnd end = AnimationEnd::Completed;
        double elapsed = 0;      // seconds since the start (the delay included)
        // Cleaned timings of `animation`, cached at start.
        double delay = 0, iteration = 0, maxOffset = 0;
        int repeat = 0;          // -1 forever
        std::shared_ptr<const Animation> animation;
        // The widget start() was called on (a stagger's parent; null once destroyed): stopAll.
        Widget* origin = nullptr;
        std::vector<Widget*> targets;  // null once destroyed (or never valid)
        std::vector<Run> runs;
        std::function<void(AnimationEnd)> onFinish;
    };

    Context& ctx;
    // Stable addresses: a setter may start animations (growing the pool) while one is evaluated.
    std::vector<std::unique_ptr<Instance>> slots;
    std::vector<std::uint32_t> freeSlots;
    // Ended instances awaiting their onFinish, in end order: (slot, generation).
    std::vector<AnimOwner> due;
    std::vector<Widget*> ticks;  // null entries (set while ticking) are compacted every step
    // onFinish callables of freed instances, destroyed at the end of the next step or start
    // (never inside ~Widget or in the middle of a start: their captures' destructors are user
    // code). Reserved to the pool size; only non-empty callables go here.
    std::vector<std::function<void(AnimationEnd)>> graveyard;
    // start(): run indices sorted into sequences (kept for its capacity).
    std::vector<std::uint32_t> order;
    // Triggers. Every list keeps its capacity, and a destroyed widget's entries are nulled
    // (widgetGone), so a list being walked never dangles.
    struct TriggerStart {
        Widget* widget = nullptr;
        std::shared_ptr<const Animation> animation;
        bool stop = false;  // stops the looping instances of a left enter (stopEnter)
    };
    // Enter and leave starts, and left enters' stops, queued by the style walk.
    std::vector<TriggerStart> triggerStarts;
    std::vector<Widget*> restarts;            // widgets whose trigger instances restart
    std::vector<Widget*> appears;             // subtrees that became visible (appearQueued_)
    std::vector<Widget*> appearing;           // runAppears' scratch: the widgets to start
    std::vector<Widget*> exits;               // exiting widgets
    // Instances evaluated while a target's window awaited layout, with a size-relative key
    // (Run::ofSize): evaluated again after the layout, before anything paints.
    std::vector<AnimOwner> relayouts;
    std::size_t tickHoles = 0;   // null entries in ticks
    float timeScale = 1;
    // What begins in an update has not lived through the time before it. Of the update's dt it gets one
    // frame at most (real seconds); the rest of the dt is for what was running, which gets it ahead
    // of the step when it changes course or is held still (Widget::takeRest, catchUp, hold).
    static constexpr double kFrameSeconds = 1.0 / 60;
    // The number of the update under way or announced, else of the last one. An announced update and
    // those that run before it, inside wb::App's handlers, are one round.
    std::uint64_t round = 1;
    // From the start of an update, or its announcement, until its styles are next: its dt. 0
    // otherwise. `owing` numbers it, so that what the step has given its time gets none twice.
    double owed = 0;
    std::uint64_t owing = 1;
    // An update that has not started, whose time has passed already (UpdateHook, wb::App): its dt.
    std::optional<double> ahead;
    bool updated = false;  // an update of the round has begun
    double rest() const { return owed > kFrameSeconds ? owed - kFrameSeconds : 0; }
    void beginRound(double dt) {
        if (!ahead) {
            ++round;
            updated = false;
        }
        owed = dt > 0 && dt <= std::numeric_limits<double>::max() ? dt : 0;
    }
    void endRound() {
        ++owing;  // no step has had a part of what is owed next
        owed = ahead.value_or(0);
    }
    // The rest that s has not had, which it has now.
    double takeRest(RoundShare& s) {
        const double before = s.round == round ? s.given : 0, all = s.had == owing ? 0 : rest();
        s = {round, std::max(before, all), s.had};
        return std::max(all - before, 0.0);
    }
    // The step's part for s of an update of `real` seconds: what it has not had ahead, a frame at least.
    double spend(RoundShare& s, double real) {
        double part = real;
        if (s.round == round) {
            part = std::max(real - s.given, std::min(real, kFrameSeconds));
            s.given -= real - part;
        }
        s.had = owing;
        return part;
    }
    // Resumed, thawed or set to another time: of this round it gets one frame.
    void begin(RoundShare& s) { s = {round, RoundShare::kBegun, 0}; }
    // Gives a ticking widget, or an instance, the round's rest at its time scale of now. No user code:
    // the tick, or the step, applies it.
    void keepRest(Widget& w);
    void keepRest(Instance& in);
    // The time scale of root's subtree, or of everything (nullptr), is about to become 0 (`on`), or was 0
    // until now: what runs while it is not 0 gets the rest, or goes on with one frame of this round.
    void hold(const Widget* root, bool on);
    // Context::time() as it will be when what starts now begins: ahead of an announced update, one
    // frame before its end.
    double beginTime() const;
    bool stepping = false;       // ticks and the advance loop run (starts are fresh)
    bool startingExit = false;   // startTrigger is starting an exit (it always reverts)
    Animator::Stats stats{};

    // Context::update's animation step (inside its own DispatchGuard).
    void step(double dt);
    // Gives a running instance `seconds` more: its values, and its end. Sets `animating` when
    // something drawn changed.
    void advance(std::uint32_t slot, double seconds, bool& animating);
    // Before another animation takes a property from the instance o, or it is stopped: gives it the
    // rest of the round. It may end Completed, and setters run.
    void catchUp(const AnimOwner& o);
    // Whether an instance is still to be reduced (Context::reducedMotion()): running, not
    // essential, frozen or paused.
    bool reducible(const Instance& in) const;
    // Under reduced motion (step, before the advance): finishes each reducible instance at its
    // final values, or freezes an endless one at its first values. Sets `animating` when a
    // drawn target changed.
    void reduceMotion(bool& animating);
    // ~Widget (Context::forget): drops w's ticks and tracks; instances it was a target of are
    // orphaned. Runs no user code.
    void widgetGone(Widget& w);
    void addTick(Widget& w);
    // The earliest moment, in real seconds from now, at which an update has animation work:
    // the earliest delayed start, or 0 when an instance runs past its delay, a widget ticks (but
    // one that is not drawn and needs no ticks then: Widget::ticksWhenHidden) or a callback is
    // due. Nullopt when nothing waits (or the time scale is 0 and no callback is due).
    std::optional<double> nextWork() const;
    // The subtree time scale (Widget::setTimeScale) of the widget an instance belongs to: the
    // widget a stagger was started on, else its first live target (the started widget, unless
    // it is gone); 1 when every one is gone.
    static double ownerScale(const Instance& in);
    static const Widget* ownerWidget(const Instance& in);

    AnimationHandle start(Widget& target, std::shared_ptr<const Animation> animation,
                          Animator::StartOptions options);
    void stopAll(Widget& target);
    std::size_t runningCount() const;

    // Triggers (animator.cpp). Starts `animation` on w as w's trigger (a theme restart finds it);
    // `exit` marks an exit. Returns the instance (slot, generation), generation 0 when it is not
    // running (nothing to animate, or w cannot animate).
    AnimOwner startTrigger(Widget& w, std::shared_ptr<const Animation> animation, bool exit);
    // The style phase (Context::updateStyles, and layoutWindows' styles between rounds): starts
    // the queued enter and leave triggers and restarts the instances of re-snapped widgets.
    void runStyleTriggers();
    // Each running trigger instance of w: replaced by w's theme's animation of the same name at
    // the same elapsed time, kept when w's style still names it, else stopped with Revert.
    void restart(Widget& w);
    // The appear phase (Context::update, after layout): starts the appear triggers of the
    // queued subtrees' visible widgets.
    void runAppears();
    // After layout, before the appear phase: evaluates the instances in `relayouts` again, so
    // their size-relative keys read the new bounds before the first paint.
    void runRelayouts();
    // Stops (with revert) w's running repeating instances (repeat != 0) that its style's enter trigger
    // `animation` started (the state that named it was left).
    void stopEnter(Widget& w, const Animation* animation);
    // Ends the exits whose instance is no longer running: the ghost goes, and a removal
    // waiting for it happens (deferred to the caller's dispatch scope).
    void settleExits();
    // Stops w's exit now (values restored) and forgets it.
    void cancelExit(Widget& w);
    // Whether a running animation may be moving w: a render transform of w or an ancestor, or a
    // host property of w's window, which may change the layout (an endless one is not waited for).
    bool mayMove(const Widget& w) const;
    // How far w's exit has played (see detail::exitProgress).
    float exitProgress(const Widget& w) const;

    // Handle operations: null when (slot, generation) is not a running instance.
    Instance* find(std::uint32_t slot, std::uint32_t generation) const;
    void pause(std::uint32_t slot, std::uint32_t generation, bool on);
    // `late`: it first moves on to where it is by now (setters run). It ends whatever they throw.
    void stop(std::uint32_t slot, std::uint32_t generation, bool late = true);
    void finish(std::uint32_t slot, std::uint32_t generation);
    void seek(std::uint32_t slot, std::uint32_t generation, double seconds);

    // Stores e for the next Context::update() to rethrow (the deferred-error path): exceptions
    // from starts and stops in destructors (AnimationBuilder, ScopedAnimation).
    void deferError(std::exception_ptr e);
    // Widget's private visual state, for animator.cpp's helpers (AnimatorCore is its friend).
    static WidgetVisual* visualOf(const Widget& w);
    // Whether w's skin frame clock asks for redraws: a frame change ahead (skinNextFrame finite),
    // painted in its window's last paint, and drawn.
    static bool skinClockRuns(const Widget& w);
    static void setStyleValue(Widget& w, std::uint8_t field, Color c, float r);
    static void clearStyleValue(Widget& w, std::uint8_t field);
    // Animated effect values (WidgetVisual::effectValues, kEffectFields): set (v, or c for
    // kEffectColorField), clear, and whether one is set. A change repaints, never relayouts.
    static void setEffectValue(Widget& w, std::uint8_t field, float v, Color c);
    static void clearEffectValue(Widget& w, std::uint8_t field);
    static bool hasEffectValue(const Widget& w, std::uint8_t field);
    // The owner slot of r's property on w (the host property's for Custom); null when w has no
    // visual block or the host property is gone.
    static AnimOwner* ownerOf(const Widget& w, const Run& r);

    // Internals (animator.cpp).
    bool writable(const Widget* w) const;
    // Applies every live run's value at the instance's elapsed time. Returns false when user
    // code (a setter) ended or recycled the instance meanwhile.
    bool evaluate(std::uint32_t slot, bool atEnd);
    // Ends a running instance: the fill applies (Revert restores), its properties are released,
    // and its callback is queued (or the slot freed).
    void end(std::uint32_t slot, AnimationEnd how, bool revert);
    void freeSlot(std::uint32_t slot);
    // Destroys the graveyard's callables one at a time (re-entrant pushes are fine).
    void bury();
    // Sets hasEarlier/next of the slot's runs (start()).
    void linkSequences(Instance& in);
    void releaseOwners(std::uint32_t slot);
    // The instance list of w (WidgetVisual::instances): adds or removes one reference of slot.
    static void listInstance(Widget& w, std::uint32_t slot);
    static void unlistInstance(Widget& w, std::uint32_t slot);
    // Whether an instance has a live run whose target is drawn (Widget::drawn, its own transform
    // left out): only those
    // request redraws and keep the app awake.
    bool drawsAny(const Instance& in) const;
    void compactTicks();
    // Total seconds of the instance (delay, the largest stagger offset and every iteration);
    // infinite for repeat -1 with a positive iteration.
    double total(const Instance& in) const;
};

// Input follows what is drawn (widget_visual.cpp).
// m's inverse, counted by transformInversions(); nullopt when m is singular.
std::optional<Affine2> invertCounted(const Affine2& m);
// How many inversions invertCounted has run, process-wide (tests read differences).
std::uint64_t transformInversions();
// How many measure() calls Widget::measureCached misses have made, process-wide (widget.cpp).
std::uint64_t measureCalls();
// How many host property entries w's visual block holds, removed ones included (tests).
std::size_t hostPropertyEntries(const Widget& w);
// How many instance slots the animator has inspected while finding a widget's instances
// (teardown, theme restarts, stopAll), process-wide (tests read differences).
std::uint64_t animatorSlotVisits();
// Whether w or an ancestor has a render transform other than the identity. O(depth).
bool chainTransformed(const Widget& w);
// w.handleEvent(e) with e in w's own frame: a pointer or scroll event is copied with its window
// position mapped by w.mapFromWindow when w's chain is transformed (and not delivered, false,
// through a singular chain); every other event, and every event for an untransformed chain, is
// passed as it is.
bool handleInFrame(Widget& w, const Event& e);

}  // namespace wb::detail
