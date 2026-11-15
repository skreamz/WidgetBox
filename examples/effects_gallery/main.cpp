// Effects gallery (Layer 3c): every built-in effect on a tile of its own (glow, outline, drop
// shadow, tint, desaturate, dissolve, shine, wobble, ripple, pulse, an isolated group with
// opacity, and the test custom shader, tests/shaders/custom_tint.frag), and a frosted panel whose
// backdrop blur shows the stripes moving behind it. The glow radius, the tint and dissolve amounts
// and a shader parameter are animated with the builder; shine, wobble, ripple and pulse animate
// through Context::time(). See docs/guides/effects.md.
//
// By default it runs through wb::App (the SDL3 renderer). With --vulkan the same window runs on
// wb::vulkan: an SDL Vulkan window, wb::vulkan::Device, Renderer and Presenter.
//
// Flags: --vulkan; --frames <n> (default 120) and --exit, which quits after n frames and then
// checks the run (the smoke tests run "--frames 120 --exit" under the offscreen video driver):
//   - always: the last frame's draw data holds a layer composite for every tile, each slot kind
//     in its layers, and one backdrop; the widgets' time moved on;
//   - --vulkan: the renderer ran layer passes, blur passes and backdrop captures, registered the
//     custom shader, created no pipeline after the first frame, and validation (where the layer
//     is installed) reported nothing.
// A failed check prints "gallery-check-failed: <why>" and exits with 1. Without a Vulkan loader or
// a device that presents to the window, --vulkan prints why and exits with 77 (1 with
// WB_REQUIRE_GPU set). Under WIDGETBOX_APP_HEADLESS (the SDL3 smoke test) wb::App has no
// renderer, so the custom shader is not registered and its tile composites plainly.
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>

#include <widgetbox/animation.hpp>
#include <widgetbox/app.hpp>
#include <widgetbox/effects.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/painter.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/widgets.hpp>
#if WB_GALLERY_VULKAN
#include <widgetbox/vulkan.hpp>
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif
// After vulkan.hpp: SDL then uses <vulkan/vulkan_core.h>'s handle types.
#include <SDL3/SDL_vulkan.h>
#endif

// tests/shaders/compiled/custom_tint.frag.{spv,dxil,msl}, embedded by examples/CMakeLists.txt.
namespace gallery {
extern const unsigned char custom_tint_frag_spv[];
extern const std::size_t custom_tint_frag_spv_size;
extern const unsigned char custom_tint_frag_dxil[];
extern const std::size_t custom_tint_frag_dxil_size;
extern const unsigned char custom_tint_frag_msl[];
extern const std::size_t custom_tint_frag_msl_size;
}  // namespace gallery

namespace {

constexpr wb::Size kWindowSize{780, 530};
constexpr std::size_t kTiles = 12;
constexpr float kTileW = 150, kTileH = 90;

struct Options {
    bool vulkan = false;
    std::uint64_t frames = 120;
    bool exitAfter = false;
};

Options parseOptions(int argc, char* argv[]) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--vulkan") {
            o.vulkan = true;
        } else if (arg == "--exit") {
            o.exitAfter = true;
        } else if (arg == "--frames" && i + 1 < argc) {
            const std::string_view n = argv[++i];
            std::uint64_t v = 0;
            const auto [end, ec] = std::from_chars(n.data(), n.data() + n.size(), v);
            if (ec != std::errc{} || end != n.data() + n.size() || v == 0)
                throw std::runtime_error("--frames takes a positive whole number");
            o.frames = v;
        } else {
            throw std::runtime_error("unknown argument '" + std::string(arg) +
                                     "' (usage: widgetbox_effects_gallery [--vulkan] [--frames <n>] [--exit])");
        }
    }
    return o;
}

// The custom shader's bytes in each format: SPIR-V, DXIL and MSL source (its NUL not counted).
std::span<const std::byte> bytes(const unsigned char* data, std::size_t size) {
    return {reinterpret_cast<const std::byte*>(data), size};
}

// Diagonal stripes sliding right, under everything: the pattern the backdrop blurs.
class MovingStripes : public wb::Canvas {
public:
    // Ticks (a redraw each update) from now on; call it once the widget is in a window.
    void run() { startTicking(); }

protected:
    bool tick(float /*dt*/) override { return true; }
    void paintContent(wb::Painter& p) override {
        const wb::Rect b = bounds();
        p.fillRect(b, {24, 28, 42, 255});
        const double t = context() ? context()->time() : 0;
        const auto shift = static_cast<float>(std::fmod(t * 30, 28.0));
        p.pushClip(b);
        for (float x = b.x - 28 + shift; x < b.x + b.w; x += 28) {
            p.fillRect({x, b.y, 10, b.h}, {70, 110, 190, 255});
            p.fillRect({x + 14, b.y, 4, b.h}, {230, 200, 90, 255});
        }
        p.popClip();
    }
};

// A tile: a rounded card in two colours (so tint and desaturate show), with its name.
class Tile : public wb::Canvas {
public:
    Tile(wb::Color base, wb::Color accent) : base_(base), accent_(accent) {}

protected:
    void paintContent(wb::Painter& p) override {
        const wb::Rect b = bounds();
        p.fillRoundedRect(b, 12, base_);
        p.fillRoundedRect({b.x + b.w - 52, b.y + b.h - 44, 36, 28}, 8, accent_);
    }

private:
    wb::Color base_, accent_;
};

// The isolated tile: two translucent discs that overlap. Under the tile's opacity with isolate
// the group fades as one, so the overlap stays the same shade as each disc.
class OverlapTile : public Tile {
public:
    OverlapTile() : Tile({60, 70, 90, 255}, {0, 0, 0, 0}) {}

protected:
    void paintContent(wb::Painter& p) override {
        Tile::paintContent(p);
        const wb::Rect b = bounds();
        p.fillRoundedRect({b.x + 70, b.y + 30, 44, 44}, 22, {255, 120, 80, 255});
        p.fillRoundedRect({b.x + 94, b.y + 30, 44, 44}, 22, {80, 200, 255, 255});
    }
};

struct Gallery {
    std::array<wb::Widget*, kTiles> tiles{};
    wb::Widget* glass = nullptr;
};

wb::Rect tileRect(std::size_t i) {
    const float x = 30 + static_cast<float>(i % 4) * 182, y = 30 + static_cast<float>(i / 4) * 116;
    return {x, y, kTileW, kTileH};
}

template <class T, class... Args>
T& place(wb::Widget& parent, wb::Rect r, Args&&... args) {
    auto& w = parent.add<T>(std::forward<Args>(args)...);
    w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h};
    return w;
}

// The tiles, each with its effect (shader: the registered custom shader, or Invalid).
void addTiles(Gallery& g, wb::Widget& canvas, wb::ShaderId shader) {
    struct Spec {
        const char* name;
        wb::Effects fx;
        wb::Color base, accent;
    };
    const std::array<Spec, kTiles> specs{{
        {"Glow", {.spread = wb::SpreadEffect{.color = {120, 200, 255, 255}, .radius = 10}},
         {40, 70, 120, 255}, {120, 200, 255, 255}},
        {"Outline", {.spread = wb::SpreadEffect{.kind = wb::SpreadKind::Outline, .color = {255, 210, 80, 255},
                                                .radius = 3}},
         {70, 50, 110, 255}, {255, 210, 80, 255}},
        {"Drop shadow", {.spread = wb::SpreadEffect{.kind = wb::SpreadKind::DropShadow, .color = {0, 0, 0, 230},
                                                    .radius = 6, .offset = {6, 6}}},
         {230, 230, 235, 255}, {90, 140, 220, 255}},
        {"Tint", {.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Tint, .color = {255, 70, 70, 255},
                                           .amount = 0.6f}},
         {60, 160, 110, 255}, {250, 220, 90, 255}},
        {"Desaturate", {.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Desaturate, .amount = 1}},
         {200, 80, 60, 255}, {60, 140, 230, 255}},
        {"Dissolve", {.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .color = {255, 140, 0, 255},
                                               .amount = 0.4f, .seed = 7}},
         {90, 60, 140, 255}, {230, 120, 200, 255}},
        {"Shine", {.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Shine, .color = {255, 255, 255, 170},
                                            .angle = 30, .width = 26, .speed = 0.5f}},
         {170, 120, 40, 255}, {240, 200, 90, 255}},
        {"Wobble", {.deform = wb::DeformEffect{.kind = wb::DeformKind::Wobble, .amplitude = 4}},
         {40, 120, 130, 255}, {120, 230, 220, 255}},
        {"Ripple", {.deform = wb::DeformEffect{.kind = wb::DeformKind::Ripple, .amplitude = 3, .frequency = 2}},
         {50, 90, 160, 255}, {160, 200, 255, 255}},
        {"Pulse", {.deform = wb::DeformEffect{.kind = wb::DeformKind::ScalePulse, .amplitude = 6}},
         {150, 50, 80, 255}, {255, 150, 170, 255}},
        {"Isolate + opacity", {.isolate = true}, {}, {}},
        {"Custom shader", {.shader = wb::CustomShader{.id = shader, .params = {1, 0.55f, 0.2f, 1}}},
         {220, 220, 220, 255}, {90, 160, 240, 255}},
    }};
    for (std::size_t i = 0; i < kTiles; ++i) {
        const Spec& s = specs[i];
        wb::Widget& t = i == 10 ? static_cast<wb::Widget&>(place<OverlapTile>(canvas, tileRect(i)))
                                : place<Tile>(canvas, tileRect(i), s.base, s.accent);
        place<wb::Label>(t, {12, 10, 0, 0}, s.name);
        t.setEffects(s.fx);
        g.tiles[i] = &t;
    }
    // Animated values (AnimProperty::SpreadRadius, EffectAmount, ShaderParam): each replaces its
    // field of the slot set above while it runs. The builder starts each at the ';'.
    wb::animate(*g.tiles[0]).duration(1.5f).spreadRadius(4, 16).repeat(-1).yoyo();
    wb::animate(*g.tiles[3]).duration(2).effectAmount(0, 1).repeat(-1).yoyo();
    wb::animate(*g.tiles[5]).duration(3).effectAmount(0, 0.9f).repeat(-1).yoyo();
    wb::animate(*g.tiles[10]).duration(2).fade(1, 0.35f).repeat(-1).yoyo();
    wb::animate(*g.tiles[11]).duration(2).shaderParam(1, 0.2f, 1).repeat(-1).yoyo();
}

// The frosted panel over the stripes: a backdrop blur with a light tint.
void addBackdrop(Gallery& g, wb::Widget& canvas) {
    auto& glass = place<wb::Canvas>(canvas, {30, 384, 720, 116});
    glass.setEffects(wb::Effects{.backdrop = wb::BackdropBlur{.radius = 10, .tint = {255, 255, 255, 40},
                                                              .cornerRadius = 16}});
    place<wb::Label>(glass, {20, 16, 0, 0}, "Backdrop blur: the stripes move behind the glass");
    g.glass = &glass;
}

Gallery buildGallery(wb::Window& window, wb::ShaderId shader) {
    Gallery g;
    auto& stripes = window.root().add<MovingStripes>();
    stripes.run();
    addTiles(g, stripes, shader);
    addBackdrop(g, stripes);
    return g;
}

// The smoke checks every run with --exit makes: the window's draw data, painted again now.
std::string checkDrawData(wb::Context& ctx, wb::Window& window, const Gallery& g) {
    for (const wb::Widget* t : g.tiles)
        if (!t || !t->effects().needsLayer()) return "a tile has no layer effect";
    if (!g.glass || !g.glass->effects().backdrop) return "the glass panel has no backdrop";
    if (!(ctx.time() > 0)) return "time did not move";
    const wb::DrawList& dl = ctx.paintWindow(window);
    std::size_t composites = 0, backdrops = 0;
    for (const wb::DrawCmd& c : dl.commands) {
        if (c.effect == wb::Effect::Layer) ++composites;
        if (c.effect == wb::Effect::Backdrop) ++backdrops;
    }
    if (composites != kTiles) return "expected " + std::to_string(kTiles) + " layer composites, got " +
                                     std::to_string(composites);
    if (backdrops != 1) return "expected 1 backdrop, got " + std::to_string(backdrops);
    std::array<bool, 3> spreads{}, deforms{};
    std::array<bool, 4> colors{};
    for (const wb::DrawLayer& l : dl.layers) {
        if (l.fx.spread < spreads.size()) spreads[l.fx.spread] = true;
        if (l.fx.color < colors.size()) colors[l.fx.color] = true;
        if (l.fx.deform < deforms.size()) deforms[l.fx.deform] = true;
    }
    for (const bool b : spreads)
        if (!b) return "a spread kind is missing from the layers";
    for (const bool b : colors)
        if (!b) return "a colour effect kind is missing from the layers";
    for (const bool b : deforms)
        if (!b) return "a deform kind is missing from the layers";
    return {};
}

int failCheck(const std::string& why) {
    SDL_Log("gallery-check-failed: %s", why.c_str());
    return 1;
}

int runApp(const Options& o) {
    wb::App app{wb::AppOptions{.title = "WidgetBox effects gallery", .size = kWindowSize}};
    wb::ShaderId shader = wb::ShaderId::Invalid;
    if (wb::sdl3::Renderer* r = app.renderer()) {
        wb::sdl3::CustomShaderDesc desc;
        desc.spirv = bytes(gallery::custom_tint_frag_spv, gallery::custom_tint_frag_spv_size);
        desc.dxil = bytes(gallery::custom_tint_frag_dxil, gallery::custom_tint_frag_dxil_size);
        desc.msl = bytes(gallery::custom_tint_frag_msl, gallery::custom_tint_frag_msl_size);
        std::string error;
        shader = r->registerShader(desc, &error);
        if (shader == wb::ShaderId::Invalid) SDL_Log("the custom shader was not registered: %s", error.c_str());
    }
    const Gallery g = buildGallery(app.window(), shader);
    while (app.iterate(true))
        if (o.exitAfter && app.frameCount() >= o.frames) app.quit(0);
    if (!o.exitAfter) return 0;
    if (app.frameCount() < o.frames) return failCheck("the app quit before its frames");
    if (const std::string why = checkDrawData(app.context(), app.window(), g); !why.empty()) return failCheck(why);
    SDL_Log("gallery-ready (%llu frames, wb::App)", static_cast<unsigned long long>(app.frameCount()));
    return 0;
}

#if WB_GALLERY_VULKAN

// No usable Vulkan here (exit 77), as opposed to a failure (1).
struct Unavailable : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// SDL, the loader and the window, released in reverse order.
struct SdlSession {
    bool loader = false;
    SDL_Window* window = nullptr;
    SdlSession() {
        if (!SDL_Init(SDL_INIT_VIDEO)) throw Unavailable(std::string("SDL_Init: ") + SDL_GetError());
    }
    ~SdlSession() {
        if (window) SDL_DestroyWindow(window);
        if (loader) SDL_Vulkan_UnloadLibrary();
        SDL_Quit();
    }
    SdlSession(const SdlSession&) = delete;
    SdlSession& operator=(const SdlSession&) = delete;
};

// The same window on wb::vulkan: SDL's Vulkan window, a Device (validation where the layer is
// installed), a Renderer and a Presenter. Members are destroyed bottom up: the Presenter, then the
// Context (after detaching the renderer), the Platform, the Renderer, the Device and SDL.
class VulkanGallery {
public:
    ~VulkanGallery() {
        if (presenter_) presenter_->waitIdle();
        presenter_.reset();
        ctx_.setRenderer(nullptr);
    }

    int run(const Options& o) {
        if (!SDL_Vulkan_LoadLibrary(nullptr)) throw Unavailable(std::string("no Vulkan loader: ") + SDL_GetError());
        sdl_.loader = true;
        auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
        if (!gipa) throw Unavailable(std::string("no vkGetInstanceProcAddr: ") + SDL_GetError());
        Uint32 extensionCount = 0;
        const char* const* extensions = SDL_Vulkan_GetInstanceExtensions(&extensionCount);
        if (!extensions) throw Unavailable(std::string("no surface instance extensions: ") + SDL_GetError());
        sdl_.window = SDL_CreateWindow("WidgetBox effects gallery (Vulkan)", static_cast<int>(kWindowSize.w),
                                       static_cast<int>(kWindowSize.h),
                                       SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!sdl_.window) throw std::runtime_error(std::string("SDL_CreateWindow: ") + SDL_GetError());

        wb::vulkan::DeviceCreateInfo di;
        di.getInstanceProcAddr = gipa;
        for (Uint32 i = 0; i < extensionCount; ++i) di.instanceExtensions.emplace_back(extensions[i]);
        di.validation = true;  // where the layer is installed; every message fails the --exit check
        di.onMessage = [](wb::vulkan::MessageSeverity, std::string_view text) {
            SDL_Log("validation: %.*s", static_cast<int>(text.size()), text.data());
        };
        SDL_Window* sdlWindow = sdl_.window;
        di.createSurface = [sdlWindow](VkInstance instance) {
            VkSurfaceKHR s = VK_NULL_HANDLE;
            if (!SDL_Vulkan_CreateSurface(sdlWindow, instance, nullptr, &s)) return VkSurfaceKHR{VK_NULL_HANDLE};
            return s;
        };
        std::string error;
        device_ = wb::vulkan::Device::create(di, &error);
        if (!device_) throw Unavailable("no Vulkan device for the window's surface: " + error);
        if (device_->surface() == VK_NULL_HANDLE) throw Unavailable(std::string("no surface: ") + SDL_GetError());
        renderer_ = wb::vulkan::Renderer::create(device_->rendererInfo(2), &error);
        if (!renderer_) throw std::runtime_error("Renderer::create: " + error);

        wb::Window& w = ctx_.createWindow({.title = "WidgetBox effects gallery", .size = kWindowSize,
                                           .clearBackground = true});
        platform_.attachWindow(w, sdl_.window);
        ctx_.setPlatform(&platform_);
        ctx_.setRenderer(renderer_.get());
        ctx_.setWakeHook(platform_.wakeHook());
#if WB_SDL3_HAS_TEXT
        wb::text::install(ctx_);
#endif
        platform_.syncWindows(ctx_);

        VkExtent2D px = pixelSize();
        wb::vulkan::PresenterCreateInfo pi;
        pi.surface = device_->surface();
        pi.window = w.id();
        pi.extent = px;
        presenter_ = wb::vulkan::Presenter::create(*device_, *renderer_, pi, &error);
        if (!presenter_) throw std::runtime_error("Presenter::create: " + error);

        // The custom shader: the same SPIR-V the SDL3 renderer takes, word-aligned in place.
        const std::span<const std::uint32_t> spirv{
            reinterpret_cast<const std::uint32_t*>(gallery::custom_tint_frag_spv),
            gallery::custom_tint_frag_spv_size / sizeof(std::uint32_t)};
        const wb::ShaderId shader = renderer_->registerShader(spirv, &error);
        if (shader == wb::ShaderId::Invalid) throw std::runtime_error("registerShader: " + error);
        const Gallery g = buildGallery(w, shader);

        std::uint64_t presented = 0, pipelinesAfterFirst = 0;
        Uint64 last = SDL_GetTicksNS();
        bool running = true;
        while (running) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_EVENT_QUIT) running = false;
                platform_.processEvent(ctx_, e);
            }
            if (!running) break;
            platform_.syncWindows(ctx_);
            if (const VkExtent2D now = pixelSize(); now.width != px.width || now.height != px.height) {
                px = now;
                presenter_->resize(px);
            }
            // --exit steps a fixed 1/60 s, so a smoke run is the same on every machine.
            const Uint64 ticks = SDL_GetTicksNS();
            const double dt = o.exitAfter ? 1.0 / 60 : static_cast<double>(ticks - last) * 1e-9;
            last = ticks;
            ctx_.update(dt);
            ctx_.render();
            wb::vulkan::Frame f = renderer_->takeFrame();
            switch (presenter_->present(f)) {
                case wb::vulkan::Presenter::Status::Presented:
                    if (++presented == 1) pipelinesAfterFirst = renderer_->stats().pipelinesCreated;
                    break;
                case wb::vulkan::Presenter::Status::Skipped:
                case wb::vulkan::Presenter::Status::OutOfDate: SDL_WaitEventTimeout(nullptr, 10); break;
                case wb::vulkan::Presenter::Status::DeviceLost: throw std::runtime_error("the device was lost");
                case wb::vulkan::Presenter::Status::SurfaceLost: throw std::runtime_error("the surface was lost");
                case wb::vulkan::Presenter::Status::Failed: throw std::runtime_error("Presenter::present failed");
            }
            if (o.exitAfter && presented >= o.frames) running = false;
        }
        presenter_->waitIdle();
        if (!o.exitAfter) return 0;

        if (presented < o.frames) return failCheck("the window closed before its frames");
        if (const std::string why = checkDrawData(ctx_, w, g); !why.empty()) return failCheck(why);
        const wb::vulkan::Renderer::Stats& s = renderer_->stats();
        if (s.layerPasses < kTiles) return failCheck("fewer layer passes than tiles");
        if (s.blurPasses == 0) return failCheck("no blur pass");
        if (s.backdropCaptures == 0) return failCheck("no backdrop capture");
        if (s.customShadersLive != 1) return failCheck("the custom shader is not registered");
        // The custom tile's layer names the registered shader in the draw data the renderer drew.
        bool shaderLayer = false;
        for (const wb::DrawLayer& l : ctx_.paintWindow(w).layers) shaderLayer = shaderLayer || l.fx.shader == shader;
        if (!shaderLayer) return failCheck("no layer names the registered custom shader");
        if (s.pipelinesCreated != pipelinesAfterFirst) return failCheck("a pipeline was created after the first frame");
        if (device_->messageCount(wb::vulkan::MessageSeverity::Warning) != 0)
            return failCheck("Vulkan validation reported messages");
        SDL_Log("gallery-ready (%llu frames, wb::vulkan on %.*s: %llu layer passes, %llu cache hits, %llu blur "
                "passes, %llu backdrop captures)",
                static_cast<unsigned long long>(presented), static_cast<int>(device_->deviceName().size()),
                device_->deviceName().data(), static_cast<unsigned long long>(s.layerPasses),
                static_cast<unsigned long long>(s.layerCacheHits), static_cast<unsigned long long>(s.blurPasses),
                static_cast<unsigned long long>(s.backdropCaptures));
        return 0;
    }

private:
    VkExtent2D pixelSize() const {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(sdl_.window, &pw, &ph);
        return {static_cast<std::uint32_t>(pw > 0 ? pw : 0), static_cast<std::uint32_t>(ph > 0 ? ph : 0)};
    }

    SdlSession sdl_;
    std::unique_ptr<wb::vulkan::Device> device_;
    std::unique_ptr<wb::vulkan::Renderer> renderer_;
    wb::sdl3::Platform platform_;
    wb::Context ctx_;
    std::unique_ptr<wb::vulkan::Presenter> presenter_;
};

int runVulkan(const Options& o) {
    try {
        auto gallery = std::make_unique<VulkanGallery>();
        return gallery->run(o);
    } catch (const Unavailable& e) {
        SDL_Log("Vulkan unavailable: %s", e.what());
        const char* require = SDL_getenv("WB_REQUIRE_GPU");
        return (require && *require) ? 1 : 77;
    }
}

#else

int runVulkan(const Options&) {
    SDL_Log("built without widgetbox::vulkan (WIDGETBOX_BACKEND_VULKAN=OFF)");
    return 77;
}

#endif

}  // namespace

#if WB_GALLERY_VULKAN && defined(__GNUC__)
// LeakSanitizer builds: third-party leaks of SDL video init and the Vulkan driver, as in
// tests/mobile/vulkan_smoke_app.cpp.
extern "C" __attribute__((used)) const char* __lsan_default_suppressions() {
    return "leak:libdbus-1.so\nleak:pthread_once\n";
}
#endif

int main(int argc, char* argv[]) try {
    const Options o = parseOptions(argc, argv);
    return o.vulkan ? runVulkan(o) : runApp(o);
} catch (const std::exception& e) {
    std::fprintf(stderr, "effects_gallery: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
    return 1;
}
