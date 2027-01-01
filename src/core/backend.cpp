// Context: renderer/platform attachment, texture registry, multi-window render and lifecycle.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "gesture_arena.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/world_screen.hpp"

namespace wb {

namespace {
constexpr auto kBuiltinWhite = TextureId{1};
}  // namespace

void Context::registerBuiltinTextures() {
    textures_[kBuiltinWhite] = {
        {1, 1, PixelFormat::RGBA8}, std::vector<std::byte>(4, std::byte{255}), false, {}, false};
}

void Context::uploadAllTextures() {
    if (!rendererUsable()) return;
    for (auto& [id, t] : textures_) {
        if (t.external) continue;
        ensurePixels(id, t);
        renderer_->createTexture(id, t.desc, t.pixels);
    }
}

void Context::ensurePixels(TextureId id, Texture& t) {
    if (t.external || !t.pixels.empty()) return;
    const auto expected = static_cast<std::size_t>(t.desc.width) * static_cast<std::size_t>(t.desc.height) *
                          static_cast<std::size_t>(bytesPerPixel(t.desc.format));
    std::optional<std::vector<std::byte>> px;
    if (t.reload) {
        try {
            px = t.reload();
        } catch (...) {
            px.reset();  // a throwing reloader fails like one that returns nullopt
        }
    }
    if (px && px->size() == expected) {
        t.pixels = std::move(*px);
        return;
    }
    t.pixels.assign(expected, std::byte{0});
    if (!t.reloadFailed) {
        t.reloadFailed = true;
        failedReloads_.push_back(id);
    }
}

void Context::setTextureReloader(TextureId id, TextureReloader reload) {
    if (id == kBuiltinWhite) return;
    const auto it = textures_.find(id);
    if (it == textures_.end() || it->second.external) return;
    // A dropped copy comes back through the reloader it was dropped under.
    if (!reload) ensurePixels(id, it->second);
    it->second.reload = std::move(reload);
}

MemoryTrimReport Context::trimMemory() {
    MemoryTrimReport report;
    discardPreparedFrame();
    report.textLayoutBytes = textCache_.bytes();
    textCache_.clear();
    // Every texture the last painted frame draws from: the font provider keeps the glyph data
    // on those, so the frame can be drawn again unchanged.
    std::vector<TextureId> inUse;
    for (const Window* w : windowPtrs_) {
        for (const DrawCmd& c : w->drawList_.commands) inUse.push_back(c.texture);
        for (const DrawLayer& l : w->drawList_.layers)
            inUse.insert(inUse.end(), l.fx.shaderTextures.begin(), l.fx.shaderTextures.end());
    }
    std::ranges::sort(inUse);
    inUse.erase(std::ranges::unique(inUse).begin(), inUse.end());
    const FontTrim fonts = fonts_->trimMemory(inUse);
    report.glyphPages = fonts.pages;
    report.glyphBytes = fonts.bytes;
    for (auto& [id, t] : textures_) {
        if (!t.reload || t.pixels.empty()) continue;
        report.imagePixelBytes += t.pixels.size();
        std::vector<std::byte>().swap(t.pixels);  // releases the capacity too
    }
    if (rendererUsable()) report.rendererBytes = renderer_->trimMemory();
    if (!suspended_) requestRedraw();
    return report;
}

void Context::setRenderer(RendererBackend* r) {
    renderer_ = r;
    // While suspended the new renderer gets nothing yet: resume() must give it everything.
    if (suspended_) deviceLost_ = true;
    // Ids destroyed while no renderer was usable: `r` may be the renderer an external id was
    // bound on. Ids are never reused, so destroying one `r` never had is harmless.
    if (rendererUsable())
        for (TextureId id : std::exchange(orphanedTextures_, {})) renderer_->destroyTexture(id);
    uploadAllTextures();
    requestRedraw();
}

void Context::setPlatform(PlatformBackend* p) {
    if (p == platform_) return;
    if (windowsGoing_ > 0)
        throw std::logic_error("Context::setPlatform: called while a window is being destroyed");
    PlatformBackend* old = platform_;
    // Internal slots, while the old platform is still current and its windows still exist: each
    // DockSpace reads its OS floats' windows into its layout and reconciles at its next
    // afterLayout (no user code).
    platformChanged_.emit();
    // Active text input moves with the platform: stopped on the old one before its windows go,
    // started on the new one after they are re-homed. Backend exceptions are swallowed.
    if (old) {
        for (Window* w : windowPtrs_) {
            if (!w->textInputActive_) continue;
            try { old->setTextInput(w->id_, std::nullopt); } catch (...) {}
        }
    }
    platform_ = p;
    // The platform's gesture defaults, until code sets its own (a platform without any, or one that
    // throws, leaves the settings as they are).
    if (p && !gestureSettingsSet_) {
        std::optional<GestureSettings> g;
        try {
            g = p->gestureDefaults();
        } catch (...) {
            // Unsupported.
        }
        if (g) {
            setGestureSettings(*g);
            gestureSettingsSet_ = false;
        }
    }
    if (p && !textScaleSettingsSet_) {
        std::optional<TextScaleSettings> t;
        try {
            t = p->textScaleDefaults();
        } catch (...) {
            // Unsupported.
        }
        if (t) {
            setTextScaleSettings(*t);
            textScaleSettingsSet_ = false;
        }
    }
    // The new platform has no caret rectangle yet: the next update() sends it.
    for (Window* w : windowPtrs_) w->sentArea_.reset();
    // Re-home every detached window as createWindow would have under p, with its kind (no
    // desktopPos: p places it). Backend exceptions are swallowed: the window just floats. A
    // Preview window is not re-created on a platform without previewWindows (it would show as an
    // ordinary window): it floats until the drag session destroys it (dragPlatformChanged).
    bool previews = false;
    if (p) try {
            previews = p->capabilities().previewWindows;
        } catch (...) {
            // Unsupported.
        }
    for (Window* w : windowPtrs_) {
        if (!w->detached_) continue;
        if (w->platformWindow_ && old) {
            try { old->destroyWindow(w->id_); } catch (...) {}
        }
        w->platformWindow_ = false;
        w->fallbackFloating_ = true;
        if (p && p->supportsMultipleWindows() && (w->kind_ != WindowKind::Preview || previews)) {
            try {
                p->createWindow(w->id_, WindowDesc{.title = w->title_, .size = w->size_, .dpiScale = w->dpi_, .detached = true,
                                                  .kind = w->kind_, .limits = w->limits()});
                w->platformWindow_ = true;
                w->fallbackFloating_ = false;
            } catch (...) {}
        }
    }
    // The other windows' limits (a re-homed one was created with its own).
    for (Window* w : windowPtrs_)
        if (!w->detached_ && w->limits_ != WindowLimits{}) w->sendLimits();
    if (p) {
        for (Window* w : windowPtrs_) {
            if (!w->textInputActive_) continue;
            try { p->setTextInput(w->id_, w->textInputOptions_); } catch (...) {}
        }
    }
    // A drag's preview window the new platform cannot show goes (its capture stays the old one's).
    dragPlatformChanged(old);
    // A composition in progress died with the old platform's text input: tell each focused
    // text-input widget (an empty TextEditingEvent ends a composition), or it would keep
    // waiting for the input method. Handlers run in a dispatch scope; their removals wait.
    // Every window is told even if a handler throws; the first exception is rethrown after.
    std::exception_ptr thrown;
    {
        DispatchGuard guard(*this);
        auto wins = windowPtrs_;
        for (Window* w : wins) {
            if (!w->textInputActive_ || !w->focused_) continue;
            try {
                Window::dispatch(w->focused_, TextEditingEvent{});
            } catch (...) {
                if (!thrown) thrown = std::current_exception();
            }
        }
    }
    // A re-homed window's OS window is a new one, in the Normal state: reported as such, then the
    // state it had is asked of the new platform (a minimised one just shows).
    {
        DispatchGuard guard(*this);
        const auto wins = windowPtrs_;
        for (Window* w : wins) {
            const WindowState was = w->state_;
            if (!w->detached_ || was == WindowState::Normal) continue;
            try {
                w->applyState(WindowState::Normal);
            } catch (...) {
                if (!thrown) thrown = std::current_exception();
            }
            if (was == WindowState::Fullscreen) w->setFullscreen(true);
            else if (was == WindowState::Maximized) w->maximize();
        }
    }
    if (thrown) std::rethrow_exception(thrown);
    // A stateChanged slot's error was deferred by the guard: thrown here, not at a later update().
    rethrowDeferred();
}

TextureId Context::createTexture(TextureDesc desc, std::span<const std::byte> pixels) {
    if (desc.width <= 0 || desc.height <= 0) return TextureId::Invalid;
    const auto expected = static_cast<std::uint64_t>(desc.width) * static_cast<std::uint64_t>(desc.height) *
                          static_cast<std::uint64_t>(bytesPerPixel(desc.format));
    if (pixels.size() != expected) return TextureId::Invalid;
    auto id = static_cast<TextureId>(nextTexture_++);
    auto& t = textures_[id] = {desc, std::vector<std::byte>(pixels.begin(), pixels.end()), false, {}, false};
    if (rendererUsable()) renderer_->createTexture(id, t.desc, t.pixels);
    else if (suspended_) staleTextures_.insert(id);
    return id;
}

void Context::registerShaderName(std::string name, ShaderId id) {
    if (name.empty()) return;
    if (id == ShaderId::Invalid) {
        if (const auto it = shaderNames_.find(name); it != shaderNames_.end()) shaderNames_.erase(it);
        return;
    }
    shaderNames_.insert_or_assign(std::move(name), id);
}

ShaderId Context::shaderByName(std::string_view name) const {
    const auto it = shaderNames_.find(name);
    return it == shaderNames_.end() ? ShaderId::Invalid : it->second;
}

TextureId Context::createExternalTexture(TextureDesc desc) {
    if (desc.width <= 0 || desc.height <= 0) return TextureId::Invalid;
    auto id = static_cast<TextureId>(nextTexture_++);
    textures_[id] = {desc, {}, true, {}, false};
    return id;
}

void Context::updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) {
    auto it = textures_.find(id);
    if (it == textures_.end() || it->second.external) return;
    Texture& t = it->second;
    if (x < 0 || y < 0 || w <= 0 || h <= 0) return;
    // 64-bit sums: the ints are only known to be non-negative here.
    if (static_cast<std::int64_t>(x) + w > t.desc.width || static_cast<std::int64_t>(y) + h > t.desc.height) return;
    const auto bpp = static_cast<std::size_t>(bytesPerPixel(t.desc.format));
    const auto rowBytes = static_cast<std::size_t>(w) * bpp;
    if (pixels.size() != rowBytes * static_cast<std::size_t>(h)) return;
    // A dropped copy: a whole-texture update replaces it; a partial one needs the rest first.
    if (t.pixels.empty()) {
        if (x == 0 && y == 0 && w == t.desc.width && h == t.desc.height) t.pixels.resize(pixels.size());
        else ensurePixels(id, t);
    }
    for (int row = 0; row < h; ++row) {
        auto dst = (static_cast<std::size_t>(y + row) * static_cast<std::size_t>(t.desc.width) + static_cast<std::size_t>(x)) * bpp;
        std::copy_n(pixels.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(row) * rowBytes), rowBytes,
                    t.pixels.begin() + static_cast<std::ptrdiff_t>(dst));
    }
    if (rendererUsable()) renderer_->updateTexture(id, x, y, w, h, pixels);
    else if (suspended_) staleTextures_.insert(id);
    requestRedraw();
}

void Context::destroyTexture(TextureId id) {
    if (id == kBuiltinWhite) return;
    const auto it = textures_.find(id);
    if (it == textures_.end()) return;
    const bool external = it->second.external;
    textures_.erase(it);
    requestRedraw();
    // The names bound to it ask the resolver again in the next update.
    for (TextureNameEntry& e : textureNames_)
        if (e.ref && e.ref->texture == id) {
            e.pending = true;
            textureNamesPending_ = true;
        }
    if (rendererUsable()) {
        renderer_->destroyTexture(id);
    } else if (external) {
        // The host may have bound it on the renderer at any time, even within this suspension,
        // and a full re-upload would not unbind it: resume() always sends the destroy.
        orphanedTextures_.insert(id);
    } else if (suspended_) {
        staleTextures_.erase(id);
        if (static_cast<std::uint32_t>(id) < firstSuspendedTexture_) orphanedTextures_.insert(id);
    }
}

namespace {

// Counts a scope's nesting depth (render() and paintFrame() reuse member vectors at depth 0 only).
struct DepthScope {
    explicit DepthScope(int& d) : depth(d) { ++depth; }
    ~DepthScope() { --depth; }
    DepthScope(const DepthScope&) = delete;
    DepthScope& operator=(const DepthScope&) = delete;
    int& depth;
};

}  // namespace

void Context::paintFrame(std::vector<FrameOutput>& outputs) {
    outputs.clear();
    fonts_->beginFrame();
    // A copy: painting may create or destroy windows (destruction waits for the DispatchGuard).
    std::vector<Window*> nested;
    std::vector<Window*>& wins = paintFrameDepth_ == 0 ? paintWindows_ : nested;
    const DepthScope depth(paintFrameDepth_);
    wins.assign(windowPtrs_.begin(), windowPtrs_.end());
    const float scaleFactor = userScale();
    for (Window* w : wins) {
        const DrawList& dl = paintWindow(*w);
        const float dpi = w->dpiScale();
        outputs.push_back({w->id(), {w->size().w * dpi, w->size().h * dpi}, dpi * scaleFactor, &dl,
                           w->worldScreen_ ? w->worldScreen_->frameHash() : 0});
    }
    wins.clear();
}

void Context::prepareFrame() {
    {
        DispatchGuard guard(*this);  // a window destroyed while painting goes after, and discards the frame
        if (!suspended_ && !deviceLost_) {
            discardPreparedFrame();
            paintFrame(prepared_);
            for (const FrameOutput& o : prepared_) preparedIds_.push_back(o.window);
            if (renderer_) renderer_->prepareFrame(prepared_);
            framePrepared_ = true;
            preparedGeneration_ = redrawGeneration_;  // after painting, as render() clears after it
        }
    }
    rethrowDeferred();
}

void Context::render() {
    {
        DispatchGuard guard(*this);  // removals and window destruction by backends or paint overrides wait
        // The discard points keep a prepared frame in step with the windows; the id check is a
        // second line of defence against a stale draw list.
        const bool usePrepared = framePrepared_ &&
                                 std::ranges::equal(preparedIds_, windowPtrs_, {}, {}, &Window::id);
        // Swapped, not copied: both vectors keep their capacity for later frames.
        std::vector<FrameOutput> nested;
        std::vector<FrameOutput>& outputs = renderDepth_ == 0 ? renderOutputs_ : nested;
        const DepthScope depth(renderDepth_);
        outputs.clear();
        if (usePrepared) std::swap(outputs, prepared_);
        discardPreparedFrame();
        if (!suspended_ && !deviceLost_) {
            if (!usePrepared) paintFrame(outputs);
            // Cleared before the call so a renderer that invalidates something asks for another frame.
            // A prepared frame keeps the requests made since it was painted.
            // A notice still owed keeps it too: a host that sleeps must run the update that tells it.
            // So does an update that an exception left before its end (not one that is running now),
            // and an Image whose name has not been resolved.
            needsRedraw_ = (usePrepared && redrawGeneration_ != preparedGeneration_) || noticeOwed() ||
                           (updateUnfinished_ && !draining_) || imageNamePending_;
            if (renderer_) renderer_->render(outputs);
        } else {
            needsRedraw_ = false;  // resume() asks again
        }
        outputs.clear();  // the draw lists are valid only during the renderer call
    }
    rethrowDeferred();
}

void Context::suspend() {
    discardPreparedFrame();
    {
        // Tracked gestures stop (a begun recogniser's Cancelled handler is user code: by index,
        // as it may create or close a window).
        DispatchGuard guard(*this);
        for (std::size_t i = 0; i < windowPtrs_.size(); ++i) {
            if (Window* w = windowPtrs_[i]) {
                w->disarmTouchHolds();  // their timers go (no user code)
                w->dropTouchScrolls();
            }
            if (Window* w = windowPtrs_[i]; w && w->gestureArena_) w->gestureArena_->cancelAll();
        }
    }
    if (suspended_) return;
    suspended_ = true;
    firstSuspendedTexture_ = nextTexture_;
}

void Context::deviceLost() {
    discardPreparedFrame();
    deviceLost_ = true;
}

void Context::resume() {
    const bool fullUpload = deviceLost_;
    suspended_ = false;
    deviceLost_ = false;
    auto stale = std::exchange(staleTextures_, {});
    requestRedraw();
    // Hosts re-register externals under new ids: every name asks again in the next update.
    if (fullUpload) markTextureNamesPending();
    if (!rendererUsable()) return;  // the orphans wait for setRenderer
    for (TextureId id : std::exchange(orphanedTextures_, {})) renderer_->destroyTexture(id);
    if (fullUpload) {
        uploadAllTextures();
        return;
    }
    for (TextureId id : stale)
        if (auto it = textures_.find(id); it != textures_.end() && rendererUsable()) {
            ensurePixels(id, it->second);
            renderer_->createTexture(id, it->second.desc, it->second.pixels);
        }
}

}  // namespace wb
