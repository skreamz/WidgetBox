#include "widgetbox/world_screen.hpp"

#include <cmath>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

#include "fnv.hpp"
#include "widgetbox/context.hpp"

namespace wb {

namespace {

std::uint32_t buttonBit(int button) {
    return std::uint32_t{1} << (button < 0 ? 0 : button > 31 ? 31 : button);
}

// Gamepad B down, Escape without modifiers, or Key::Back; never a repeat.
bool isBack(const Event& e) {
    if (auto* g = std::get_if<GamepadEvent>(&e)) return g->down && !g->repeat && g->button == GamepadButton::B;
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (!k->down || k->repeat) return false;
        if (k->key == Key::Back) return true;
        const Modifiers& m = k->mods;
        return k->key == Key::Escape && !m.shift && !m.ctrl && !m.alt && !m.super;
    }
    return false;
}

bool finite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }

bool inUnit(Vec2 v) { return v.x >= 0.f && v.x <= 1.f && v.y >= 0.f && v.y <= 1.f; }

}  // namespace

bool detail::WorldScreenRoot::handleEvent(const Event& e) {
    if (!screen_ || !screen_->hasFocus() || !isBack(e)) return false;
    screen_->backRequested.emit();
    // A handler may have destroyed the screen (its window goes after this dispatch).
    if (screen_ && screen_->backLeaves_) screen_->leaveFocus();
    return true;
}

WorldScreen::WorldScreen(Context& ctx, WorldScreenDesc d) : ctx_(&ctx), alive_(std::make_shared<bool>(true)) {
    WindowDesc wd{.title = std::move(d.title), .size = d.size, .dpiScale = d.pixelsPerUnit,
                  .clearBackground = d.clearBackground};
    window_ = &ctx.createWindow(std::move(wd));
    id_ = window_->id();
    // A surface in the world, not a display: no safe insets, overscan or safeMargin.
    window_->worldSurface_ = true;
    window_->worldScreen_ = this;
    window_->setRespectSafeArea(false);
    try {
        root_ = &window_->root().add<detail::WorldScreenRoot>(this);
        // The window torn down without the screen (Context::destroyWindow, ~Context): the
        // screen's calls become no-ops.
        windowWatch_ = window_->root().destroyed.connect([this] {
            window_ = nullptr;
            root_ = nullptr;
            focusHeld_ = false;
        });
        rootWatch_ = root_->destroyed.connect([this] {
            root_ = nullptr;
            if (window_) window_->unfocusedKeyTarget_ = nullptr;
        });
        window_->unfocusedKeyTarget_ = root_;
        redirectWatch_ = ctx.inputRedirectChanged.connect([this](Window* w) {
            if (focusHeld_ && w != window_) noteLeft();
        });
    } catch (...) {
        window_->worldScreen_ = nullptr;
        ctx.destroyWindow(*window_);
        throw;
    }
}

Size WorldScreen::pixelSize() const {
    if (!window_) return {};
    const float s = window_->dpiScale();  // the window's cleaned value
    return {std::round(window_->size().w * s), std::round(window_->size().h * s)};
}

WorldScreen::~WorldScreen() {
    alive_.reset();
    redirectWatch_.disconnect();
    rootWatch_.disconnect();
    windowWatch_.disconnect();
    if (!window_) return;
    if (root_) root_->screen_ = nullptr;
    window_->unfocusedKeyTarget_ = nullptr;
    window_->worldScreen_ = nullptr;
    window_->accessibilityChanged_ = true;  // its tree goes with the projection
    // Inside a dispatch scope a throwing redirect slot's error is stored (redirectInput), and the
    // window's destruction is deferred to the scope's end, whose flush stores any error (from a
    // destroyed handler, or one already stored): both reach the next update() instead of
    // throwing out of this destructor.
    Context::DispatchGuard guard(*ctx_);
    // The redirect goes first, so the window's teardown (after this scope) sees input routed
    // where it is addressed. inputRedirectChanged(nullptr) fires; this screen's `left` does not.
    if (ctx_->inputRedirect() == window_) ctx_->redirectInput(nullptr);
    ctx_->destroyWindow(*window_);
}

WorldScreen::Ray* WorldScreen::findRay(std::uint64_t pointerId) {
    for (Ray& r : rays_)
        if (r.used && r.id == pointerId) return &r;
    return nullptr;
}

WorldScreen::Ray* WorldScreen::claimRay(std::uint64_t pointerId) {
    if (Ray* r = findRay(pointerId)) return r;
    for (Ray& r : rays_) {
        if (r.used) continue;
        r = Ray{};
        r.used = true;
        r.id = pointerId;
        return &r;
    }
    return nullptr;  // a fifth pointer
}

void WorldScreen::send(PointerAction a, const Ray& r, int button) {
    ctx_->queueEvent(id_, PointerEvent{.action = a, .type = r.type, .pos = r.pos, .button = button, .pointerId = r.id});
}

void WorldScreen::pointerMove(std::optional<Vec2> uv, std::uint64_t pointerId, PointerType type) {
    if (!window_) return;
    Ray* r = findRay(pointerId);
    const Size sz = window_->size();
    if (r && r->buttons != 0) {
        // Held: the press keeps its capture through a miss, and a drag may leave the screen.
        if (!uv || !finite(*uv)) return;
        r->pos = {uv->x * sz.w, uv->y * sz.h};
        send(PointerAction::Move, *r, 0);
        return;
    }
    if (!uv || !finite(*uv) || !inUnit(*uv)) {
        if (r && r->hasPos) send(PointerAction::Leave, *r, 0);
        if (r) *r = Ray{};
        return;
    }
    r = claimRay(pointerId);
    if (!r) return;
    r->type = type;
    r->hasPos = true;
    r->pos = {uv->x * sz.w, uv->y * sz.h};
    send(PointerAction::Move, *r, 0);
}

// A pointer's type is the one its moves gave it.
void WorldScreen::pointerDown(int button, std::uint64_t pointerId) {
    if (!window_) return;
    Ray* r = findRay(pointerId);
    const std::uint32_t bit = buttonBit(button);
    if (!r || !r->hasPos || (r->buttons & bit)) return;
    r->buttons |= bit;
    send(PointerAction::Down, *r, button);
}

void WorldScreen::pointerUp(int button, std::uint64_t pointerId) {
    if (!window_) return;
    Ray* r = findRay(pointerId);
    const std::uint32_t bit = buttonBit(button);
    if (!r || !(r->buttons & bit)) return;
    r->buttons &= ~bit;
    send(PointerAction::Up, *r, button);
}

void WorldScreen::scroll(Vec2 delta) {
    if (!window_ || !finite(delta)) return;
    const Ray* r = findRay(0);
    if (!r || !r->hasPos) return;
    ctx_->queueEvent(id_, ScrollEvent{r->pos, delta});
}

void WorldScreen::cancelPointers() {
    if (!window_) return;
    for (Ray& r : rays_) {
        if (!r.used) continue;
        for (int b = 0; b < 32; ++b)
            if (r.buttons & (std::uint32_t{1} << b)) send(PointerAction::Cancel, r, b);
        if (r.hasPos) send(PointerAction::Leave, r, 0);
        r = Ray{};
    }
}

void WorldScreen::enterFocus() {
    if (!window_) return;
    const std::weak_ptr<bool> alive = alive_;
    std::exception_ptr err;
    try {
        ctx_->redirectInput(window_);  // the previous holder leaves: its handlers may destroy this
    } catch (...) {
        err = std::current_exception();  // rethrown once the focus state is consistent
    }
    if (alive.expired()) {
        if (err) std::rethrow_exception(err);
        return;
    }
    // A throwing slot: the redirect may stand, so the screen holds it and will hear it leave.
    if (window_ && ctx_->inputRedirect() == window_) {  // else a leave handler took it back
        focusHeld_ = true;
        window_->setFocusVisible(true);
        if (root_) root_->enterFocus();
    }
    if (err) std::rethrow_exception(err);
}

void WorldScreen::leaveFocus() {
    if (!window_) return;
    const bool had = std::exchange(focusHeld_, false);
    const std::weak_ptr<bool> alive = alive_;
    // Host slots of inputRedirectChanged and blurred handlers may destroy this screen.
    std::exception_ptr err;
    if (ctx_->inputRedirect() == window_) {
        try {
            ctx_->redirectInput(nullptr);
        } catch (...) {
            err = std::current_exception();  // rethrown once the screen has left
        }
    }
    if (!alive.expired() && window_) {
        window_->clearFocus();
        if (had) left.emit();
    }
    if (err) std::rethrow_exception(err);
}

void WorldScreen::noteLeft() {
    focusHeld_ = false;
    const std::weak_ptr<bool> alive = alive_;
    if (window_) window_->clearFocus();  // blurred handlers may destroy this screen
    if (!alive.expired()) left.emit();
}

void WorldScreen::setAccessibilityProjection(WindowId host, std::function<std::optional<Rect>(Rect uiRect)> project) {
    accessHost_ = host;
    accessProject_ = std::move(project);
    // Placed again at the next accessibility flush (the old host and the new one both notice).
    if (window_) window_->accessibilityChanged_ = true;
}

bool WorldScreen::hasFocus() const { return window_ && ctx_->inputRedirect() == window_; }

bool WorldScreen::needsRender() const {
    if (!window_) return false;
    return !rendered_ || window_->contentHash() != renderedHash_;
}

void WorldScreen::invalidateRender() {
    rendered_ = false;
    ++invalidations_;
}

std::uint64_t WorldScreen::frameHash() const {
    if (!window_) return 0;
    detail::Fnv h;
    h.u64(window_->contentHash());
    h.u64(invalidations_);
    return h.h == 0 ? 1 : h.h;
}

void WorldScreen::markRendered() {
    if (!window_) return;
    rendered_ = true;
    renderedHash_ = window_->contentHash();
}

}  // namespace wb
