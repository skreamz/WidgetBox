#include "widgetbox/context.hpp"

#include "gamepad_state.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <iterator>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#include "access_tree_builder.hpp"
#include "animation_detail.hpp"
#include "fnv.hpp"
#include "gesture_arena.hpp"
#include "overlay.hpp"
#include "text_segment.hpp"
#include "widgetbox/date_time.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"

namespace wb {

namespace {
bool validScale(float s) { return std::isfinite(s) && s >= 1.0f / 64 && s <= 64.0f; }
// NaN, infinite and negative values become 0.
float cleanSize(float v) { return std::isfinite(v) && v > 0.f ? v : 0.f; }
Size cleanSize(Size s) { return {cleanSize(s.w), cleanSize(s.h)}; }
// v within [min, max], where 0 is no limit.
float withinLimits(float v, float min, float max) {
    if (max > 0.f) v = std::min(v, max);
    return std::max(v, min);
}

class RootWidget final : public Widget {
public:
    RootWidget() { setHitTestVisible(false); }  // empty window space is not a pointer target
    // Every visible child fills the root's rect: the window's rootRect().
    void arrange(Rect r) override {
        Widget::arrange(r);
        for (auto& c : children())
            if (c->visible()) c->arrangeCached(r);
    }
    std::string_view typeName() const override { return "Window"; }
    Role role() const override { return Role::Window; }
};
}  // namespace

Window::Window(Context& ctx, WindowId id, const WindowDesc& desc)
    : ctx_(&ctx), id_(id), size_(cleanSize(desc.size)), dpi_(validScale(desc.dpiScale) ? desc.dpiScale : 1.0f),
      detached_(desc.detached), title_(desc.title), kind_(desc.kind),
      painterScratch_(detail::makePainterScratch()), overlay_(detail::makeOverlay()),
      root_(std::make_unique<RootWidget>()) {
    if (kind_ != WindowKind::Preview)
        limits_ = {cleanSize(desc.limits.min), cleanSize(desc.limits.max), desc.limits.resizable};
    // The platform keeps the OS window within the limits: so does size() from the start.
    if (platformWith(&PlatformCapabilities::windowLimits)) size_ = limitedSize(size_);
    layoutEpoch_ = ctx.nextLayoutEpoch_++;
    overlayPtr_ = overlay_.get();
    overlay_->setWindow(this);
    rootPtr_ = root_.get();
    root_->setWindow(this);
    root_->arrange(rootRect());
    overlay_->arrange(rootRect());
}

Window::~Window() = default;

void Window::bumpLayoutEpoch() {
    layoutEpoch_ = ctx_->nextLayoutEpoch_++;
    layoutDirty_ = true;
    hoverDirty_ = true;
    ctx_->requestRedraw();
}

Size Window::layoutSize() const {
    const float us = ctx_->userScale();
    return {size_.w / us, size_.h / us};
}

Rect Window::safeRect() const {
    const Size l = layoutSize();
    if (worldSurface_) return {0, 0, l.w, l.h};  // a WorldScreen: a surface, not a display
    const float us = ctx_->userScale();
    const ScalePreset& p = ctx_->scalePreset();
    const float ox = p.overscan * l.w;
    const float oy = p.overscan * l.h;
    return Rect{0, 0, l.w, l.h}.inset({std::max(safeInsets_.left / us, ox) + p.safeMargin.left,
                                       std::max(safeInsets_.top / us, oy) + p.safeMargin.top,
                                       std::max(safeInsets_.right / us, ox) + p.safeMargin.right,
                                       std::max(safeInsets_.bottom / us, oy) + p.safeMargin.bottom});
}

Rect Window::contentRect() const {
    if (!respectSafeArea_) {
        const Size l = layoutSize();
        return {0, 0, l.w, l.h};
    }
    return safeRect();
}

void Window::setSafeInsets(Insets platformLogical) {
    const Insets s{cleanSize(platformLogical.left), cleanSize(platformLogical.top),
                   cleanSize(platformLogical.right), cleanSize(platformLogical.bottom)};
    if (s.left == safeInsets_.left && s.top == safeInsets_.top && s.right == safeInsets_.right &&
        s.bottom == safeInsets_.bottom)
        return;
    safeInsets_ = s;
    // Without respectSafeArea the root's rect stays: every widget lays out again, so the ones
    // that place by safeRect() (TouchControls) follow.
    if (respectSafeArea_) rootPtr_->invalidateLayout();
    else bumpLayoutEpoch();
    ctx_->requestRedraw();
}

void Window::setRespectSafeArea(bool b) {
    if (b == respectSafeArea_) return;
    respectSafeArea_ = b;
    rootPtr_->invalidateLayout();
    ctx_->requestRedraw();
}

void Window::resize(Size logical) {
    const Size s = cleanSize(logical);
    if (s.w == size_.w && s.h == size_.h) return;
    size_ = s;
    ctx_->discardPreparedFrame();
    rootPtr_->Widget::arrange(rootRect());  // bounds only; children follow in update()
    overlayPtr_->Widget::arrange(rootRect());
    rootPtr_->invalidateLayout();
    resized.emit(size_);  // last: user code
}

void Window::setTitle(std::string title) {
    title_ = std::move(title);
    if (ctx_->platform_) ctx_->platform_->setWindowTitle(id_, title_);
}

void Window::setScreenRect(Rect screenLogical) {
    if (ctx_->platform_) ctx_->platform_->setWindowRect(id_, screenLogical);
    // The platform keeps the OS window within the limits: size() is what it will report.
    const Size asked{screenLogical.w, screenLogical.h};
    resize(platformWith(&PlatformCapabilities::windowLimits) ? limitedSize(asked) : asked);
}

Size Window::limitedSize(Size s) const {
    const WindowLimits l = limits();
    return {withinLimits(s.w, l.min.w, l.max.w), withinLimits(s.h, l.min.h, l.max.h)};
}

PlatformBackend* Window::platformWith(bool PlatformCapabilities::*capability) const noexcept {
    PlatformBackend* p = ctx_->platform_;
    // A floating fallback window has no OS window: the platform never created its id.
    if (!p || kind_ == WindowKind::Preview || fallbackFloating_) return nullptr;
    try {
        return p->capabilities().*capability ? p : nullptr;
    } catch (...) {
        return nullptr;  // unsupported
    }
}

WindowLimits Window::limits() const {
    WindowLimits l = limits_;
    if (l.max.w > 0.f) l.max.w = std::max(l.max.w, l.min.w);
    if (l.max.h > 0.f) l.max.h = std::max(l.max.h, l.min.h);
    return l;
}

void Window::changeLimits(const WindowLimits& next) {
    if (kind_ == WindowKind::Preview || next == limits_) return;
    limits_ = next;
    sendLimits();
}

void Window::sendLimits() {
    if (PlatformBackend* p = platformWith(&PlatformCapabilities::windowLimits)) {
        try {
            p->setWindowLimits(id_, limits());
        } catch (...) {
            // Unsupported.
        }
    }
}

void Window::setMinSize(Size logical) { changeLimits({cleanSize(logical), limits_.max, limits_.resizable}); }
void Window::setMaxSize(Size logical) { changeLimits({limits_.min, cleanSize(logical), limits_.resizable}); }
void Window::setResizable(bool on) { changeLimits({limits_.min, limits_.max, on}); }

void Window::setWindowSize(Size logical) {
    const Size s = cleanSize(logical);
    if (s.w <= 0.f || s.h <= 0.f) return;
    if (PlatformBackend* p = platformWith(&PlatformCapabilities::windowLimits)) {
        const WindowLimits l = limits();
        try {
            p->setWindowSize(id_, {withinLimits(s.w, l.min.w, l.max.w), withinLimits(s.h, l.min.h, l.max.h)});
        } catch (...) {
            // Unsupported.
        }
    }
}

// Every request goes on, whatever state_ says: an earlier one may not have been applied yet.
bool Window::requestState(WindowState s) {
    if (PlatformBackend* p = platformWith(&PlatformCapabilities::windowStates)) {
        try {
            return p->setWindowState(id_, s);
        } catch (...) {
            // Unsupported.
        }
    }
    return false;
}

bool Window::maximize() { return requestState(WindowState::Maximized); }
bool Window::minimize() { return requestState(WindowState::Minimized); }
bool Window::restore() { return requestState(WindowState::Normal); }

bool Window::setFullscreen(bool on) {
    if (PlatformBackend* p = platformWith(&PlatformCapabilities::windowStates)) {
        try {
            return p->setWindowFullscreen(id_, on);
        } catch (...) {
            // Unsupported.
        }
    }
    return false;
}

void Window::applyState(WindowState s) {
    if (s == state_) return;
    WindowState told = std::exchange(state_, s);
    if (emittingState_) return;  // a slot's request applied at once: the loop below reports it
    Context& ctx = *ctx_;  // a slot may destroy this window (when the guard goes)
    {
        Context::DispatchGuard guard(ctx);
        struct Reset {
            bool& flag;
            ~Reset() { flag = false; }
        } reset{emittingState_};
        emittingState_ = true;
        while (told != state_) {
            told = state_;
            stateChanged.emit(told);
        }
    }
    ctx.rethrowDeferred();
}

// Popups go first, so no anchor's destroyed signal reaches one. The overlay outlives the root,
// so the root's destroyed handlers may still use overlay(). Popup::open refuses to open from
// here on (tearingDown_).
void Window::teardown() noexcept {
    Context::DispatchGuard guard(*ctx_);
    tearingDown_ = true;
    // The pending tooltip timer captures this window.
    ctx_->cancelTimer(std::exchange(tooltipTimer_, TimerId::Invalid));
    ctx_->cancelTimer(std::exchange(focusTipTimer_, TimerId::Invalid));  // setTooltipOnFocus's too
    disarmTouchHolds();  // their timers capture this window too
    while (!overlayPtr_->children_.empty()) {
        auto child = std::move(overlayPtr_->children_.back());
        overlayPtr_->children_.pop_back();
        child->parent_ = nullptr;
        Widget::teardown(std::move(child));
    }
    Widget::teardown(std::move(root_));
    Widget::teardown(std::move(overlay_));  // with anything the root's handlers added
    popups_.clear();
    autoClose_.clear();
    modals_.clear();
    afterLayout_.clear();
    resizedQueue_.clear();
    hoverQueue_.clear();
    hoverFeedback_.clear();
    tooltip_ = nullptr;
    tooltipSource_ = nullptr;
    tooltipTarget_ = nullptr;
    tooltipSpot_.reset();
    tooltipProgAnchor_ = nullptr;
    tooltipProgText_.reset();
    tooltipContent_ = nullptr;
    tooltipRetired_ = nullptr;
    focusTipSource_ = nullptr;
    tooltipFocusAnchor_ = nullptr;
}

void Window::setDpiScale(float s) {
    if (!validScale(s) || s == dpi_) return;
    dpi_ = s;
    ctx_->discardPreparedFrame();
    bumpLayoutEpoch();
}

Context::Context() : layoutFonts_(fonts_.get()), layoutFontsGeneration_(fonts_->fontsGeneration()) {
    themeFontsGeneration_ = layoutFontsGeneration_;
    notifiedFontFactor_ = fontFactor();
    notifiedFixedFontFactor_ = fixedFontFactor();
    gamepadState_ = std::make_unique<detail::GamepadState>();
    registerBuiltinTextures();
}

void Context::setWordBreaker(WordBreaker words) {
    discardPreparedFrame();
    wordBreaker_ = words;
    fonts_->setWordBreaker(std::move(words));
    // From inside the old one, a layout is under way that ends with the old breaks: layoutWindows sees the
    // new generation after it and starts over.
    if (!fonts_->wordBreakerRuns()) {
        layoutWordsGeneration_ = fonts_->wordBreakerGeneration();
        for (Window* w : windowPtrs_) w->bumpLayoutEpoch();
    }
    requestRedraw();
}

void Context::setKeepKoreanWords(bool on) {
    if (on == keepKoreanWords_) return;
    keepKoreanWords_ = on;
    discardPreparedFrame();
    for (Window* w : windowPtrs_) w->bumpLayoutEpoch();
    requestRedraw();
}

void Context::setFontProvider(std::unique_ptr<FontProvider> f) {
    if (std::exception_ptr e = fonts_->takeWordBreakerError()) deferError(std::move(e));
    discardPreparedFrame();  // its glyph atlases may die with the old provider
    textCache_.clear();  // its runs may refer to the old provider's glyph atlases
    fonts_ = f ? std::move(f) : std::make_unique<MonoTestFont>();
    if (wordBreaker_) fonts_->setWordBreaker(wordBreaker_);
    // Text measures differently. Recorded here: an address may be reused.
    layoutFonts_ = fonts_.get();
    layoutFontsGeneration_ = fonts_->fontsGeneration();
    layoutWordsGeneration_ = fonts_->wordBreakerGeneration();
    for (Window* w : windowPtrs_) w->bumpLayoutEpoch();
    // A new provider is a font change in itself (themeChanged); its later faces count from here.
    themeChangePending_ = true;
    themeFontsGeneration_ = fonts_->fontsGeneration();
    requestRedraw();
}

Context::~Context() {
    // Tear everything down while all members are alive; queued jobs are dropped unrun. The
    // backends are non-owning and may already be gone, so they are not called from here.
    tearingDown_ = true;
    // An input capture goes without its callback (captureNextInput).
    capture_.reset();
    // No accessibility work while the windows go (the bridge is the host's, not called again).
    accessBridge_ = nullptr;
    accessTree_.reset();
    // A drag ends with no user code: its source and target die with the windows.
    dropDragSilently();
    discardPreparedFrame();
    renderer_ = nullptr;
    platform_ = nullptr;
    while (!windows_.empty()) {
        DispatchGuard guard(*this);
        destroyWindowNow(*windows_.back());
    }
    pendingWidgets_.clear();
    pendingWindows_.clear();
    timers_.clear();
    deferredError_ = nullptr;
    // The provider may destroy its textures here, so it must die while textures_ is alive.
    // renderer_ is already null, so destroyTexture never reaches the backend.
    fonts_.reset();
    std::vector<std::function<void()>> dropped;
    {
        std::lock_guard lock(postMutex_);
        dropped.swap(postQueue_);
    }
}

Window& Window::setCloseHandler(std::function<void()> handler) {
    closeHandler_ = std::move(handler);
    return *this;
}

bool Window::requestClose() {
    if (!closeHandler_) return false;
    Context& ctx = *ctx_;  // the handler may destroy this window (when its scope ends)
    {
        Context::DispatchGuard guard(ctx);
        const auto handler = closeHandler_;  // the handler may replace itself
        handler();
    }
    ctx.rethrowDeferred();
    return true;
}

Window& Context::createWindow(WindowDesc desc) {
    auto id = static_cast<WindowId>(nextId_++);
    auto owned = std::unique_ptr<Window>(new Window(*this, id, desc));
    Window* w = owned.get();
    // Reserve first so registering the window cannot throw after the platform window exists.
    windows_.reserve(windows_.size() + 1);
    windowPtrs_.reserve(windowPtrs_.size() + 1);
    if (desc.detached) {
        if (platform_ && platform_->supportsMultipleWindows()) {
            desc.limits = w->limits();  // cleaned
            try {
                platform_->createWindow(id, desc);
            } catch (...) {
                // Roll back: the window was never registered, so only its tree needs tearing down.
                DispatchGuard guard(*this);
                owned->teardown();
                throw;
            }
            w->platformWindow_ = true;
        } else {
            w->fallbackFloating_ = true;
        }
    }
    w->clearBackground_ = desc.clearBackground.value_or(w->platformWindow_);
    windows_.push_back(std::move(owned));
    windowPtrs_.push_back(w);
    discardPreparedFrame();
    requestRedraw();
    return *w;
}

std::uint64_t Window::contentHash() const {
    if (paintCount_ == 0) return 0;
    if (hashedPaint_ == paintCount_) return contentHash_;
    const DrawList& dl = drawList_;
    detail::Fnv h;
    h.u64(dl.vertices.size());
    for (const Vertex& v : dl.vertices) {
        h.f32(v.pos.x);
        h.f32(v.pos.y);
        h.f32(v.uv.x);
        h.f32(v.uv.y);
        h.u32(v.color);
    }
    h.u64(dl.indices.size());
    for (std::uint32_t i : dl.indices) h.u32(i);
    h.u64(dl.commands.size());
    for (const DrawCmd& c : dl.commands) {
        h.u32(static_cast<std::uint32_t>(c.texture));
        h.byte(static_cast<std::uint8_t>(c.effect));
        h.rect(c.clip);
        h.u32(c.indexOffset);
        h.u32(c.indexCount);
        h.f32(c.shadowParams.x);
        h.f32(c.shadowParams.y);
        h.rect(c.shadowRect);
        h.u32(c.layer);
        h.u32(c.ref);
        h.byte(static_cast<std::uint8_t>(c.filter));
    }
    h.u64(dl.layers.size());
    for (const DrawLayer& l : dl.layers) {
        h.u64(l.key);
        h.u64(l.contentHash);
        h.u32(static_cast<std::uint32_t>(l.rect.x));
        h.u32(static_cast<std::uint32_t>(l.rect.y));
        h.u32(static_cast<std::uint32_t>(l.rect.w));
        h.u32(static_cast<std::uint32_t>(l.rect.h));
        h.u32(l.parent);
        h.u32(l.depth);
        detail::hashLayerFx(h, l.fx, 0, 0);
    }
    contentHash_ = h.h;
    hashedPaint_ = paintCount_;
    return contentHash_;
}

void Context::redirectInput(Window* w) {
    if (w && std::find(windowPtrs_.begin(), windowPtrs_.end(), w) == windowPtrs_.end()) return;
    if (w == inputRedirect_) return;
    inputRedirect_ = w;
    // A throwing slot cannot leave the redirect half-announced, nor escape a WorldScreen's
    // destructor: the error is stored and rethrown here outside a dispatch, otherwise by the
    // next update() (as destroyWindowNow does).
    try {
        inputRedirectChanged.emit(w);
    } catch (...) {
        deferError(std::current_exception());
    }
    rethrowDeferred();
}

void Context::destroyWindow(Window& w) {
    if (std::find(windowPtrs_.begin(), windowPtrs_.end(), &w) == windowPtrs_.end()) return;
    if (dispatching()) {
        if (std::find(pendingWindows_.begin(), pendingWindows_.end(), &w) == pendingWindows_.end())
            pendingWindows_.push_back(&w);
        return;
    }
    destroyWindowNow(w);
    rethrowDeferred();
}

void Context::destroyWindowNow(Window& w) {
    auto it = std::find_if(windows_.begin(), windows_.end(),
                           [&](const auto& u) { return u.get() == &w; });
    if (it == windows_.end()) return;
    auto owned = std::move(*it);
    windows_.erase(it);
    std::erase(windowPtrs_, &w);
    std::erase(pendingWindows_, &w);
    if (cursorWindow_ == &w) cursorWindow_ = nullptr;
    std::erase_if(deadPresses_, [&](const DeadPress& d) { return d.world == &w; });
    // Input addressed anywhere goes where it is addressed again, before any hook runs.
    const bool redirected = inputRedirect_ == &w;
    if (redirected) inputRedirect_ = nullptr;
    // The touch controls of the window drop their presses silently (touch_controls.hpp), and
    // the pads whose events went to it drop their holds: neither the virtual pad nor a real
    // one goes on pressing or repeating in another window.
    gamepadState_->forgetWindow(w.id());
    discardPreparedFrame();  // its outputs point at this window's DrawList
    requestRedraw();
    DispatchGuard guard(*this);
    ++windowsGoing_;  // the hooks below may not swap the platform this window was created on
    // A drag in this window is cancelled (its hooks run while the window is still whole, but
    // unregistered, so they cannot destroy it again).
    try {
        dragWindowGone(w);
    } catch (...) {
        deferError(std::current_exception());  // rethrown by the next update()
    }
    // Internal slots (detail::WindowGoingHook): a DockSpace parks the panels of its OS float here
    // while the window is still whole.
    if (!tearingDown_) {
        try {
            windowGoing_.emit(w);
        } catch (...) {
            deferError(std::current_exception());  // rethrown by the next update()
        }
    }
    --windowsGoing_;
    // The redirect's watchers (a WorldScreen's `left`) hear of it while the window is whole.
    if (redirected && !tearingDown_ && inputRedirect_ == nullptr) {
        try {
            inputRedirectChanged.emit(nullptr);
        } catch (...) {
            deferError(std::current_exception());  // rethrown by the next update()
        }
    }
    if (owned->platformWindow_ && platform_) {
        try {
            platform_->destroyWindow(owned->id());
        } catch (...) {
            // The window is already unregistered: still run the destroyed handlers.
            owned->teardown();
            throw;
        }
    }
    owned->teardown();
    owned.reset();
}

void Context::post(std::function<void()> job) {
    if (!job) return;
    std::shared_ptr<const std::function<void()>> hook;
    {
        std::lock_guard lock(postMutex_);
        postQueue_.push_back(std::move(job));
        hook = wakeHook_;
    }
    // Called with no lock held, so the hook may post() and never holds the post lock while it
    // waits for a lock of its own (SDL's event-watch mutex, for one).
    if (hook) (*hook)();
}

void Context::setWakeHook(std::function<void()> hook) {
    auto next = hook ? std::make_shared<const std::function<void()>>(std::move(hook)) : nullptr;
    {
        std::lock_guard lock(postMutex_);
        wakeHook_.swap(next);
    }
    // The old hook (now in next) is released here, outside the lock.
}

// The settings' defaults are the Layer 3 constants the touch paths used before the settings existed.
static_assert(GestureSettings{}.longPressSeconds == kLongPressSeconds);
static_assert(GestureSettings{}.touchSlop == ScrollArea::kTouchSlop);
static_assert(GestureSettings{}.doubleTapSlop == Window::kDoubleClickTouchSlop);

void Context::setGestureSettings(GestureSettings s) {
    constexpr GestureSettings d{};
    if (!(std::isfinite(s.longPressSeconds) && s.longPressSeconds > 0)) s.longPressSeconds = d.longPressSeconds;
    if (!(std::isfinite(s.doubleTapSeconds) && s.doubleTapSeconds >= 0)) s.doubleTapSeconds = d.doubleTapSeconds;
    if (!(std::isfinite(s.touchSlop) && s.touchSlop >= 0)) s.touchSlop = d.touchSlop;
    if (!(std::isfinite(s.doubleTapSlop) && s.doubleTapSlop >= 0)) s.doubleTapSlop = d.doubleTapSlop;
    gestureSettings_ = s;
    gestureSettingsSet_ = true;
}

void Context::haptic(HapticFeedback f) {
    if (!haptics_ || !gestureSettings_.haptics) return;
    try {
        haptics_->perform(f);
    } catch (...) {
        // Feedback is optional.
    }
}

void Context::emitFeedback(UiFeedback f, Widget* w) {
    // No scope of its own: the callers hold one (or emit last), so a handler's removal of w waits
    // for the caller's scope instead of running when this returns.
    if (feedback.size() == 0) return;
    feedback.emit(f, w);
}

TimerId Context::addTimer(double delaySeconds, std::function<void()> fn) {
    if (!fn) return TimerId::Invalid;
    if (!(delaySeconds > 0)) delaySeconds = 0;  // NaN and negative
    if (!std::isfinite(comingTime() + delaySeconds)) return TimerId::Invalid;
    auto seq = nextTimerSeq_++;
    auto id = static_cast<TimerId>(seq);
    timers_.push_back({id, comingTime() + delaySeconds, seq, std::move(fn)});
    return id;
}

TimerId Context::addRepeatingTimer(double intervalSeconds, std::function<void()> fn) {
    if (!fn) return TimerId::Invalid;
    if (!(intervalSeconds > 0) || !std::isfinite(intervalSeconds)) return TimerId::Invalid;
    if (!std::isfinite(comingTime() + intervalSeconds)) return TimerId::Invalid;
    auto seq = nextTimerSeq_++;
    auto id = static_cast<TimerId>(seq);
    timers_.push_back({id, comingTime() + intervalSeconds, seq, std::move(fn), intervalSeconds});
    return id;
}

void Context::cancelTimer(TimerId id) {
    if (id == TimerId::Invalid) return;
    std::erase_if(timers_, [&](const TimerEntry& t) { return t.id == id; });
}

std::optional<double> Context::timerDue(TimerId id) const {
    if (id == TimerId::Invalid) return std::nullopt;
    for (const TimerEntry& t : timers_)
        if (t.id == id) return t.due;
    return std::nullopt;
}

namespace {
// A repeating timer's next due time after firing at `now`: due plus whole intervals, the first
// one past now (one fire per update, the missed periods skipped). Always > now.
double nextRepeatDue(double due, double interval, double now) {
    double next = due + interval;
    if (next <= now) next = due + (std::floor((now - due) / interval) + 1.0) * interval;
    if (!(next > now)) next = now + interval;  // rounding
    if (!(next > now)) next = std::nextafter(now, std::numeric_limits<double>::infinity());  // tiny interval
    return next;
}
}  // namespace

std::optional<double> Context::timeUntilNextTimer() const {
    std::optional<double> next = animator_.core().nextWork();
    if (timers_.empty()) return next;
    double due = timers_.front().due;
    for (const TimerEntry& t : timers_) due = std::min(due, t.due);
    const double timer = std::max(0.0, due - comingTime());
    return next ? std::min(*next, timer) : timer;
}

void Context::update(double dtSeconds) {
    if (tearingDown_ || draining_) return;
    discardPreparedFrame();
    struct Reset {
        Context& c;
        ~Reset() {
            c.draining_ = false;
            c.animator_.core().endRound();
            // A render() in this update may have taken the request that the rest of it needs.
            if (c.updateUnfinished_) c.requestRedraw();
        }
    } reset{*this};
    draining_ = true;
    updateUnfinished_ = true;  // stays so when an exception leaves this function
    if (std::isfinite(dtSeconds) && dtSeconds > 0) time_ += dtSeconds;
    // The announced one, known by its dt. One of another dt, which a handler runs itself, leaves
    // that one's time to come; one of the same dt is taken for it.
    if (dtSeconds == announced_) announced_ = 0;
    animator_.core().beginRound(dtSeconds);
    animator_.core().updated = true;
    routeEvents();
    checkCaptureTimeout();
    {
        // Leaving this scope flushes deferred removals, before layout runs.
        DispatchGuard guard(*this);
        std::vector<std::function<void()>> jobs;
        {
            std::lock_guard lock(postMutex_);
            jobs.swap(postQueue_);
        }
        std::size_t i = 0;
        try {
            for (; i < jobs.size(); ++i) jobs[i]();
        } catch (...) {
            std::lock_guard lock(postMutex_);
            postQueue_.insert(postQueue_.begin(), std::make_move_iterator(jobs.begin() + static_cast<std::ptrdiff_t>(i) + 1),
                              std::make_move_iterator(jobs.end()));
            throw;
        }
        // Timers added while this loop runs have seq >= seqAtStart and wait for the next update.
        const std::uint64_t seqAtStart = nextTimerSeq_;
        for (;;) {
            auto best = timers_.end();
            for (auto it = timers_.begin(); it != timers_.end(); ++it) {
                if (it->due > time_ || it->seq >= seqAtStart) continue;
                if (best == timers_.end() || it->due < best->due ||
                    (it->due == best->due && it->seq < best->seq))
                    best = it;
            }
            if (best == timers_.end()) break;
            if (best->interval > 0) {
                // Repeating: the entry stays (so fn can cancel it) with its next due time, past
                // time_, so it fires once in this update. fn is held here while it runs and put
                // back after, unless fn cancelled the timer; an exception puts it back too.
                best->due = nextRepeatDue(best->due, best->interval, time_);
                struct PutBack {
                    std::vector<TimerEntry>& timers;
                    TimerId id;
                    std::function<void()> fn;
                    ~PutBack() {
                        for (TimerEntry& t : timers)
                            if (t.id == id) { t.fn = std::move(fn); break; }
                    }
                } held{timers_, best->id, std::move(best->fn)};
                held.fn();
            } else {
                auto fn = std::move(best->fn);
                timers_.erase(best);
                fn();
            }
        }
        // Texture names, then windowScalesChanged (texture_names.cpp): after jobs and timers,
        // before styles, so a re-resolved skin or a re-parsed theme paints in this update.
        resolvePendingTextureNames();
        // Reloads that failed since the last update (setTextureReloader). Taken first: a
        // handler's own texture calls may queue more, for the next update.
        if (!failedReloads_.empty()) {
            const std::vector<TextureId> failed = std::exchange(failedReloads_, {});
            for (TextureId id : failed) textureReloadFailed.emit(id);
        }
    }
    pollGamepads();
    // Animations (with their own DispatchGuard): widget ticks, instances, then due callbacks.
    animator_.core().step(dtSeconds);
    // A tooltip ghost that ended lets its retired content go (removed by the next flush).
    for (Window* w : windowPtrs_) w->settleTooltipGhost();
    animator_.core().owed = 0;  // the styles have the dt themselves
    checkCaptureOwner();  // before the styles and the layout of what its done changes
    updateStyles(std::isfinite(dtSeconds) && dtSeconds > 0 ? static_cast<float>(dtSeconds) : 0.f);
    // After the styles (an in-place theme reload has re-resolved), before layout (what the calls
    // invalidate is laid out now).
    notifyThemeChanged();
    notifyStringsChanged();
    ++layoutStep_;
    layoutWindows();
    // Keyboard avoidance (keyboard_avoidance.cpp) reads the new layout; a new lift, a reveal or
    // a restored offset gets one more layout pass, at most.
    bool relayout = false;
    {
        // textInputArea() and the reveal's hooks run here: removals and window destruction
        // wait, and a window they create is indexed, not iterated over.
        DispatchGuard guard(*this);
        for (std::size_t i = 0; i < windowPtrs_.size(); ++i) relayout |= windowPtrs_[i]->avoidKeyboard();
    }
    if (relayout) layoutWindows();
    // Size-relative keys evaluated before the layout read the new bounds, before any paint.
    animator_.core().runRelayouts();
    // Appear triggers of what became visible, now that it is laid out (its first paint shows
    // the first values) and before the hover refresh (a widget appearing under a resting
    // pointer is hovered in this update).
    animator_.core().runAppears();
    {
        // The refresh asks Widget::tooltipAt (user code): removals wait until every window's
        // hover is refreshed.
        DispatchGuard guard(*this);
        for (Window* w : windowPtrs_) w->refreshHover();
        for (Window* w : windowPtrs_) w->startOwedFocusTooltip();  // after a drag
        checkCaptureOwner();  // what the layout hid
        // The hover signals owed since the last event: hides, removals, moves and layouts in
        // this update or between updates, and this refresh. Indexed: a handler may create a window.
        for (std::size_t i = 0; i < windowPtrs_.size(); ++i) windowPtrs_[i]->emitHoverSignals();
    }
    // Deferred errors first, so a throwing platform cannot hide them; if one is rethrown the
    // area goes out on the next update (sentArea_ is unchanged).
    rethrowDeferred();
    for (Window* w : windowPtrs_) w->sendTextInputArea();
    // Accessibility (access_tree.cpp): only while a bridge is installed and a reader is active.
    if (accessTree_ && accessBridge_ && screenReaderActive_) {
        DispatchGuard guard(*this);
        detail::AccessTreeBuilder::flush(*this, *accessTree_);
    }
    // A bridge or reader turned off during the bridge's call frees the tree now.
    if (accessTree_ && !(accessBridge_ && screenReaderActive_)) syncAccessibilityTree();
    updateUnfinished_ = false;
}

void Context::announceUpdate(std::optional<double> dt) {
    if (tearingDown_ || draining_) return;
    detail::AnimatorCore& core = animator_.core();
    if (dt) {
        core.beginRound(*dt);
        core.ahead = core.owed;
        announced_ = core.owed;
    } else {
        announced_ = 0;
        core.ahead.reset();
        core.endRound();
    }
}

void Context::updateStyles(float dt) {
    bool animating = false;
    for (Window* w : windowPtrs_) {
        animating |= Widget::updateStyleTree(*w->rootPtr_, dt);
        animating |= Widget::updateStyleTree(*w->overlayPtr_, dt);
    }
    if (animating) requestRedraw();
    // The enter and leave triggers the walk queued, and the theme restarts (inside a
    // DispatchGuard).
    animator_.core().runStyleTriggers();
}

void Context::setTheme(std::shared_ptr<const Theme> t) { setTheme(std::move(t), 0.f); }

void Context::setTheme(std::shared_ptr<const Theme> t, float transitionSeconds) {
    appearanceThemes_.reset();
    applyTheme(std::move(t), transitionSeconds);
}

void Context::applyTheme(std::shared_ptr<const Theme> t, float transitionSeconds) {
    discardPreparedFrame();
    theme_ = t ? std::move(t) : themes::dark();
    // The layout values snap either way, so layout runs once, now.
    const bool blend = std::isfinite(transitionSeconds) && transitionSeconds > 0.f && !reducedMotion();
    for (Window* w : windowPtrs_) {
        if (blend) {
            Widget::transitionStyleTree(*w->rootPtr_, transitionSeconds);
            Widget::transitionStyleTree(*w->overlayPtr_, transitionSeconds);
        } else {
            Widget::snapStyleTree(*w->rootPtr_);
            Widget::snapStyleTree(*w->overlayPtr_);
        }
        w->bumpLayoutEpoch();
    }
    themeChangePending_ = true;
    requestRedraw();
}

namespace {
// w and its subtree, parents first, each that `want` picks.
template <class Want>
void collectTree(Widget& w, std::vector<Widget*>& out, const Want& want) {
    if (want(w)) out.push_back(&w);
    for (const std::unique_ptr<Widget>& c : w.children()) collectTree(*c, out, want);
}
}  // namespace

void Context::markEveryWidget(bool Widget::* due) {
    for (Window* w : windowPtrs_) {
        w->rootPtr_->markTree(due);
        w->overlayPtr_->markTree(due);
    }
}

bool Context::noticeOwed() const {
    return themeChangePending_ || themeWidgetsPending_ || themeSignalPending_ || fontFactorSignalPending_ ||
           stringsChangePending_ || stringsNoticePending_ ||
           // Changed by a handler after the theme step compared them.
           fonts_->fontsGeneration() != themeFontsGeneration_ || fontFactor() != notifiedFontFactor_ ||
           fixedFontFactor() != notifiedFixedFontFactor_;
}

void Context::notifyThemeChanged() {
    const std::uint64_t generation = fonts_->fontsGeneration();
    if (generation != themeFontsGeneration_) {
        themeFontsGeneration_ = generation;
        themeChangePending_ = true;
    }
    if (themeChangePending_) {
        // Every widget in a window now is owed a call (one added later is not).
        themeChangePending_ = false;
        markEveryWidget(&Widget::themeChangeDue_);
        // Laid out in this update also when the change came from a handler, after which the last
        // update laid out. Otherwise the layout is due already, so this adds no pass.
        for (Window* w : windowPtrs_) w->bumpLayoutEpoch();
        themeWidgetsPending_ = themeSignalPending_ = true;
    }
    // A new font factor (any of the three paths, however many changes since the last update):
    // every widget is owed a call, then fontFactorChanged, but not the theme signal. A new factor
    // for fixed text size subtrees alone (a preset font scale the capped factor hides) owes the
    // calls only.
    const float factor = fontFactor(), fixedFactor = fixedFontFactor();
    const bool fontChanged = factor != notifiedFontFactor_;
    if (fontChanged || fixedFactor != notifiedFixedFontFactor_) {
        notifiedFontFactor_ = factor;
        notifiedFixedFontFactor_ = fixedFactor;
        markEveryWidget(&Widget::themeChangeDue_);
        for (Window* w : windowPtrs_) w->bumpLayoutEpoch();  // as above
        themeWidgetsPending_ = true;
        if (fontChanged) fontFactorSignalPending_ = true;
    }
    if (!themeWidgetsPending_ && !themeSignalPending_ && !fontFactorSignalPending_) return;
    // Cleared first: a change a call makes from here on is heard in the next update.
    const bool themeSignal = themeSignalPending_, fontSignal = fontFactorSignalPending_;
    themeWidgetsPending_ = themeSignalPending_ = fontFactorSignalPending_ = false;
    DispatchGuard guard(*this);
    // Listed first: a call may add widgets (not called) or create windows. Removals wait for the
    // guard, so every widget listed stays alive; one removed by an earlier call is skipped.
    std::vector<Widget*>& walk = themeWalk_;
    walk.clear();
    auto due = [](const Widget& x) { return x.themeChangeDue_; };
    for (Window* w : windowPtrs_) {
        collectTree(*w->rootPtr_, walk, due);
        collectTree(*w->overlayPtr_, walk, due);
    }
    for (std::size_t i = 0; i < walk.size(); ++i) {
        Widget* x = walk[i];
        x->themeChangeDue_ = false;
        if (x->dying_ || removalPending(*x)) continue;
        try {
            x->themeChanged();
        } catch (...) {
            // Like the other queued notifications: the rest (still flagged), then the signal,
            // run in the next update.
            themeWidgetsPending_ = true;
            themeSignalPending_ = themeSignalPending_ || themeSignal;
            fontFactorSignalPending_ = fontFactorSignalPending_ || fontSignal;
            walk.clear();
            throw;
        }
    }
    walk.clear();
    if (themeSignal) {
        try {
            themeChanged.emit();
        } catch (...) {
            fontFactorSignalPending_ = fontFactorSignalPending_ || fontSignal;  // next update
            throw;
        }
    }
    if (fontSignal) fontFactorChanged.emit();
}

namespace {
// One code point that can stand in a typed sum without being read as another part of it.
bool isSeparator(std::string_view s, bool group) {
    if (s.empty()) return false;
    std::size_t i = 0;
    const char32_t c = detail::decodeUtf8(s, i);
    if (i != s.size()) return false;
    // A wrong byte reads as U+FFFD of one byte; the real U+FFFD has three.
    if (c == 0xFFFD && i == 1) return false;
    if (c == U' ') return group;  // a sum has spaces of its own; groups are never typed
    if (c < 0x20 || (c >= 0x7F && c < 0xA0) || std::u32string_view(U"+-*/()").contains(c)) return false;
    switch (detail::charClass(c)) {
    case 0: return c == 0xA0 || c == 0x202F || c == 0x2009;  // the spaces that group numbers
    case 1: return c == U'_' || c == 0x066B || c == 0x066C;  // Arabic marks, among the letters
    default: return c != 0x2028 && c != 0x2029;              // punctuation, but no line separator
    }
}

// Whether Date::parse reads back what the pattern writes. One date has a single-digit day and
// month, the other two digits each: where fields run together, one of them fails.
bool isDateFormat(std::string_view pattern) {
    for (const Date d : {Date{2001, 2, 3}, Date{2013, 11, 28}})
        if (Date::parse(d.format(pattern), pattern) != d) return false;
    return true;
}

Region checkedRegion(Region r) {
    Region standard;
    if (!isSeparator(r.decimalSeparator, false)) r.decimalSeparator = standard.decimalSeparator;
    if (!isSeparator(r.groupSeparator, true)) r.groupSeparator = standard.groupSeparator;
    if (r.groupSeparator == r.decimalSeparator) r.groupSeparator = r.decimalSeparator == "." ? "," : ".";
    if (r.firstWeekday < 0 || r.firstWeekday > 6) r.firstWeekday = standard.firstWeekday;
    if (!isDateFormat(r.dateFormat)) r.dateFormat = std::move(standard.dateFormat);
    return r;
}
}  // namespace

void Context::setStrings(Strings s) {
    // A new table: whoever holds the old one keeps it unchanged.
    strings_ = std::make_shared<const Strings>(std::move(s));
    stringsOrRegionChanged();
}

void Context::setLayoutDirection(LayoutDirection d) {
    if (d == layoutDirection_) return;
    layoutDirection_ = d;
    layoutDirectionUsed_ = true;
    ++layoutTurns_;
    discardPreparedFrame();
    for (Window* w : windowPtrs_) w->bumpLayoutEpoch();
    requestRedraw();
}

void Context::setRegion(Region r) {
    r = checkedRegion(std::move(r));
    if (r == region_) return;
    region_ = std::move(r);
    stringsOrRegionChanged();
}

void Context::stringsOrRegionChanged() {
    discardPreparedFrame();
    for (Window* w : windowPtrs_) w->bumpLayoutEpoch();
    stringsChangePending_ = true;
    requestRedraw();
}

// As notifyThemeChanged, with flags of its own: a widget can be owed both calls.
void Context::notifyStringsChanged() {
    if (stringsChangePending_) {
        // Every widget in a window now is owed a call (one added later is not).
        stringsChangePending_ = false;
        markEveryWidget(&Widget::stringsChangeDue_);
        for (Window* w : windowPtrs_) {
            w->bumpLayoutEpoch();  // as in notifyThemeChanged
            w->dropTooltipSpot();  // its text is a copy in the old language
        }
        stringsNoticePending_ = true;
    }
    if (!stringsNoticePending_) return;
    // Cleared first: a change a call makes from here on is heard in the next update.
    stringsNoticePending_ = false;
    DispatchGuard guard(*this);
    // Listed first, as in notifyThemeChanged.
    std::vector<Widget*>& walk = stringsWalk_;
    walk.clear();
    auto due = [](const Widget& x) { return x.stringsChangeDue_; };
    for (Window* w : windowPtrs_) {
        collectTree(*w->rootPtr_, walk, due);
        collectTree(*w->overlayPtr_, walk, due);
    }
    for (std::size_t i = 0; i < walk.size(); ++i) {
        Widget* x = walk[i];
        x->stringsChangeDue_ = false;
        if (x->dying_ || removalPending(*x)) continue;
        try {
            x->stringsChanged();
        } catch (...) {
            // The rest (still flagged), then the signal, run in the next update.
            stringsNoticePending_ = true;
            walk.clear();
            throw;
        }
    }
    walk.clear();
    stringsChanged.emit();
}

void Context::setSystemAppearance(Appearance a) {
    if (a == systemAppearance_) return;
    systemAppearance_ = a;
    applyAppearance(true);
    DispatchGuard guard(*this);
    systemSettingsChanged.emit();
}

void Context::followSystemAppearance(AppearanceThemes t) {
    appearanceThemes_ = std::move(t);
    applyAppearance(false);
}

void Context::stopFollowingSystemAppearance() { appearanceThemes_.reset(); }

bool Context::followsTheme(const Theme* t) const {
    if (!appearanceThemes_ || !t) return false;
    const AppearanceThemes& f = *appearanceThemes_;
    const Theme* dark = f.dark ? f.dark.get() : themes::dark().get();
    const Theme* light = f.light ? f.light.get() : themes::light().get();
    return t == dark || t == light;
}

void Context::applyAppearance(bool transition) {
    if (!appearanceThemes_ || systemAppearance_ == Appearance::Unknown) return;
    const AppearanceThemes& f = *appearanceThemes_;
    std::shared_ptr<const Theme> next = systemAppearance_ == Appearance::Dark ? f.dark : f.light;
    if (!next) next = systemAppearance_ == Appearance::Dark ? themes::dark() : themes::light();
    applyTheme(std::move(next), transition ? f.transitionSeconds : 0.f);
}

void Context::applyFollowedTheme() {
    if (!appearanceThemes_) return;
    const AppearanceThemes& f = *appearanceThemes_;
    const bool light = systemAppearance_ == Appearance::Light;
    std::shared_ptr<const Theme> next = light ? f.light : f.dark;
    if (!next) next = light ? themes::light() : themes::dark();
    applyTheme(std::move(next), 0.f);
}

// Two rounds, then the auto-closes. Round 1, every window: layout if dirty, then the
// afterLayout() hooks. Round 2, the windows (a fresh list, so windows the hooks created count;
// windows whose destruction they queued do not) that are layout-dirty or have pending
// afterLayout() requests after round 1's hooks (a view that bound rows in afterLayout and
// invalidated itself): layout if dirty, then the requests made by round-1 hooks or round-2
// arranges. Requests made by round-2 hooks wait for the next update, which bounds the work per
// update. Between the rounds, every window a round-1 hook ran in or that runs round 2 has its
// styles brought up to date with no time passing (updateStyleTree with dt 0: a state set by a
// hook, such as a bound row's Checked, resolves now and starts its transition as the next frame
// would have, and a style that changes the layout invalidates it, so round 2 lays it out).
//
// The dirty flag is cleared before arranging, so an arrange() that invalidates again is laid
// out in round 2 (or, in round 2, on the next update). The roots are arranged directly (their
// children through arrangeCached, so a round-2 layout re-lays out only the invalidated paths). A
// change of the font provider's fontsGeneration() (FontSystem::addFont) or of its word breaker (another
// Context's setWordBreaker, when they share it), checked before each round, re-lays out every window.
// The overlay is arranged after the root, so popups read their anchors' new rects. Arrange runs no user
// code: popups that must auto-close are only marked there, and decided here after the last round, so a
// resized handler or hook that brings an anchor back into view keeps its popup open; the others close
// (their `closed` handlers run in this dispatch scope). The windows those handlers leave layout-dirty
// get one more round, so what they changed is laid out before the paint; marks made there wait for the
// next update. A throwing hook propagates: round 2 does not run, and the hooks after it in its round,
// like the marks, wait for the next update's layout.
void Context::layoutWindows() {
    DispatchGuard guard(*this);
    // Window destruction is deferred by the guard, so every window listed stays alive.
    auto checkFonts = [&] {
        if (fonts_.get() == layoutFonts_ && fonts_->fontsGeneration() == layoutFontsGeneration_ &&
            fonts_->wordBreakerGeneration() == layoutWordsGeneration_)
            return;
        layoutFonts_ = fonts_.get();
        layoutFontsGeneration_ = fonts_->fontsGeneration();
        layoutWordsGeneration_ = fonts_->wordBreakerGeneration();
        for (Window* w : windowPtrs_) w->bumpLayoutEpoch();
    };
    std::vector<Window*>& hooked = layoutHooked_;  // windows in which a round-1 hook ran
    hooked.clear();
    auto round = [&](const std::vector<Window*>& ws, bool first) {
        for (Window* w : ws) {
            if (!w->layoutDirty_) continue;
            w->layoutDirty_ = false;
            w->rootPtr_->arrange(w->rootRect());
            w->overlayPtr_->arrange(w->rootRect());
            requestRedraw();
        }
        // resized signals, then the afterLayout() hooks (scrolled signals, row binding). Removal
        // is deferred under the guard, so every widget taken here stays alive through the loop;
        // sizes changed and requests made by these calls wait for round 2 (in round 2, for the
        // next update).
        for (Window* w : ws) {
            std::vector<Widget*>& due = w->resizedDue_;
            due.clear();
            due.swap(w->resizedQueue_);
            if (due.empty()) continue;
            if (first) hooked.push_back(w);
            // Tree order, parents first (arrange order is not always that: an arrange may size
            // its children before calling Widget::arrange).
            if (due.size() > 1) std::ranges::stable_sort(due, Widget::treeOrderLess);
            for (Widget* x : due) x->resizeQueued_ = false;
            std::size_t i = 0;
            try {
                for (; i < due.size(); ++i)
                    if (Widget* x = due[i]; !x->dying_ && !removalPending(*x) && x->window_ == w) x->emitResized();
            } catch (...) {
                // Those after it are owed still, before what was queued meanwhile.
                for (std::size_t k = due.size(); k-- > i + 1;) {
                    if (due[k]->window_ != w || due[k]->resizeQueued_) continue;
                    due[k]->resizeQueued_ = true;
                    w->resizedQueue_.insert(w->resizedQueue_.begin(), due[k]);
                }
                throw;
            }
        }
        for (Window* w : ws) {
            // The two lists trade places, so both keep their capacity.
            std::vector<Widget*>& due = w->afterLayoutDue_;
            due.clear();
            due.swap(w->afterLayout_);
            if (first && !due.empty() && std::ranges::find(hooked, w) == hooked.end()) hooked.push_back(w);
            std::size_t i = 0;
            try {
                for (; i < due.size(); ++i)
                    if (Widget* x = due[i]; !x->dying_ && !removalPending(*x)) x->afterLayout();
            } catch (...) {
                // Those after it are owed still, before what was asked for meanwhile, in the window
                // they are in now.
                for (std::size_t k = due.size(); k-- > i + 1;) {
                    if (!due[k]->window_) continue;
                    std::vector<Widget*>& to = due[k]->window_->afterLayout_;
                    std::erase(to, due[k]);
                    to.insert(due[k]->window_ == w ? to.begin() : to.end(), due[k]);
                }
                throw;
            }
        }
    };
    checkFonts();
    layoutRound_.assign(windowPtrs_.begin(), windowPtrs_.end());  // a copy: a hook may create a window
    round(layoutRound_, true);
    checkFonts();
    auto alive = [&](Window* w) {
        return std::find(pendingWindows_.begin(), pendingWindows_.end(), w) == pendingWindows_.end();
    };
    auto runsAgain = [&](Window* w) {
        return (w->layoutDirty_ || !w->afterLayout_.empty() || !w->resizedQueue_.empty()) && alive(w);
    };
    // Styles with no time passing, for every window a round-1 hook ran in (a hook that only set
    // a state, such as a recycled row's Checked, is styled before the paint) and every window
    // that runs round 2. A layout-affecting style invalidates, so it is checked before choosing
    // the round-2 windows.
    bool animating = false;
    for (Window* w : windowPtrs_) {
        if (!alive(w) || (!runsAgain(w) && std::find(hooked.begin(), hooked.end(), w) == hooked.end())) continue;
        animating |= Widget::updateStyleTree(*w->rootPtr_, 0.f);
        animating |= Widget::updateStyleTree(*w->overlayPtr_, 0.f);
    }
    if (animating) requestRedraw();
    animator_.core().runStyleTriggers();  // what those style updates queued
    std::vector<Window*>& again = layoutAgain_;
    again.clear();
    for (Window* w : windowPtrs_)
        if (runsAgain(w)) again.push_back(w);
    if (!again.empty()) round(again, false);
    // The auto-closes the rounds marked (and owner-hidden ones queued since the last update),
    // decided now that no round is left: a popup whose anchor a resized handler or a hook brought
    // back into view stays open (and is placed again on the next layout, in case no round has
    // placed it since), the others close. Entries are taken one at a time because a handler may
    // hide or remove another marked popup (which purges it). A copy of the window list: a
    // `closed` handler may create a window.
    layoutRound_.assign(windowPtrs_.begin(), windowPtrs_.end());
    for (Window* w : layoutRound_) {
        while (!w->autoClose_.empty()) {
            const Window::AutoClose e = w->autoClose_.front();
            w->autoClose_.erase(w->autoClose_.begin());
            Popup* p = e.popup;
            if (!p->isOpen()) continue;
            const Widget* a = p->anchor();
            if (!e.always && a && a->window() == w && !Window::anchorOutOfView(*a)) {
                p->invalidateLayout();
                continue;
            }
            p->close();
        }
    }
    // What those `closed` (and Close feedback) handlers changed is laid out before the paint:
    // one more round for each window they left layout-dirty. Bounded: a popup this round marks
    // waits for the next update's drain, as do the requests its hooks make.
    again.clear();
    for (Window* w : windowPtrs_)
        if (w->layoutDirty_ && alive(w)) again.push_back(w);
    if (again.empty()) return;
    animating = false;
    for (Window* w : again) {
        animating |= Widget::updateStyleTree(*w->rootPtr_, 0.f);
        animating |= Widget::updateStyleTree(*w->overlayPtr_, 0.f);
    }
    if (animating) requestRedraw();
    animator_.core().runStyleTriggers();
    round(again, false);
}

float Context::userScale() const {
    return preset_.scale == 1.0f ? userScale_ : std::clamp(userScale_ * preset_.scale, 1.0f / 64, 64.0f);
}

void Context::setScalePreset(ScalePreset p) {
    p = sanitizedPreset(std::move(p));
    const ScalePreset& o = preset_;
    if (p.name == o.name && p.scale == o.scale && p.fontScale == o.fontScale &&
        p.minTargetSize == o.minTargetSize && p.overscan == o.overscan && p.safeMargin == o.safeMargin)
        return;
    discardPreparedFrame();
    const float before = userScale();
    preset_ = std::move(p);
    const float after = userScale();
    for (Window* w : windowPtrs_)
        if (w->hoverPos_) w->hoverPos_->pos = w->hoverPos_->pos * (before / after);
    for (Window* w : windowPtrs_) {
        Widget::snapStyleTree(*w->rootPtr_);
        Widget::snapStyleTree(*w->overlayPtr_);
        w->bumpLayoutEpoch();
    }
    requestRedraw();
    scalePresetChanged.emit();
}

float Context::textScale() const {
    if (!textScaleSettings_.followSystem) return 1.0f;
    return std::clamp(systemTextScale_, 0.5f, textScaleSettings_.maxScale);
}

float Context::fontFactor() const { return std::clamp(preset_.fontScale * textScale(), 0.5f, 4.0f); }

float Context::fixedFontFactor() const { return std::clamp(preset_.fontScale, 0.5f, 4.0f); }

void Context::setSystemTextScale(float factor) {
    if (!(std::isfinite(factor) && factor > 0)) factor = 1.0f;
    if (factor == systemTextScale_) return;
    const float before = textScale();
    systemTextScale_ = factor;
    textScaleChanged(before);
    DispatchGuard guard(*this);
    systemSettingsChanged.emit();
}

void Context::setTextScaleSettings(TextScaleSettings s) {
    if (!(std::isfinite(s.maxScale) && s.maxScale >= 1.0f)) s.maxScale = s.maxScale > 1.0f ? 8.0f : 1.0f;
    textScaleSettingsSet_ = true;
    if (s == textScaleSettings_) return;
    const float before = textScale();
    textScaleSettings_ = s;
    textScaleChanged(before);
}

void Context::setSystemReducedMotion(bool on) {
    if (on == systemReducedMotion_) return;
    const bool before = reducedMotion();
    systemReducedMotion_ = on;
    if (reducedMotion() != before) requestRedraw();
    DispatchGuard guard(*this);
    systemSettingsChanged.emit();
}

void Context::setReducedMotionOverride(std::optional<bool> v) {
    const bool before = reducedMotion();
    reducedMotionOverride_ = v;
    if (reducedMotion() != before) requestRedraw();
}

// A new textScale(): styles re-resolve without animating and every window lays out again.
void Context::textScaleChanged(float before) {
    if (textScale() == before) return;
    discardPreparedFrame();
    for (Window* w : windowPtrs_) {
        Widget::snapStyleTree(*w->rootPtr_);
        Widget::snapStyleTree(*w->overlayPtr_);
        w->bumpLayoutEpoch();
    }
    requestRedraw();
}

void Context::setUserScale(float s) {
    if (!validScale(s)) return;
    const float before = userScale();
    if (s != userScale_) discardPreparedFrame();
    const bool changed = s != userScale_;
    userScale_ = s;
    // The resting mouse stays at the same platform point, which is a different layout point.
    const float after = userScale();
    for (Window* w : windowPtrs_)
        if (w->hoverPos_) w->hoverPos_->pos = w->hoverPos_->pos * (before / after);
    for (Window* w : windowPtrs_) {
        if (changed) w->bumpLayoutEpoch();
        else w->rootPtr_->invalidateLayout();
    }
    requestRedraw();
}

void Context::deferRemove(Widget& w) {
    if (w.pendingRemoval_) return;
    w.pendingRemoval_ = true;
    pendingWidgets_.push_back(&w);
}

// Called from ~Widget so neither the pending list nor the window's pointer state holds a
// dangling pointer.
void Context::forget(Widget& w) {
    if (capture_ && capture_->owner == &w) capture_.reset();  // silently (captureNextInput)
    if (w.pendingRemoval_) std::erase(pendingWidgets_, &w);
    std::erase_if(retiredGestures_, [&](const std::unique_ptr<GestureRecognizer>& r) { return r->widget() == &w; });
    dragForget(w);
    animator_.core().widgetGone(w);
    if (accessTree_) detail::AccessTreeBuilder::widgetGone(*accessTree_, w);
    if (w.window_) w.window_->onSubtreeUnavailable(w, true);
}

// O(depth): each queued widget carries its own flag.
bool Context::removalPending(const Widget& w) const {
    for (const Widget* x = &w; x; x = x->parent_)
        if (x->pendingRemoval_ || (x->visual_ && x->visual_->exitRemoves)) return true;
    return false;
}

void Context::flushDeferred() {
    if (flushing_) return;
    struct Reset { bool& f; ~Reset() { f = false; } } reset{flushing_};
    flushing_ = true;
    // Destroyed callbacks may remove more widgets (immediately, as depth is 0) or
    // destroy windows, so loop until both lists are empty.
    while (!pendingWidgets_.empty() || !pendingWindows_.empty() || !retiredGestures_.empty()) {
        if (!retiredGestures_.empty()) {
            // Removed recognisers: their destructors run no user code.
            std::vector<std::unique_ptr<GestureRecognizer>> retired;
            retired.swap(retiredGestures_);
        } else if (!pendingWidgets_.empty()) {
            Widget* w = pendingWidgets_.front();
            pendingWidgets_.erase(pendingWidgets_.begin());
            // Cleared also on a widget already dying in an ancestor's teardown, whose own
            // removal is moot.
            w->pendingRemoval_ = false;
            if (!w->dying_) w->removeNow();
        } else {
            Window* w = pendingWindows_.front();
            pendingWindows_.erase(pendingWindows_.begin());
            // The window is torn down even when this throws; keep flushing and keep the first
            // error for rethrowDeferred().
            try {
                destroyWindowNow(*w);
            } catch (...) {
                deferError(std::current_exception());
            }
        }
    }
}

void Context::deferError(std::exception_ptr e) {
    if (!deferredError_) deferredError_ = std::move(e);
}

void Context::rethrowDeferred() {
    if (dispatching()) return;
    // What the app's word breaker threw in a layout.
    if (std::exception_ptr e = fonts_->takeWordBreakerError()) deferError(std::move(e));
    if (!deferredError_) return;
    std::rethrow_exception(std::exchange(deferredError_, nullptr));
}

void Context::discardPreparedFrame() {
    framePrepared_ = false;
    prepared_.clear();
    preparedIds_.clear();
}

Context::DispatchGuard::~DispatchGuard() {
    if (--ctx_.dispatchDepth_ == 0) ctx_.flushDeferred();
}

}  // namespace wb
